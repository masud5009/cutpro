#include <cutpro/render/passes/video_upscaler_gpu.h>

#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/rhi_headers.h>

#include <QColor>
#include <QFile>
#include <QImage>
#include <QMatrix4x4>
#include <QSize>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace cutpro::render {

namespace {

struct alignas(16) UpscaleUniformBlock {
    // Matches `compositor.vert` `LayerUniforms` through offset 320 (`perspective3D`).
    float clipSpaceCorr[16]{};
    float canvasAndBase[4]{};
    float posAndScale[4]{};
    float anchorAndRot[4]{};
    float cropRect[4]{};
    float colorParams[4]{};
    float opacityAndOrient[4]{};
    float solidColor[4]{};
    float extraParams0[4]{}; // xy = fullDstW, fullDstH
    float extraParams1[4]{};
    float gradeWheelLift[4]{};
    float gradeWheelGamma[4]{};
    float gradeWheelGain[4]{};
    float gradeWheelOffset[4]{};
    float gradeLutMin[4]{};
    float gradeLutMax[4]{};
    float perspective3D[4]{};
    float tileInfo[4]{};         // srcTileW, srcTileH, dstOutW, dstOutH
    float srcOriginAndSize[4]{}; // padOriginX, padOriginY, dstOriginX, dstOriginY
    float fullSrcAndParams[4]{}; // fullSrcW, fullSrcH, sharpness, noiseControl
};
static_assert(offsetof(UpscaleUniformBlock, opacityAndOrient) == 144,
              "std140 UpscaleUniformBlock opacityAndOrient offset mismatch");
static_assert(offsetof(UpscaleUniformBlock, perspective3D) == 304,
              "std140 UpscaleUniformBlock perspective3D offset mismatch");
static_assert(sizeof(UpscaleUniformBlock) == 368,
              "std140 UpscaleUniformBlock size mismatch");

[[nodiscard]] core::Result<QShader> loadShaderQsb(const char* resourcePath) {
    QFile f(QString::fromUtf8(resourcePath));
    if (!f.open(QIODevice::ReadOnly)) {
        return core::Err(core::ErrorCode::NotFound,
                         std::string("Missing shader resource: ") + resourcePath);
    }
    const QByteArray bytes = f.readAll();
    const QShader sh = QShader::fromSerialized(bytes);
    if (!sh.isValid()) {
        return core::Err(core::ErrorCode::ParseError,
                         std::string("Invalid QSB shader: ") + resourcePath);
    }
    return sh;
}

} // namespace

struct VideoUpscalerGpu::Impl {
    std::unique_ptr<RhiContext> rhiCtx;
    QShader vertShader;
    QShader fragShader;
    std::unique_ptr<QRhiBuffer> quadVbo;
    std::unique_ptr<QRhiSampler> linearSampler;
    std::unique_ptr<QRhiBuffer> ubo;
    std::unique_ptr<QRhiShaderResourceBindings> layoutTemplateSrb;
    std::unique_ptr<QRhiShaderResourceBindings> drawSrb;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;
    std::unique_ptr<QRhiRenderPassDescriptor> passDesc;
    std::unique_ptr<QRhiTexture> srcTex;
    std::unique_ptr<QRhiTexture> dstTex;
    std::unique_ptr<QRhiTextureRenderTarget> dstRt;
    bool geometryUploaded = false;

    ~Impl() { release(); }

    void release() {
        dstRt.reset();
        dstTex.reset();
        srcTex.reset();
        pipeline.reset();
        passDesc.reset();
        drawSrb.reset();
        layoutTemplateSrb.reset();
        ubo.reset();
        linearSampler.reset();
        quadVbo.reset();
        vertShader = QShader{};
        fragShader = QShader{};
        geometryUploaded = false;
        rhiCtx.reset();
    }

    [[nodiscard]] core::Result<void> ensureInit() {
        if (pipeline && rhiCtx && rhiCtx->rhi() != nullptr) {
            return core::Result<void>::ok();
        }
        auto ctxRes = RhiContext::createOffscreen();
        if (!ctxRes) {
            return core::Err(ctxRes.error().code, ctxRes.error().message);
        }
        rhiCtx = std::move(ctxRes.value());
        QRhi* rhi = rhiCtx->rhi();

        auto vs = loadShaderQsb(":/cutpro/shaders/compositor.vert.qsb");
        if (!vs) return core::Err(vs.error().code, vs.error().message);
        auto fs = loadShaderQsb(":/cutpro/shaders/video_upscale.frag.qsb");
        if (!fs) return core::Err(fs.error().code, fs.error().message);
        vertShader = std::move(vs.value());
        fragShader = std::move(fs.value());

        constexpr float kQuad[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
        quadVbo.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(kQuad)));
        if (!quadVbo || !quadVbo->create()) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale quad VBO");
        }
        linearSampler.reset(rhi->newSampler(
            QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
            QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
        if (!linearSampler || !linearSampler->create()) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale sampler");
        }
        ubo.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(UpscaleUniformBlock)));
        if (!ubo || !ubo->create()) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale UBO");
        }
        std::unique_ptr<QRhiTexture> probeSrc(rhi->newTexture(QRhiTexture::RGBA8, QSize(16, 16), 1));
        std::unique_ptr<QRhiTexture> probeDst(rhi->newTexture(
            QRhiTexture::RGBA8, QSize(16, 16), 1,
            QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!probeSrc || !probeSrc->create() || !probeDst || !probeDst->create()) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale probe textures");
        }
        std::unique_ptr<QRhiTextureRenderTarget> probeRt(
            rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(QRhiColorAttachment(probeDst.get()))));
        passDesc.reset(probeRt->newCompatibleRenderPassDescriptor());
        if (!passDesc) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale pass descriptor");
        }
        layoutTemplateSrb.reset(rhi->newShaderResourceBindings());
        layoutTemplateSrb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(
                0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, ubo.get()),
            QRhiShaderResourceBinding::sampledTexture(
                1, QRhiShaderResourceBinding::FragmentStage, probeSrc.get(), linearSampler.get()),
        });
        if (!layoutTemplateSrb->create()) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale SRB layout");
        }
        pipeline.reset(rhi->newGraphicsPipeline());
        pipeline->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        pipeline->setCullMode(QRhiGraphicsPipeline::None);
        pipeline->setShaderStages({
            QRhiShaderStage(QRhiShaderStage::Vertex, vertShader),
            QRhiShaderStage(QRhiShaderStage::Fragment, fragShader),
        });
        QRhiVertexInputLayout vLayout;
        vLayout.setBindings({QRhiVertexInputBinding(2 * sizeof(float))});
        vLayout.setAttributes({QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0)});
        pipeline->setVertexInputLayout(vLayout);
        QRhiGraphicsPipeline::TargetBlend tb;
        tb.enable = false;
        pipeline->setTargetBlends({tb});
        pipeline->setShaderResourceBindings(layoutTemplateSrb.get());
        pipeline->setRenderPassDescriptor(passDesc.get());
        if (!pipeline->create()) {
            release();
            return core::Err(core::ErrorCode::InvalidState, "Failed to create upscale GPU pipeline");
        }
        geometryUploaded = false;
        return core::Result<void>::ok();
    }

    [[nodiscard]] core::Result<void> runTiled(const std::uint8_t* srcRgba,
                                              std::uint32_t srcW,
                                              std::uint32_t srcH,
                                              std::uint32_t dstW,
                                              std::uint32_t dstH,
                                              int dstTileEdge,
                                              float sharpness,
                                              float noiseControl,
                                              std::vector<std::uint8_t>& outDstRgba,
                                              std::stop_token stop) {
        if (const auto ok = ensureInit(); !ok) {
            return ok;
        }
        QRhi* rhi = rhiCtx->rhi();
        outDstRgba.assign(static_cast<std::size_t>(dstW) * dstH * 4U, 0U);

        constexpr int kSrcBorder = 4; // Context margin for 4x4 Catmull-Rom + edge neighborhood
        const double sx = static_cast<double>(srcW) / static_cast<double>(dstW);
        const double sy = static_cast<double>(srcH) / static_cast<double>(dstH);

        std::vector<std::uint8_t> paddedSrc;
        for (std::uint32_t ty = 0; ty < dstH; ty += static_cast<std::uint32_t>(dstTileEdge)) {
            const std::uint32_t outH = std::min<std::uint32_t>(static_cast<std::uint32_t>(dstTileEdge), dstH - ty);
            const int srcY0 = static_cast<int>(std::floor(ty * sy)) - kSrcBorder;
            const int srcY1 = static_cast<int>(std::ceil((ty + outH) * sy)) + kSrcBorder;
            const std::uint32_t padH = static_cast<std::uint32_t>(std::max(4, srcY1 - srcY0));

            for (std::uint32_t tx = 0; tx < dstW; tx += static_cast<std::uint32_t>(dstTileEdge)) {
                if (stop.stop_requested()) {
                    return core::Err(core::ErrorCode::Cancelled, "Upscaling cancelled");
                }
                const std::uint32_t outW = std::min<std::uint32_t>(static_cast<std::uint32_t>(dstTileEdge), dstW - tx);
                const int srcX0 = static_cast<int>(std::floor(tx * sx)) - kSrcBorder;
                const int srcX1 = static_cast<int>(std::ceil((tx + outW) * sx)) + kSrcBorder;
                const std::uint32_t padW = static_cast<std::uint32_t>(std::max(4, srcX1 - srcX0));

                // Fill clamped source patch
                paddedSrc.resize(static_cast<std::size_t>(padW) * padH * 4U);
                for (std::uint32_t py = 0; py < padH; ++py) {
                    const int syClamped = std::clamp(srcY0 + static_cast<int>(py), 0, static_cast<int>(srcH) - 1);
                    const std::uint8_t* srcRow = srcRgba + static_cast<std::size_t>(syClamped) * srcW * 4U;
                    std::uint8_t* dstRow = paddedSrc.data() + static_cast<std::size_t>(py) * padW * 4U;
                    for (std::uint32_t px = 0; px < padW; ++px) {
                        const int sxClamped = std::clamp(srcX0 + static_cast<int>(px), 0, static_cast<int>(srcW) - 1);
                        std::memcpy(dstRow + static_cast<std::size_t>(px) * 4U,
                                    srcRow + static_cast<std::size_t>(sxClamped) * 4U, 4U);
                    }
                }

                // Reallocate tile textures only if dimensions changed
                if (!srcTex || srcTex->pixelSize() != QSize(static_cast<int>(padW), static_cast<int>(padH))) {
                    drawSrb.reset();
                    srcTex.reset(rhi->newTexture(
                        QRhiTexture::RGBA8, QSize(static_cast<int>(padW), static_cast<int>(padH)), 1));
                    if (!srcTex || !srcTex->create()) {
                        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate GPU source tile");
                    }
                }
                if (!dstTex || dstTex->pixelSize() != QSize(static_cast<int>(outW), static_cast<int>(outH))) {
                    dstRt.reset();
                    dstTex.reset(rhi->newTexture(
                        QRhiTexture::RGBA8, QSize(static_cast<int>(outW), static_cast<int>(outH)), 1,
                        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
                    if (!dstTex || !dstTex->create()) {
                        return core::Err(core::ErrorCode::InvalidState, "Failed to allocate GPU output tile");
                    }
                    dstRt.reset(rhi->newTextureRenderTarget(
                        QRhiTextureRenderTargetDescription(QRhiColorAttachment(dstTex.get()))));
                    dstRt->setRenderPassDescriptor(passDesc.get());
                    if (!dstRt->create()) {
                        return core::Err(core::ErrorCode::InvalidState, "Failed to create GPU tile render target");
                    }
                }
                if (!drawSrb) {
                    drawSrb.reset(rhi->newShaderResourceBindings());
                    drawSrb->setBindings({
                        QRhiShaderResourceBinding::uniformBuffer(
                            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, ubo.get()),
                        QRhiShaderResourceBinding::sampledTexture(
                            1, QRhiShaderResourceBinding::FragmentStage, srcTex.get(), linearSampler.get()),
                    });
                    if (!drawSrb->create()) {
                        return core::Err(core::ErrorCode::InvalidState, "Failed to create GPU tile SRB");
                    }
                }

                UpscaleUniformBlock u{};
                const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
                std::memcpy(u.clipSpaceCorr, clipCorr.constData(), sizeof(u.clipSpaceCorr));
                u.canvasAndBase[0] = static_cast<float>(outW);
                u.canvasAndBase[1] = static_cast<float>(outH);
                u.canvasAndBase[2] = static_cast<float>(outW);
                u.canvasAndBase[3] = static_cast<float>(outH);
                u.posAndScale[2] = 1.0f;
                u.posAndScale[3] = 1.0f;
                u.anchorAndRot[0] = 0.5f;
                u.anchorAndRot[1] = 0.5f;
                u.anchorAndRot[2] = 1.0f;
                u.opacityAndOrient[0] = 1.0f;
                u.opacityAndOrient[2] = rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;
                u.extraParams0[0] = static_cast<float>(dstW);
                u.extraParams0[1] = static_cast<float>(dstH);
                u.tileInfo[0] = static_cast<float>(padW);
                u.tileInfo[1] = static_cast<float>(padH);
                u.tileInfo[2] = static_cast<float>(outW);
                u.tileInfo[3] = static_cast<float>(outH);
                u.srcOriginAndSize[0] = static_cast<float>(srcX0);
                u.srcOriginAndSize[1] = static_cast<float>(srcY0);
                u.srcOriginAndSize[2] = static_cast<float>(tx);
                u.srcOriginAndSize[3] = static_cast<float>(ty);
                u.fullSrcAndParams[0] = static_cast<float>(srcW);
                u.fullSrcAndParams[1] = static_cast<float>(srcH);
                u.fullSrcAndParams[2] = std::clamp(sharpness, 0.0f, 1.0f);
                u.fullSrcAndParams[3] = std::clamp(noiseControl, 0.0f, 1.0f);

                QRhiCommandBuffer* cb = nullptr;
                if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
                    return core::Err(core::ErrorCode::InvalidState, "Failed to begin GPU upscale frame");
                }
                QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
                if (!geometryUploaded) {
                    constexpr float kQuad[8] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
                    batch->uploadStaticBuffer(quadVbo.get(), 0, sizeof(kQuad), kQuad);
                    geometryUploaded = true;
                }
                QRhiTextureSubresourceUploadDescription sub(
                    paddedSrc.data(), static_cast<int>(paddedSrc.size()));
                sub.setDataStride(static_cast<int>(padW * 4U));
                batch->uploadTexture(srcTex.get(), QRhiTextureUploadEntry(0, 0, sub));
                batch->updateDynamicBuffer(ubo.get(), 0, sizeof(UpscaleUniformBlock), &u);

                cb->beginPass(dstRt.get(), QColor(0, 0, 0, 255), {1.0f, 0}, batch);
                cb->setGraphicsPipeline(pipeline.get());
                cb->setViewport(QRhiViewport(0.0f, 0.0f, static_cast<float>(outW), static_cast<float>(outH)));
                cb->setShaderResources(drawSrb.get());
                const QRhiCommandBuffer::VertexInput vi(quadVbo.get(), 0);
                cb->setVertexInput(0, 1, &vi);
                cb->draw(4);

                QRhiReadbackResult rb;
                bool readDone = false;
                rb.completed = [&] { readDone = true; };
                QRhiResourceUpdateBatch* readBatch = rhi->nextResourceUpdateBatch();
                readBatch->readBackTexture(QRhiReadbackDescription(dstTex.get()), &rb);
                cb->endPass(readBatch);

                if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess || !readDone) {
                    return core::Err(core::ErrorCode::InvalidState, "Failed to read back GPU upscale tile");
                }

                const auto* srcBytes = reinterpret_cast<const std::uint8_t*>(rb.data.constData());
                const std::size_t rbStride = rb.pixelSize.width() > 0
                                                 ? static_cast<std::size_t>(rb.data.size()) / static_cast<std::size_t>(outH)
                                                 : static_cast<std::size_t>(outW) * 4U;
                const bool flipY = rhi->isYUpInFramebuffer();
                for (std::uint32_t row = 0; row < outH; ++row) {
                    const std::uint32_t srcRowIdx = flipY ? (outH - 1U - row) : row;
                    const std::uint8_t* sRow = srcBytes + static_cast<std::size_t>(srcRowIdx) * rbStride;
                    std::uint8_t* dRow =
                        outDstRgba.data() + (static_cast<std::size_t>(ty + row) * dstW + tx) * 4U;
                    std::memcpy(dRow, sRow, static_cast<std::size_t>(outW) * 4U);
                }
            }
        }
        return core::Result<void>::ok();
    }
};

VideoUpscalerGpu::VideoUpscalerGpu() : impl_(std::make_unique<Impl>()) {}
VideoUpscalerGpu::~VideoUpscalerGpu() = default;

void VideoUpscalerGpu::release() {
    if (impl_) {
        impl_->release();
    }
}

core::Result<void> VideoUpscalerGpu::upscaleRgba(const std::uint8_t* srcRgba,
                                                 std::uint32_t srcW,
                                                 std::uint32_t srcH,
                                                 std::uint32_t dstW,
                                                 std::uint32_t dstH,
                                                 const GpuUpscaleOptions& options,
                                                 std::vector<std::uint8_t>& outDstRgba,
                                                 int* outTileSizeUsed,
                                                 std::stop_token stop) {
    if (srcRgba == nullptr || srcW == 0 || srcH == 0 || dstW == 0 || dstH == 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid upscale image dimensions");
    }
    if (options.simulateFailureForTest) {
        return core::Err(core::ErrorCode::InvalidState, "Simulated GPU out-of-memory error");
    }

    const int candidates[] = {
        std::clamp(options.preferredTileSize, 128, 1024),
        256,
        128,
    };
    std::string lastErr;
    int lastTried = 0;
    for (const int tile : candidates) {
        if (tile == lastTried) continue;
        lastTried = tile;
        auto res = impl_->runTiled(
            srcRgba, srcW, srcH, dstW, dstH, tile,
            options.sharpness, options.noiseControl, outDstRgba, stop);
        if (res.hasValue()) {
            if (outTileSizeUsed != nullptr) {
                *outTileSizeUsed = tile;
            }
            return res;
        }
        if (res.error().code == core::ErrorCode::Cancelled) {
            return res;
        }
        lastErr = res.error().message;
        // Release GPU tiles before retrying smaller size
        impl_->dstRt.reset();
        impl_->dstTex.reset();
        impl_->srcTex.reset();
        impl_->drawSrb.reset();
    }
    return core::Err(core::ErrorCode::InvalidState,
                     lastErr.empty() ? "GPU upscaling failed" : lastErr);
}

} // namespace cutpro::render
