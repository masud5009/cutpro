#include <cutpro/render/passes/compositor.h>

#include <QtCore/QByteArray>
#include <QtGui/QColor>
#include <QtGui/QMatrix4x4>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace cutpro::render {

namespace {

// Matches `layout(std140, binding = 0) uniform LayerUniforms` across `compositor.vert`,
// `nv12_layer.frag`, `rgba_layer.frag`, `filter_layer.frag`, and `transition.frag`.
struct alignas(16) LayerUniformBlock {
    float clipSpaceCorr[16]{};
    float canvasAndBase[4]{};    // targetW, targetH, baseW, baseH
    float posAndScale[4]{};      // posX, posY, effScaleX, effScaleY
    float anchorAndRot[4]{};     // anchorX, anchorY, cosTheta, sinTheta
    float cropRect[4]{};         // left, top, right, bottom
    float colorParams[4]{};      // mode-specific params
    float opacityAndOrient[4]{}; // opacity, sourceRotQuad(0..3), flipSampleY(0/1), maskSeam
    float solidColor[4]{};       // r, g, b, a (or filter/transition params)
    float extraParams0[4]{};     // filter shadowTint.rgb + intensity
    float extraParams1[4]{};     // filter highlightTint.rgb + Grade/LUT seam
};
static_assert(sizeof(LayerUniformBlock) == 208, "std140 LayerUniformBlock size mismatch");

[[nodiscard]] int normalizeRotationQuadrant(int degrees) noexcept {
    int norm = degrees % 360;
    if (norm < 0) {
        norm += 360;
    }
    if (norm >= 45 && norm < 135) {
        return 1; // 90 deg CW
    }
    if (norm >= 135 && norm < 225) {
        return 2; // 180 deg
    }
    if (norm >= 225 && norm < 315) {
        return 3; // 270 deg CW
    }
    return 0;
}

[[nodiscard]] int mapMatrixCoefficientsId(core::MatrixCoefficients m) noexcept {
    switch (m) {
        case core::MatrixCoefficients::BT601:
            return 0;
        case core::MatrixCoefficients::BT2020NCL:
            return 2;
        case core::MatrixCoefficients::BT709:
        case core::MatrixCoefficients::IdentityRGB:
        default:
            return 1;
    }
}

[[nodiscard]] QByteArray packTightPlaneRows(const std::uint8_t* src,
                                            std::uint32_t srcStrideBytes,
                                            std::uint32_t tightRowBytes,
                                            std::uint32_t rows) {
    QByteArray out(static_cast<qsizetype>(tightRowBytes) * static_cast<qsizetype>(rows),
                   Qt::Uninitialized);
    auto* dst = reinterpret_cast<std::uint8_t*>(out.data());
    if (srcStrideBytes == tightRowBytes) {
        std::memcpy(dst, src, static_cast<std::size_t>(tightRowBytes) * rows);
    } else {
        for (std::uint32_t r = 0; r < rows; ++r) {
            std::memcpy(dst + static_cast<std::size_t>(r) * tightRowBytes,
                        src + static_cast<std::size_t>(r) * srcStrideBytes,
                        tightRowBytes);
        }
    }
    return out;
}

[[nodiscard]] QByteArray downsampleP010PlaneTo8Bit(const std::uint8_t* srcBytes,
                                                   std::uint32_t srcStrideBytes,
                                                   std::uint32_t samplesPerRow,
                                                   std::uint32_t rows) {
    QByteArray out(static_cast<qsizetype>(samplesPerRow) * static_cast<qsizetype>(rows),
                   Qt::Uninitialized);
    auto* dst = reinterpret_cast<std::uint8_t*>(out.data());
    for (std::uint32_t r = 0; r < rows; ++r) {
        const auto* row16 = reinterpret_cast<const std::uint16_t*>(
            srcBytes + static_cast<std::size_t>(r) * srcStrideBytes);
        std::uint8_t* dstRow = dst + static_cast<std::size_t>(r) * samplesPerRow;
        for (std::uint32_t c = 0; c < samplesPerRow; ++c) {
            dstRow[c] = static_cast<std::uint8_t>(row16[c] >> 8U);
        }
    }
    return out;
}

[[nodiscard]] std::pair<float, float> computeBaseQuadSize(SpatialFitMode fitMode,
                                                          float orientedSrcW,
                                                          float orientedSrcH,
                                                          float refCanvasW,
                                                          float refCanvasH,
                                                          float targetWf,
                                                          float targetHf) noexcept {
    switch (fitMode) {
        case SpatialFitMode::Fit: {
            const float s = std::min(targetWf / orientedSrcW, targetHf / orientedSrcH);
            return {orientedSrcW * s, orientedSrcH * s};
        }
        case SpatialFitMode::Fill: {
            const float s = std::max(targetWf / orientedSrcW, targetHf / orientedSrcH);
            return {orientedSrcW * s, orientedSrcH * s};
        }
        case SpatialFitMode::NaturalOverlay: {
            const float safeRefH = std::max(1.0f, refCanvasH);
            const float scale = targetHf / safeRefH;
            (void)refCanvasW;
            return {std::max(2.0f, orientedSrcW * scale), std::max(2.0f, orientedSrcH * scale)};
        }
        case SpatialFitMode::Stretch:
        default:
            return {targetWf, targetHf};
    }
}

void initIdentityFullScreenUbo(LayerUniformBlock& ubo,
                               const QMatrix4x4& clipCorr,
                               float targetWf,
                               float targetHf,
                               float opacity,
                               bool flipSampleY) noexcept {
    std::memset(&ubo, 0, sizeof(ubo));
    std::memcpy(ubo.clipSpaceCorr, clipCorr.constData(), sizeof(ubo.clipSpaceCorr));
    ubo.canvasAndBase[0] = targetWf;
    ubo.canvasAndBase[1] = targetHf;
    ubo.canvasAndBase[2] = targetWf;
    ubo.canvasAndBase[3] = targetHf;
    ubo.posAndScale[0] = 0.0f;
    ubo.posAndScale[1] = 0.0f;
    ubo.posAndScale[2] = 1.0f;
    ubo.posAndScale[3] = 1.0f;
    ubo.anchorAndRot[0] = 0.5f;
    ubo.anchorAndRot[1] = 0.5f;
    ubo.anchorAndRot[2] = 1.0f; // cos(0)
    ubo.anchorAndRot[3] = 0.0f; // sin(0)
    ubo.opacityAndOrient[0] = opacity;
    ubo.opacityAndOrient[2] = flipSampleY ? 1.0f : 0.0f;
}

} // namespace

struct Compositor::Impl {
    struct LayerSlot {
        std::unique_ptr<QRhiBuffer> ubo;
        std::unique_ptr<QRhiShaderResourceBindings> srb;
        QRhiTexture* boundTex1 = nullptr;
        QRhiTexture* boundTex2 = nullptr;
        QRhiTexture* boundTex3 = nullptr;
    };

    struct PreparedDraw {
        QRhiGraphicsPipeline* pipeline = nullptr;
        QRhiShaderResourceBindings* srb = nullptr;
    };

    struct RecordedSubPass {
        QRhiTextureRenderTarget* rt = nullptr;
        QColor clearColor{0, 0, 0, 0};
        float viewW = 0.0f;
        float viewH = 0.0f;
        std::vector<PreparedDraw> draws;
    };

    RhiContext& rhiCtx;
    QRhi* rawRhi = nullptr;
    TexturePool& pool;
    bool rhiAlive = false;
    bool initialized = false;
    bool geometryUploaded = false;
    bool dummyTexturesUploaded = false;
    bool useNativeP010 = false;

    QShader vertShader;
    QShader yuvFragShader;
    QShader rgbaFragShader;
    QShader filterFragShader;
    QShader transitionFragShader;

    std::unique_ptr<QRhiBuffer> quadVbo;
    std::unique_ptr<QRhiSampler> linearSampler;
    std::unique_ptr<QRhiTexture> dummyTexY;
    std::unique_ptr<QRhiTexture> dummyTexUV;
    std::unique_ptr<QRhiTexture> dummyTexMatte;
    std::unique_ptr<QRhiShaderResourceBindings> layoutTemplateSrb;
    std::unique_ptr<QRhiRenderPassDescriptor> offscreenPassDesc;

    // Pipelines targeting `offscreenPassDesc` (for sub-passes & headless `renderOffscreen`)
    std::unique_ptr<QRhiGraphicsPipeline> offscreenYuvPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenRgbaPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenFilterPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenTransitionPipeline;

    // Pipelines targeting external `targetPassDesc` when different from `offscreenPassDesc`
    std::unique_ptr<QRhiGraphicsPipeline> externalYuvPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> externalRgbaPipeline;

    std::vector<LayerSlot> layerSlots;
    // Keeps offscreen sub-pass `QRhiTextureRenderTarget`s alive until the next frame / teardown
    std::vector<std::unique_ptr<QRhiTextureRenderTarget>> frameTransientRts;

    Compositor::Impl(RhiContext& ctx, TexturePool& texPool)
        : rhiCtx(ctx),
          rawRhi(ctx.rhi()),
          pool(texPool),
          rhiAlive(ctx.rhi() != nullptr),
          useNativeP010(ctx.isP010TextureSupported()) {
        if (rawRhi != nullptr) {
            rawRhi->addCleanupCallback(this, [this](QRhi*) {
                releaseGpuResources();
                rawRhi = nullptr;
                rhiAlive = false;
            });
        }
    }

    ~Impl() {
        releaseGpuResources();
        if (rhiAlive && rawRhi != nullptr) {
            rawRhi->removeCleanupCallback(this);
            rawRhi = nullptr;
            rhiAlive = false;
        }
    }

    void releaseGpuResources() {
        frameTransientRts.clear();
        layerSlots.clear();
        externalRgbaPipeline.reset();
        externalYuvPipeline.reset();
        offscreenTransitionPipeline.reset();
        offscreenFilterPipeline.reset();
        offscreenRgbaPipeline.reset();
        offscreenYuvPipeline.reset();
        offscreenPassDesc.reset();
        layoutTemplateSrb.reset();
        dummyTexMatte.reset();
        dummyTexUV.reset();
        dummyTexY.reset();
        linearSampler.reset();
        quadVbo.reset();
        initialized = false;
        geometryUploaded = false;
        dummyTexturesUploaded = false;
    }

    [[nodiscard]] std::unique_ptr<QRhiGraphicsPipeline> buildLayerPipeline(
        QRhi* rhi,
        const QShader& frag,
        QRhiRenderPassDescriptor* rpToUse) {
        auto pipe = std::unique_ptr<QRhiGraphicsPipeline>(rhi->newGraphicsPipeline());
        pipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        pipe->setCullMode(QRhiGraphicsPipeline::None);
        pipe->setShaderStages({
            QRhiShaderStage(QRhiShaderStage::Vertex, vertShader),
            QRhiShaderStage(QRhiShaderStage::Fragment, frag),
        });

        QRhiVertexInputLayout vLayout;
        vLayout.setBindings({QRhiVertexInputBinding(2 * sizeof(float))});
        vLayout.setAttributes(
            {QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0)});
        pipe->setVertexInputLayout(vLayout);

        QRhiGraphicsPipeline::TargetBlend premulBlend;
        premulBlend.enable = true;
        premulBlend.srcColor = QRhiGraphicsPipeline::One;
        premulBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        premulBlend.opColor = QRhiGraphicsPipeline::Add;
        premulBlend.srcAlpha = QRhiGraphicsPipeline::One;
        premulBlend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        premulBlend.opAlpha = QRhiGraphicsPipeline::Add;
        pipe->setTargetBlends({premulBlend});

        pipe->setShaderResourceBindings(layoutTemplateSrb.get());
        pipe->setRenderPassDescriptor(rpToUse);

        if (!pipe->create()) {
            return nullptr;
        }
        return pipe;
    }

    [[nodiscard]] core::Result<void> ensureInitialized(QRhiRenderPassDescriptor* targetPassDesc) {
        QRhi* rhi = rhiCtx.rhi();
        if (!rhiAlive || rhi == nullptr) {
            return core::Err(core::ErrorCode::InvalidState, "QRhi context is null or destroyed");
        }

        if (!initialized) {
            auto vsRes = loadEmbeddedShader(":/cutpro/shaders/compositor.vert.qsb");
            if (!vsRes) return core::Err(vsRes.error().code, vsRes.error().message);
            auto yuvFsRes = loadEmbeddedShader(":/cutpro/shaders/nv12_layer.frag.qsb");
            if (!yuvFsRes) return core::Err(yuvFsRes.error().code, yuvFsRes.error().message);
            auto rgbaFsRes = loadEmbeddedShader(":/cutpro/shaders/rgba_layer.frag.qsb");
            if (!rgbaFsRes) return core::Err(rgbaFsRes.error().code, rgbaFsRes.error().message);
            auto filterFsRes = loadEmbeddedShader(":/cutpro/shaders/filter_layer.frag.qsb");
            if (!filterFsRes) return core::Err(filterFsRes.error().code, filterFsRes.error().message);
            auto transFsRes = loadEmbeddedShader(":/cutpro/shaders/transition.frag.qsb");
            if (!transFsRes) return core::Err(transFsRes.error().code, transFsRes.error().message);

            vertShader = std::move(vsRes.value());
            yuvFragShader = std::move(yuvFsRes.value());
            rgbaFragShader = std::move(rgbaFsRes.value());
            filterFragShader = std::move(filterFsRes.value());
            transitionFragShader = std::move(transFsRes.value());

            constexpr float kQuadVerts[8] = {
                0.0f, 0.0f,
                1.0f, 0.0f,
                0.0f, 1.0f,
                1.0f, 1.0f,
            };
            quadVbo.reset(rhi->newBuffer(
                QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(kQuadVerts)));
            if (!quadVbo || !quadVbo->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Failed to create quad VBO");
            }

            linearSampler.reset(rhi->newSampler(QRhiSampler::Linear,
                                                QRhiSampler::Linear,
                                                QRhiSampler::None,
                                                QRhiSampler::ClampToEdge,
                                                QRhiSampler::ClampToEdge));
            if (!linearSampler || !linearSampler->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Failed to create layer sampler");
            }

            dummyTexY.reset(rhi->newTexture(QRhiTexture::R8, QSize(2, 2), 1));
            dummyTexUV.reset(rhi->newTexture(QRhiTexture::RG8, QSize(2, 2), 1));
            dummyTexMatte.reset(rhi->newTexture(QRhiTexture::R8, QSize(2, 2), 1));
            if (!dummyTexY || !dummyTexY->create() || !dummyTexUV || !dummyTexUV->create() ||
                !dummyTexMatte || !dummyTexMatte->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create fallback dummy YUV/matte textures");
            }

            std::unique_ptr<QRhiBuffer> dummyUbo(rhi->newBuffer(
                QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(LayerUniformBlock)));
            if (!dummyUbo || !dummyUbo->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Failed to create template UBO");
            }

            layoutTemplateSrb.reset(rhi->newShaderResourceBindings());
            layoutTemplateSrb->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(
                    0,
                    QRhiShaderResourceBinding::VertexStage |
                        QRhiShaderResourceBinding::FragmentStage,
                    dummyUbo.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    1,
                    QRhiShaderResourceBinding::FragmentStage,
                    dummyTexY.get(),
                    linearSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    2,
                    QRhiShaderResourceBinding::FragmentStage,
                    dummyTexUV.get(),
                    linearSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    3,
                    QRhiShaderResourceBinding::FragmentStage,
                    dummyTexMatte.get(),
                    linearSampler.get()),
            });
            if (!layoutTemplateSrb->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Failed to create template SRB");
            }

            std::unique_ptr<QRhiTexture> probeTex(rhi->newTexture(
                QRhiTexture::RGBA8,
                QSize(16, 16),
                1,
                QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
            if (!probeTex || !probeTex->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create probe RGBA8 render target");
            }
            std::unique_ptr<QRhiTextureRenderTarget> probeRt(
                rhi->newTextureRenderTarget(
                    QRhiTextureRenderTargetDescription(QRhiColorAttachment(probeTex.get()))));
            offscreenPassDesc.reset(probeRt->newCompatibleRenderPassDescriptor());
            if (!offscreenPassDesc) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create offscreen render pass descriptor");
            }

            offscreenYuvPipeline = buildLayerPipeline(rhi, yuvFragShader, offscreenPassDesc.get());
            offscreenRgbaPipeline =
                buildLayerPipeline(rhi, rgbaFragShader, offscreenPassDesc.get());
            offscreenFilterPipeline =
                buildLayerPipeline(rhi, filterFragShader, offscreenPassDesc.get());
            offscreenTransitionPipeline =
                buildLayerPipeline(rhi, transitionFragShader, offscreenPassDesc.get());

            if (!offscreenYuvPipeline || !offscreenRgbaPipeline || !offscreenFilterPipeline ||
                !offscreenTransitionPipeline) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create offscreen compositor graphics pipelines");
            }

            useNativeP010 = rhiCtx.isP010TextureSupported();
            initialized = true;
        }

        if (targetPassDesc != nullptr && !offscreenPassDesc->isCompatible(targetPassDesc)) {
            if (!externalYuvPipeline ||
                !externalYuvPipeline->renderPassDescriptor()->isCompatible(targetPassDesc)) {
                externalYuvPipeline = buildLayerPipeline(rhi, yuvFragShader, targetPassDesc);
                externalRgbaPipeline = buildLayerPipeline(rhi, rgbaFragShader, targetPassDesc);
                if (!externalYuvPipeline || !externalRgbaPipeline) {
                    return core::Err(core::ErrorCode::InvalidState,
                                     "Failed to create external target graphics pipelines");
                }
            }
        }

        return {};
    }

    [[nodiscard]] core::Result<LayerSlot*> acquireLayerSlot(std::size_t index,
                                                            QRhiTexture* tex1,
                                                            QRhiTexture* tex2,
                                                            QRhiTexture* tex3 = nullptr) {
        if (tex3 == nullptr) {
            tex3 = dummyTexMatte.get();
        }
        QRhi* rhi = rhiCtx.rhi();
        while (layerSlots.size() <= index) {
            LayerSlot slot;
            slot.ubo.reset(rhi->newBuffer(
                QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(LayerUniformBlock)));
            if (!slot.ubo || !slot.ubo->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to allocate per-layer uniform buffer");
            }
            slot.srb.reset(rhi->newShaderResourceBindings());
            layerSlots.push_back(std::move(slot));
        }

        LayerSlot& slot = layerSlots[index];
        if (slot.boundTex1 != tex1 || slot.boundTex2 != tex2 || slot.boundTex3 != tex3) {
            slot.srb->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(
                    0,
                    QRhiShaderResourceBinding::VertexStage |
                        QRhiShaderResourceBinding::FragmentStage,
                    slot.ubo.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    1, QRhiShaderResourceBinding::FragmentStage, tex1, linearSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    2, QRhiShaderResourceBinding::FragmentStage, tex2, linearSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    3, QRhiShaderResourceBinding::FragmentStage, tex3, linearSampler.get()),
            });
            if (!slot.srb->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to bind per-layer shader resources");
            }
            slot.boundTex1 = tex1;
            slot.boundTex2 = tex2;
            slot.boundTex3 = tex3;
        }
        return &slot;
    }

    [[nodiscard]] core::Result<QRhiTextureRenderTarget*> createTransientSubRt(QRhiTexture* colorTex) {
        QRhi* rhi = rhiCtx.rhi();
        auto rt = std::unique_ptr<QRhiTextureRenderTarget>(
            rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(QRhiColorAttachment(colorTex))));
        rt->setRenderPassDescriptor(offscreenPassDesc.get());
        if (!rt->create()) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Failed to create transient offscreen QRhiTextureRenderTarget");
        }
        QRhiTextureRenderTarget* rawPtr = rt.get();
        frameTransientRts.push_back(std::move(rt));
        return rawPtr;
    }

    // Prepares an atomic leaf layer draw (uploading NV12/P010/RGBA8 planes into `batch`).
    [[nodiscard]] core::Result<std::optional<PreparedDraw>> prepareLeafLayerDraw(
        const LayerRenderItem& layer,
        std::uint32_t targetW,
        std::uint32_t targetH,
        QRhiGraphicsPipeline* targetYuvPipe,
        QRhiGraphicsPipeline* targetRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<PooledTexture>& outTransientTextures) {
        const float clampedOpacity = std::clamp(layer.opacity, 0.0f, 1.0f);
        if (clampedOpacity <= 0.0f) {
            return std::optional<PreparedDraw>{std::nullopt};
        }

        const bool hasVideo = (layer.videoFrame != nullptr && layer.videoFrame->byteSize() > 0);
        const bool hasRgba =
            (!hasVideo && layer.rgbaFrame != nullptr && layer.rgbaFrame->byteSize() > 0);
        const bool hasSolid = (!hasVideo && !hasRgba && layer.solidColor.has_value());
        if (!hasVideo && !hasRgba && !hasSolid) {
            return std::optional<PreparedDraw>{std::nullopt};
        }

        QRhi* rhi = rhiCtx.rhi();
        const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
        const auto targetWf = static_cast<float>(targetW);
        const auto targetHf = static_cast<float>(targetH);

        QRhiTexture* tex1 = dummyTexY.get();
        QRhiTexture* tex2 = dummyTexUV.get();
        QRhiTexture* tex3 = dummyTexMatte.get();
        QRhiGraphicsPipeline* chosenPipeline = targetYuvPipe;
        bool layerUsesNativeP010 = false;
        bool layerHasMatte = false;
        float baseW = targetWf;
        float baseH = targetHf;
        int rotQuad = 0;

        if (hasVideo) {
            const media::VideoFrame& vf = *layer.videoFrame;
            if (vf.width < 2 || vf.height < 2) {
                return std::optional<PreparedDraw>{std::nullopt};
            }
            const std::uint32_t uvW = vf.width / 2U;
            const std::uint32_t uvH = vf.height / 2U;

            const bool srcIsP010 = (vf.format == media::VideoPixelFormat::P010LE);
            layerUsesNativeP010 = (srcIsP010 && useNativeP010);

            const QRhiTexture::Format fmtY =
                layerUsesNativeP010 ? QRhiTexture::R16 : QRhiTexture::R8;
            const QRhiTexture::Format fmtUV =
                layerUsesNativeP010 ? QRhiTexture::RG16 : QRhiTexture::RG8;

            auto yTexRes = pool.acquire(vf.width, vf.height, fmtY);
            if (!yTexRes) return core::Err(yTexRes.error().code, yTexRes.error().message);
            auto uvTexRes = pool.acquire(uvW, uvH, fmtUV);
            if (!uvTexRes) return core::Err(uvTexRes.error().code, uvTexRes.error().message);

            QByteArray packedY;
            QByteArray packedUV;
            if (srcIsP010 && !layerUsesNativeP010) {
                packedY =
                    downsampleP010PlaneTo8Bit(vf.planeY.data(), vf.strideY, vf.width, vf.height);
                packedUV =
                    downsampleP010PlaneTo8Bit(vf.planeUV.data(), vf.strideUV, uvW * 2U, uvH);
            } else {
                const std::uint32_t bppY = layerUsesNativeP010 ? 2U : 1U;
                const std::uint32_t bppUV = layerUsesNativeP010 ? 4U : 2U;
                packedY =
                    packTightPlaneRows(vf.planeY.data(), vf.strideY, vf.width * bppY, vf.height);
                packedUV =
                    packTightPlaneRows(vf.planeUV.data(), vf.strideUV, uvW * bppUV, uvH);
            }

            batch->uploadTexture(
                yTexRes->get(),
                QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                    0, 0, QRhiTextureSubresourceUploadDescription(packedY))));
            batch->uploadTexture(
                uvTexRes->get(),
                QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                    0, 0, QRhiTextureSubresourceUploadDescription(packedUV))));

            tex1 = yTexRes->get();
            tex2 = uvTexRes->get();
            outTransientTextures.push_back(std::move(yTexRes.value()));
            outTransientTextures.push_back(std::move(uvTexRes.value()));

            if (layer.alphaMatte != nullptr && layer.alphaMatte->byteSize() > 0 &&
                layer.alphaMatte->width > 0 && layer.alphaMatte->height > 0 &&
                layer.matteParams.has_value()) {
                const R8MattePlane& mp = *layer.alphaMatte;
                auto matteTexRes = pool.acquire(mp.width, mp.height, QRhiTexture::R8);
                if (!matteTexRes) {
                    return core::Err(matteTexRes.error().code, matteTexRes.error().message);
                }
                const std::uint32_t srcStride =
                    (mp.strideBytes >= mp.width) ? mp.strideBytes : mp.width;
                const QByteArray packedMatte =
                    packTightPlaneRows(mp.data(), srcStride, mp.width, mp.height);
                batch->uploadTexture(
                    matteTexRes->get(),
                    QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                        0, 0, QRhiTextureSubresourceUploadDescription(packedMatte))));
                tex3 = matteTexRes->get();
                layerHasMatte = true;
                outTransientTextures.push_back(std::move(matteTexRes.value()));
            }

            rotQuad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
            const float orientedSrcW =
                (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(vf.height)
                                               : static_cast<float>(vf.width);
            const float orientedSrcH =
                (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(vf.width)
                                               : static_cast<float>(vf.height);

            std::tie(baseW, baseH) = computeBaseQuadSize(
                layer.fitMode, orientedSrcW, orientedSrcH, targetWf, targetHf, targetWf, targetHf);
        } else if (hasRgba) {
            const RgbaImageFrame& rf = *layer.rgbaFrame;
            if (rf.width == 0 || rf.height == 0) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            auto rgbaTexRes = pool.acquire(rf.width, rf.height, QRhiTexture::RGBA8);
            if (!rgbaTexRes) {
                return core::Err(rgbaTexRes.error().code, rgbaTexRes.error().message);
            }

            const QByteArray packedRgba = packTightPlaneRows(
                rf.premulRgbaPixels.data(), rf.strideBytes, rf.width * 4U, rf.height);
            batch->uploadTexture(
                rgbaTexRes->get(),
                QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                    0, 0, QRhiTextureSubresourceUploadDescription(packedRgba))));

            tex1 = rgbaTexRes->get();
            tex2 = dummyTexUV.get();
            chosenPipeline = targetRgbaPipe;
            outTransientTextures.push_back(std::move(rgbaTexRes.value()));

            rotQuad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
            const float orientedSrcW =
                (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(rf.height)
                                               : static_cast<float>(rf.width);
            const float orientedSrcH =
                (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(rf.width)
                                               : static_cast<float>(rf.height);

            std::tie(baseW, baseH) = computeBaseQuadSize(layer.fitMode,
                                                         orientedSrcW,
                                                         orientedSrcH,
                                                         rf.referenceCanvasWidth,
                                                         rf.referenceCanvasHeight,
                                                         targetWf,
                                                         targetHf);
        }

        LayerUniformBlock uboData{};
        std::memcpy(uboData.clipSpaceCorr, clipCorr.constData(), sizeof(uboData.clipSpaceCorr));
        uboData.canvasAndBase[0] = targetWf;
        uboData.canvasAndBase[1] = targetHf;
        uboData.canvasAndBase[2] = baseW;
        uboData.canvasAndBase[3] = baseH;

        const float flipSignX = layer.transform.flipHorizontal ? -1.0f : 1.0f;
        const float flipSignY = layer.transform.flipVertical ? -1.0f : 1.0f;
        uboData.posAndScale[0] = layer.transform.position.x;
        uboData.posAndScale[1] = layer.transform.position.y;
        uboData.posAndScale[2] = layer.transform.scale.x * flipSignX;
        uboData.posAndScale[3] = layer.transform.scale.y * flipSignY;

        const float rad =
            layer.transform.rotationDegrees * (std::numbers::pi_v<float> / 180.0f);
        uboData.anchorAndRot[0] = layer.transform.anchor.x;
        uboData.anchorAndRot[1] = layer.transform.anchor.y;
        uboData.anchorAndRot[2] = std::cos(rad);
        uboData.anchorAndRot[3] = std::sin(rad);

        uboData.cropRect[0] = layer.transform.cropLeft;
        uboData.cropRect[1] = layer.transform.cropTop;
        uboData.cropRect[2] = layer.transform.cropRight;
        uboData.cropRect[3] = layer.transform.cropBottom;

        if (hasVideo) {
            const core::ColorSpace& cs = layer.videoFrame->colorSpace;
            uboData.colorParams[0] = 0.0f;
            uboData.colorParams[1] = layerUsesNativeP010 ? 1.0f : 0.0f;
            uboData.colorParams[2] = static_cast<float>(mapMatrixCoefficientsId(cs.matrix));
            uboData.colorParams[3] = (cs.range == core::ColorRange::Full) ? 1.0f : 0.0f;
        } else if (hasRgba) {
            uboData.colorParams[0] = 2.0f;
        } else {
            uboData.colorParams[0] = 1.0f;
            uboData.solidColor[0] = layer.solidColor->r;
            uboData.solidColor[1] = layer.solidColor->g;
            uboData.solidColor[2] = layer.solidColor->b;
            uboData.solidColor[3] = layer.solidColor->a;
        }

        uboData.opacityAndOrient[0] = clampedOpacity;
        uboData.opacityAndOrient[1] = static_cast<float>(rotQuad);
        if (layerHasMatte && layer.matteParams.has_value() && layer.alphaMatte != nullptr) {
            uboData.opacityAndOrient[3] = 1.0f;
            uboData.extraParams0[0] = std::clamp(layer.matteParams->feather, 0.0f, 1.0f);
            uboData.extraParams0[1] = std::clamp(layer.matteParams->edgeExpand, -1.0f, 1.0f);
            uboData.extraParams0[2] =
                1.0f / static_cast<float>(std::max<std::uint32_t>(1U, layer.alphaMatte->width));
            uboData.extraParams0[3] =
                1.0f / static_cast<float>(std::max<std::uint32_t>(1U, layer.alphaMatte->height));
            uboData.extraParams1[0] = layer.matteParams->invert ? 1.0f : 0.0f;
        }

        auto slotRes = acquireLayerSlot(ioSlotIdx++, tex1, tex2, tex3);
        if (!slotRes) {
            return core::Err(slotRes.error().code, slotRes.error().message);
        }
        batch->updateDynamicBuffer(slotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &uboData);
        return std::optional<PreparedDraw>{PreparedDraw{chosenPipeline, slotRes.value()->srb.get()}};
    }

    // Prepares a full-screen texture blit draw (used after offscreen filter/transition sub-passes)
    [[nodiscard]] core::Result<PreparedDraw> prepareFullScreenTextureDraw(
        QRhiTexture* srcTex,
        std::uint32_t targetW,
        std::uint32_t targetH,
        float opacity,
        QRhiGraphicsPipeline* targetRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx) {
        QRhi* rhi = rhiCtx.rhi();
        LayerUniformBlock ubo{};
        initIdentityFullScreenUbo(ubo,
                                  rhi->clipSpaceCorrMatrix(),
                                  static_cast<float>(targetW),
                                  static_cast<float>(targetH),
                                  opacity,
                                  rhi->isYUpInFramebuffer());
        ubo.colorParams[0] = 2.0f;

        auto slotRes = acquireLayerSlot(ioSlotIdx++, srcTex, dummyTexUV.get());
        if (!slotRes) {
            return core::Err(slotRes.error().code, slotRes.error().message);
        }
        batch->updateDynamicBuffer(slotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &ubo);
        return PreparedDraw{targetRgbaPipe, slotRes.value()->srb.get()};
    }

    // Renders `layer` (and optional `filter_layer.frag`) into a new offscreen `RGBA8` `PooledTexture*`
    // OR returns a direct `PreparedDraw` onto the caller's pass when no sub-pass is needed.
    [[nodiscard]] core::Result<std::optional<PreparedDraw>> prepareGeneralLayerDraw(
        const LayerRenderItem& layer,
        std::uint32_t targetW,
        std::uint32_t targetH,
        QRhiGraphicsPipeline* callerYuvPipe,
        QRhiGraphicsPipeline* callerRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<RecordedSubPass>& outSubPasses,
        std::vector<PooledTexture>& outTransientTextures) {
        QRhi* rhi = rhiCtx.rhi();
        const auto targetWf = static_cast<float>(targetW);
        const auto targetHf = static_cast<float>(targetH);

        // 1. Transition Sub-Pass (`outgoingLayers` + `incomingLayers` -> `transition.frag`)
        if (layer.transitionPass != nullptr) {
            const TransitionSubPass& tr = *layer.transitionPass;
            const bool hasOut = !tr.outgoingLayers.empty();
            const bool hasIn = !tr.incomingLayers.empty();
            if (!hasOut && !hasIn) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            QRhiTexture* outTexPtr = dummyTexY.get();
            if (hasOut) {
                auto texARes = pool.acquire(
                    targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
                if (!texARes) return core::Err(texARes.error().code, texARes.error().message);
                auto rtARes = createTransientSubRt(texARes->get());
                if (!rtARes) return core::Err(rtARes.error().code, rtARes.error().message);

                RecordedSubPass subA;
                subA.rt = rtARes.value();
                subA.viewW = targetWf;
                subA.viewH = targetHf;
                for (const LayerRenderItem& subItem : tr.outgoingLayers) {
                    auto subDraw = prepareGeneralLayerDraw(subItem,
                                                           targetW,
                                                           targetH,
                                                           offscreenYuvPipeline.get(),
                                                           offscreenRgbaPipeline.get(),
                                                           batch,
                                                           ioSlotIdx,
                                                           outSubPasses,
                                                           outTransientTextures);
                    if (!subDraw) return subDraw;
                    if (subDraw->has_value()) {
                        subA.draws.push_back(**subDraw);
                    }
                }
                outSubPasses.push_back(std::move(subA));
                outTexPtr = texARes->get();
                outTransientTextures.push_back(std::move(texARes.value()));
            }

            QRhiTexture* inTexPtr = dummyTexY.get();
            if (hasIn) {
                auto texBRes = pool.acquire(
                    targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
                if (!texBRes) return core::Err(texBRes.error().code, texBRes.error().message);
                auto rtBRes = createTransientSubRt(texBRes->get());
                if (!rtBRes) return core::Err(rtBRes.error().code, rtBRes.error().message);

                RecordedSubPass subB;
                subB.rt = rtBRes.value();
                subB.viewW = targetWf;
                subB.viewH = targetHf;
                for (const LayerRenderItem& subItem : tr.incomingLayers) {
                    auto subDraw = prepareGeneralLayerDraw(subItem,
                                                           targetW,
                                                           targetH,
                                                           offscreenYuvPipeline.get(),
                                                           offscreenRgbaPipeline.get(),
                                                           batch,
                                                           ioSlotIdx,
                                                           outSubPasses,
                                                           outTransientTextures);
                    if (!subDraw) return subDraw;
                    if (subDraw->has_value()) {
                        subB.draws.push_back(**subDraw);
                    }
                }
                outSubPasses.push_back(std::move(subB));
                inTexPtr = texBRes->get();
                outTransientTextures.push_back(std::move(texBRes.value()));
            }

            // Record `transition.frag` into `transOutTex` so it composites cleanly onto any target pass
            auto transOutRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!transOutRes) {
                return core::Err(transOutRes.error().code, transOutRes.error().message);
            }
            auto transRtRes = createTransientSubRt(transOutRes->get());
            if (!transRtRes) {
                return core::Err(transRtRes.error().code, transRtRes.error().message);
            }

            LayerUniformBlock trUbo{};
            initIdentityFullScreenUbo(trUbo,
                                      rhi->clipSpaceCorrMatrix(),
                                      targetWf,
                                      targetHf,
                                      std::clamp(layer.opacity, 0.0f, 1.0f),
                                      rhi->isYUpInFramebuffer());
            trUbo.colorParams[0] = static_cast<float>(tr.shaderMode);
            trUbo.colorParams[1] = std::clamp(tr.progress01, 0.0f, 1.0f);
            trUbo.colorParams[2] = tr.softness;
            trUbo.colorParams[3] = tr.blurRadius;
            trUbo.solidColor[0] = tr.zoomFactor;
            trUbo.solidColor[1] = hasOut ? 1.0f : 0.0f;
            trUbo.solidColor[2] = hasIn ? 1.0f : 0.0f;

            auto trSlotRes = acquireLayerSlot(ioSlotIdx++, outTexPtr, inTexPtr);
            if (!trSlotRes) {
                return core::Err(trSlotRes.error().code, trSlotRes.error().message);
            }
            batch->updateDynamicBuffer(
                trSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &trUbo);

            RecordedSubPass transPass;
            transPass.rt = transRtRes.value();
            transPass.viewW = targetWf;
            transPass.viewH = targetHf;
            transPass.draws.push_back(
                PreparedDraw{offscreenTransitionPipeline.get(), trSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(transPass));

            QRhiTexture* finalTransTex = transOutRes->get();
            outTransientTextures.push_back(std::move(transOutRes.value()));

            auto blitRes = prepareFullScreenTextureDraw(
                finalTransTex, targetW, targetH, 1.0f, callerRgbaPipe, batch, ioSlotIdx);
            if (!blitRes) return core::Err(blitRes.error().code, blitRes.error().message);
            return std::optional<PreparedDraw>{blitRes.value()};
        }

        // 2. Filtered Leaf Layer (`rawLayerTex` -> `filter_layer.frag` -> `filteredTex`)
        if (layer.filter.has_value()) {
            LayerRenderItem rawCopy = layer;
            rawCopy.filter.reset();
            const float finalLayerOp = std::clamp(layer.opacity, 0.0f, 1.0f);
            rawCopy.opacity = 1.0f;

            auto rawDrawRes = prepareLeafLayerDraw(rawCopy,
                                                   targetW,
                                                   targetH,
                                                   offscreenYuvPipeline.get(),
                                                   offscreenRgbaPipeline.get(),
                                                   batch,
                                                   ioSlotIdx,
                                                   outTransientTextures);
            if (!rawDrawRes) return rawDrawRes;
            if (!rawDrawRes->has_value()) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            auto rawTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!rawTexRes) return core::Err(rawTexRes.error().code, rawTexRes.error().message);
            auto rawRtRes = createTransientSubRt(rawTexRes->get());
            if (!rawRtRes) return core::Err(rawRtRes.error().code, rawRtRes.error().message);

            RecordedSubPass rawSub;
            rawSub.rt = rawRtRes.value();
            rawSub.viewW = targetWf;
            rawSub.viewH = targetHf;
            rawSub.draws.push_back(**rawDrawRes);
            outSubPasses.push_back(std::move(rawSub));

            auto filtTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!filtTexRes) return core::Err(filtTexRes.error().code, filtTexRes.error().message);
            auto filtRtRes = createTransientSubRt(filtTexRes->get());
            if (!filtRtRes) return core::Err(filtRtRes.error().code, filtRtRes.error().message);

            const FilterRenderParams& fp = *layer.filter;
            LayerUniformBlock fltUbo{};
            initIdentityFullScreenUbo(fltUbo,
                                      rhi->clipSpaceCorrMatrix(),
                                      targetWf,
                                      targetHf,
                                      finalLayerOp,
                                      rhi->isYUpInFramebuffer());
            fltUbo.colorParams[0] = fp.look.exposure;
            fltUbo.colorParams[1] = fp.look.contrast;
            fltUbo.colorParams[2] = fp.look.saturation;
            fltUbo.colorParams[3] = fp.look.vibrance;
            fltUbo.solidColor[0] = fp.look.temperature;
            fltUbo.solidColor[1] = fp.look.tint;
            fltUbo.solidColor[2] = fp.look.fadeLift;
            fltUbo.solidColor[3] = fp.look.vignette;
            fltUbo.extraParams0[0] = fp.look.shadowTint.x;
            fltUbo.extraParams0[1] = fp.look.shadowTint.y;
            fltUbo.extraParams0[2] = fp.look.shadowTint.z;
            fltUbo.extraParams0[3] = std::clamp(fp.intensity, 0.0f, 1.0f);
            fltUbo.extraParams1[0] = fp.look.highlightTint.x;
            fltUbo.extraParams1[1] = fp.look.highlightTint.y;
            fltUbo.extraParams1[2] = fp.look.highlightTint.z;

            auto fltSlotRes = acquireLayerSlot(ioSlotIdx++, rawTexRes->get(), dummyTexUV.get());
            if (!fltSlotRes) return core::Err(fltSlotRes.error().code, fltSlotRes.error().message);
            batch->updateDynamicBuffer(
                fltSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &fltUbo);

            RecordedSubPass fltSub;
            fltSub.rt = filtRtRes.value();
            fltSub.viewW = targetWf;
            fltSub.viewH = targetHf;
            fltSub.draws.push_back(
                PreparedDraw{offscreenFilterPipeline.get(), fltSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(fltSub));

            QRhiTexture* finalFiltTex = filtTexRes->get();
            outTransientTextures.push_back(std::move(rawTexRes.value()));
            outTransientTextures.push_back(std::move(filtTexRes.value()));

            auto blitRes = prepareFullScreenTextureDraw(
                finalFiltTex, targetW, targetH, 1.0f, callerRgbaPipe, batch, ioSlotIdx);
            if (!blitRes) return core::Err(blitRes.error().code, blitRes.error().message);
            return std::optional<PreparedDraw>{blitRes.value()};
        }

        // 3. Direct zero-overhead leaf layer draw!
        return prepareLeafLayerDraw(layer,
                                    targetW,
                                    targetH,
                                    callerYuvPipe,
                                    callerRgbaPipe,
                                    batch,
                                    ioSlotIdx,
                                    outTransientTextures);
    }
};

Compositor::Compositor(RhiContext& rhiContext, TexturePool& texturePool)
    : impl_(std::make_unique<Impl>(rhiContext, texturePool)) {}

Compositor::~Compositor() = default;

bool Compositor::usesNativeP010Textures() const noexcept {
    return impl_->useNativeP010;
}

core::Result<void> Compositor::recordCompositePass(
    QRhiCommandBuffer* cb,
    QRhiRenderTarget* target,
    QRhiRenderPassDescriptor* targetPassDesc,
    const RenderFrameDescriptor& desc,
    std::vector<PooledTexture>& outTransientTextures) {
    if (cb == nullptr || target == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Null QRhiCommandBuffer or QRhiRenderTarget");
    }
    if (desc.targetWidth == 0 || desc.targetHeight == 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "RenderFrameDescriptor target dimensions must be > 0");
    }

    // Release previous frame's sub-pass `QRhiTextureRenderTarget` wrappers safely
    impl_->frameTransientRts.clear();

    if (const auto initRes = impl_->ensureInitialized(targetPassDesc); !initRes) {
        return initRes;
    }

    QRhi* rhi = impl_->rhiCtx.rhi();
    QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();

    if (!impl_->geometryUploaded) {
        constexpr float kQuadVerts[8] = {
            0.0f, 0.0f,
            1.0f, 0.0f,
            0.0f, 1.0f,
            1.0f, 1.0f,
        };
        batch->uploadStaticBuffer(impl_->quadVbo.get(), kQuadVerts);
        impl_->geometryUploaded = true;
    }

    if (!impl_->dummyTexturesUploaded) {
        const QByteArray zero4(4, '\0');
        const QByteArray uvNeutral(8, static_cast<char>(128));
        const QByteArray white4(4, static_cast<char>(255));
        batch->uploadTexture(
            impl_->dummyTexY.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(zero4.constData(), 4))));
        batch->uploadTexture(
            impl_->dummyTexUV.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(uvNeutral.constData(), 8))));
        batch->uploadTexture(
            impl_->dummyTexMatte.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(white4.constData(), 4))));
        impl_->dummyTexturesUploaded = true;
    }

    const bool targetUsesExternalPipes =
        (targetPassDesc != nullptr && !impl_->offscreenPassDesc->isCompatible(targetPassDesc));
    QRhiGraphicsPipeline* mainYuvPipe = targetUsesExternalPipes
                                            ? impl_->externalYuvPipeline.get()
                                            : impl_->offscreenYuvPipeline.get();
    QRhiGraphicsPipeline* mainRgbaPipe = targetUsesExternalPipes
                                             ? impl_->externalRgbaPipeline.get()
                                             : impl_->offscreenRgbaPipeline.get();

    std::vector<Impl::RecordedSubPass> subPasses;
    std::vector<Impl::PreparedDraw> mainDraws;
    mainDraws.reserve(desc.layers.size());

    std::size_t slotIdx = 0;
    for (const LayerRenderItem& layer : desc.layers) {
        auto drawRes = impl_->prepareGeneralLayerDraw(layer,
                                                      desc.targetWidth,
                                                      desc.targetHeight,
                                                      mainYuvPipe,
                                                      mainRgbaPipe,
                                                      batch,
                                                      slotIdx,
                                                      subPasses,
                                                      outTransientTextures);
        if (!drawRes) {
            batch->release();
            return core::Err(drawRes.error().code, drawRes.error().message);
        }
        if (drawRes->has_value()) {
            mainDraws.push_back(**drawRes);
        }
    }

    const QRhiCommandBuffer::VertexInput vboBinding(impl_->quadVbo.get(), 0U);
    auto executeDrawList = [&](const std::vector<Impl::PreparedDraw>& draws,
                               float viewW,
                               float viewH) {
        QRhiGraphicsPipeline* activePipe = nullptr;
        for (const Impl::PreparedDraw& cmd : draws) {
            if (cmd.pipeline != activePipe) {
                activePipe = cmd.pipeline;
                cb->setGraphicsPipeline(activePipe);
                cb->setViewport(QRhiViewport(0.0f, 0.0f, viewW, viewH));
                cb->setVertexInput(0, 1, &vboBinding);
            }
            cb->setShaderResources(cmd.srb);
            cb->draw(4);
        }
    };

    // Execute any offscreen filter / transition sub-passes sequentially BEFORE `mainTarget` pass.
    // The very first `beginPass` consumes `batch` so all uploads complete upfront!
    QRhiResourceUpdateBatch* pendingBatch = batch;
    for (const Impl::RecordedSubPass& sp : subPasses) {
        cb->beginPass(sp.rt, sp.clearColor, {1.0f, 0}, pendingBatch);
        pendingBatch = nullptr;
        if (!sp.draws.empty()) {
            executeDrawList(sp.draws, sp.viewW, sp.viewH);
        }
        cb->endPass();
    }

    const QColor qClear = QColor::fromRgbF(std::clamp(desc.clearColor.r, 0.0f, 1.0f),
                                           std::clamp(desc.clearColor.g, 0.0f, 1.0f),
                                           std::clamp(desc.clearColor.b, 0.0f, 1.0f),
                                           std::clamp(desc.clearColor.a, 0.0f, 1.0f));
    const auto targetWf = static_cast<float>(desc.targetWidth);
    const auto targetHf = static_cast<float>(desc.targetHeight);

    cb->beginPass(target, qClear, {1.0f, 0}, pendingBatch);
    if (!mainDraws.empty()) {
        executeDrawList(mainDraws, targetWf, targetHf);
    }
    cb->endPass();
    return {};
}

core::Result<PooledTexture> Compositor::renderOffscreen(const RenderFrameDescriptor& desc) {
    if (desc.targetWidth == 0 || desc.targetHeight == 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "RenderFrameDescriptor target dimensions must be > 0");
    }

    QRhi* rhi = impl_->rhiCtx.rhi();
    if (rhi == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi context is null");
    }

    auto outTexRes = impl_->pool.acquire(
        desc.targetWidth,
        desc.targetHeight,
        QRhiTexture::RGBA8,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource);
    if (!outTexRes) {
        return core::Err(outTexRes.error().code, outTexRes.error().message);
    }

    if (const auto initRes = impl_->ensureInitialized(nullptr); !initRes) {
        return core::Err(initRes.error().code, initRes.error().message);
    }

    std::unique_ptr<QRhiTextureRenderTarget> rt(rhi->newTextureRenderTarget(
        QRhiTextureRenderTargetDescription(QRhiColorAttachment(outTexRes->get()))));
    rt->setRenderPassDescriptor(impl_->offscreenPassDesc.get());
    if (!rt->create()) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Failed to create offscreen QRhiTextureRenderTarget");
    }

    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess || cb == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi::beginOffscreenFrame failed");
    }

    std::vector<PooledTexture> transientPlanes;
    const auto passRes = recordCompositePass(
        cb, rt.get(), impl_->offscreenPassDesc.get(), desc, transientPlanes);
    if (!passRes) {
        (void)rhi->endOffscreenFrame();
        return core::Err(passRes.error().code, passRes.error().message);
    }

    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi::endOffscreenFrame failed");
    }

    return std::move(outTexRes.value());
}

core::Result<ReadbackRgbaFrame> Compositor::renderToRgba8(const RenderFrameDescriptor& desc) {
    auto outTexRes = renderOffscreen(desc);
    if (!outTexRes) {
        return core::Err(outTexRes.error().code, outTexRes.error().message);
    }
    return ReadbackHelper::readbackTexture(impl_->rhiCtx.rhi(), outTexRes->get());
}

core::Result<void> Compositor::recordDualCompositePass(
    QRhiCommandBuffer* cb,
    QRhiRenderTarget* target,
    QRhiRenderPassDescriptor* targetPassDesc,
    const DualRenderFrameDescriptor& dualDesc,
    std::vector<PooledTexture>& outTransientTextures) {
    if (cb == nullptr || target == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Null QRhiCommandBuffer or QRhiRenderTarget");
    }
    if (dualDesc.targetWidth < 4 || dualDesc.targetHeight < 2) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "DualRenderFrameDescriptor target dimensions must be >= 4x2");
    }

    impl_->frameTransientRts.clear();

    if (const auto initRes = impl_->ensureInitialized(targetPassDesc); !initRes) {
        return initRes;
    }

    QRhi* rhi = impl_->rhiCtx.rhi();
    QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();

    if (!impl_->geometryUploaded) {
        constexpr float kQuadVerts[8] = {
            0.0f, 0.0f,
            1.0f, 0.0f,
            0.0f, 1.0f,
            1.0f, 1.0f,
        };
        batch->uploadStaticBuffer(impl_->quadVbo.get(), kQuadVerts);
        impl_->geometryUploaded = true;
    }

    if (!impl_->dummyTexturesUploaded) {
        const QByteArray zero4(4, '\0');
        const QByteArray uvNeutral(8, static_cast<char>(128));
        const QByteArray white4(4, static_cast<char>(255));
        batch->uploadTexture(
            impl_->dummyTexY.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(zero4.constData(), 4))));
        batch->uploadTexture(
            impl_->dummyTexUV.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(uvNeutral.constData(), 8))));
        batch->uploadTexture(
            impl_->dummyTexMatte.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(white4.constData(), 4))));
        impl_->dummyTexturesUploaded = true;
    }

    const bool targetUsesExternalPipes =
        (targetPassDesc != nullptr && !impl_->offscreenPassDesc->isCompatible(targetPassDesc));
    QRhiGraphicsPipeline* mainRgbaPipe = targetUsesExternalPipes
                                             ? impl_->externalRgbaPipeline.get()
                                             : impl_->offscreenRgbaPipeline.get();

    std::vector<Impl::RecordedSubPass> subPasses;
    std::size_t slotIdx = 0;

    auto preparePaneTexture = [&](const RenderFrameDescriptor& pane) -> core::Result<QRhiTexture*> {
        const std::uint32_t pw = std::max<std::uint32_t>(2U, pane.targetWidth);
        const std::uint32_t ph = std::max<std::uint32_t>(2U, pane.targetHeight);
        auto paneTexRes = impl_->pool.acquire(pw, ph, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
        if (!paneTexRes) {
            return core::Err(paneTexRes.error().code, paneTexRes.error().message);
        }
        auto paneRtRes = impl_->createTransientSubRt(paneTexRes->get());
        if (!paneRtRes) {
            return core::Err(paneRtRes.error().code, paneRtRes.error().message);
        }

        Impl::RecordedSubPass panePass;
        panePass.rt = paneRtRes.value();
        panePass.clearColor = QColor::fromRgbF(std::clamp(pane.clearColor.r, 0.0f, 1.0f),
                                               std::clamp(pane.clearColor.g, 0.0f, 1.0f),
                                               std::clamp(pane.clearColor.b, 0.0f, 1.0f),
                                               std::clamp(pane.clearColor.a, 0.0f, 1.0f));
        panePass.viewW = static_cast<float>(pw);
        panePass.viewH = static_cast<float>(ph);

        for (const LayerRenderItem& layer : pane.layers) {
            auto drawRes = impl_->prepareGeneralLayerDraw(layer,
                                                          pw,
                                                          ph,
                                                          impl_->offscreenYuvPipeline.get(),
                                                          impl_->offscreenRgbaPipeline.get(),
                                                          batch,
                                                          slotIdx,
                                                          subPasses,
                                                          outTransientTextures);
            if (!drawRes) {
                return core::Err(drawRes.error().code, drawRes.error().message);
            }
            if (drawRes->has_value()) {
                panePass.draws.push_back(**drawRes);
            }
        }

        subPasses.push_back(std::move(panePass));
        QRhiTexture* rawPtr = paneTexRes->get();
        outTransientTextures.push_back(std::move(paneTexRes.value()));
        return rawPtr;
    };

    auto computePaneViewport = [&](float boxX,
                                   float boxW,
                                   float boxH,
                                   std::uint32_t srcW,
                                   std::uint32_t srcH) noexcept -> QRhiViewport {
        const float sw = static_cast<float>(std::max<std::uint32_t>(2U, srcW));
        const float sh = static_cast<float>(std::max<std::uint32_t>(2U, srcH));
        const float s = std::min(boxW / sw, boxH / sh);
        const float vpW = std::max(2.0f, sw * s);
        const float vpH = std::max(2.0f, sh * s);
        const float vpX = boxX + (boxW - vpW) * 0.5f;
        const float vpY = (boxH - vpH) * 0.5f;
        return QRhiViewport(vpX, vpY, vpW, vpH);
    };

    const float totalWf = static_cast<float>(dualDesc.targetWidth);
    const float totalHf = static_cast<float>(dualDesc.targetHeight);
    const float halfWf = totalWf * 0.5f;
    constexpr float kGutterPx = 4.0f;
    const float paneBoxW = std::max(2.0f, halfWf - kGutterPx * 0.5f);

    std::optional<Impl::PreparedDraw> leftBlit;
    QRhiViewport leftVp(0.0f, 0.0f, paneBoxW, totalHf);
    if (dualDesc.leftFrame != nullptr) {
        auto leftTexRes = preparePaneTexture(*dualDesc.leftFrame);
        if (!leftTexRes) {
            batch->release();
            return core::Err(leftTexRes.error().code, leftTexRes.error().message);
        }
        auto blitRes = impl_->prepareFullScreenTextureDraw(leftTexRes.value(),
                                                           dualDesc.leftFrame->targetWidth,
                                                           dualDesc.leftFrame->targetHeight,
                                                           1.0f,
                                                           mainRgbaPipe,
                                                           batch,
                                                           slotIdx);
        if (!blitRes) {
            batch->release();
            return core::Err(blitRes.error().code, blitRes.error().message);
        }
        leftBlit = blitRes.value();
        leftVp = computePaneViewport(0.0f,
                                     paneBoxW,
                                     totalHf,
                                     dualDesc.leftFrame->targetWidth,
                                     dualDesc.leftFrame->targetHeight);
    }

    std::optional<Impl::PreparedDraw> rightBlit;
    QRhiViewport rightVp(halfWf + kGutterPx * 0.5f, 0.0f, paneBoxW, totalHf);
    if (dualDesc.rightFrame != nullptr) {
        auto rightTexRes = preparePaneTexture(*dualDesc.rightFrame);
        if (!rightTexRes) {
            batch->release();
            return core::Err(rightTexRes.error().code, rightTexRes.error().message);
        }
        auto blitRes = impl_->prepareFullScreenTextureDraw(rightTexRes.value(),
                                                           dualDesc.rightFrame->targetWidth,
                                                           dualDesc.rightFrame->targetHeight,
                                                           1.0f,
                                                           mainRgbaPipe,
                                                           batch,
                                                           slotIdx);
        if (!blitRes) {
            batch->release();
            return core::Err(blitRes.error().code, blitRes.error().message);
        }
        rightBlit = blitRes.value();
        rightVp = computePaneViewport(halfWf + kGutterPx * 0.5f,
                                      paneBoxW,
                                      totalHf,
                                      dualDesc.rightFrame->targetWidth,
                                      dualDesc.rightFrame->targetHeight);
    }

    const QRhiCommandBuffer::VertexInput vboBinding(impl_->quadVbo.get(), 0U);
    auto executeDrawList = [&](const std::vector<Impl::PreparedDraw>& draws,
                               float viewW,
                               float viewH) {
        QRhiGraphicsPipeline* activePipe = nullptr;
        for (const Impl::PreparedDraw& cmd : draws) {
            if (cmd.pipeline != activePipe) {
                activePipe = cmd.pipeline;
                cb->setGraphicsPipeline(activePipe);
                cb->setViewport(QRhiViewport(0.0f, 0.0f, viewW, viewH));
                cb->setVertexInput(0, 1, &vboBinding);
            }
            cb->setShaderResources(cmd.srb);
            cb->draw(4);
        }
    };

    QRhiResourceUpdateBatch* pendingBatch = batch;
    for (const Impl::RecordedSubPass& sp : subPasses) {
        cb->beginPass(sp.rt, sp.clearColor, {1.0f, 0}, pendingBatch);
        pendingBatch = nullptr;
        if (!sp.draws.empty()) {
            executeDrawList(sp.draws, sp.viewW, sp.viewH);
        }
        cb->endPass();
    }

    const QColor qClear = QColor::fromRgbF(std::clamp(dualDesc.clearColor.r, 0.0f, 1.0f),
                                           std::clamp(dualDesc.clearColor.g, 0.0f, 1.0f),
                                           std::clamp(dualDesc.clearColor.b, 0.0f, 1.0f),
                                           std::clamp(dualDesc.clearColor.a, 0.0f, 1.0f));
    cb->beginPass(target, qClear, {1.0f, 0}, pendingBatch);
    if (leftBlit.has_value()) {
        cb->setGraphicsPipeline(leftBlit->pipeline);
        cb->setViewport(leftVp);
        cb->setVertexInput(0, 1, &vboBinding);
        cb->setShaderResources(leftBlit->srb);
        cb->draw(4);
    }
    if (rightBlit.has_value()) {
        cb->setGraphicsPipeline(rightBlit->pipeline);
        cb->setViewport(rightVp);
        cb->setVertexInput(0, 1, &vboBinding);
        cb->setShaderResources(rightBlit->srb);
        cb->draw(4);
    }
    cb->endPass();
    return {};
}

core::Result<ReadbackRgbaFrame> Compositor::renderDualToRgba8(
    const DualRenderFrameDescriptor& dualDesc) {
    if (dualDesc.targetWidth < 4 || dualDesc.targetHeight < 2) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "DualRenderFrameDescriptor target dimensions must be >= 4x2");
    }

    QRhi* rhi = impl_->rhiCtx.rhi();
    if (rhi == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi context is null");
    }

    auto outTexRes = impl_->pool.acquire(
        dualDesc.targetWidth,
        dualDesc.targetHeight,
        QRhiTexture::RGBA8,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource);
    if (!outTexRes) {
        return core::Err(outTexRes.error().code, outTexRes.error().message);
    }

    if (const auto initRes = impl_->ensureInitialized(nullptr); !initRes) {
        return core::Err(initRes.error().code, initRes.error().message);
    }

    std::unique_ptr<QRhiTextureRenderTarget> rt(rhi->newTextureRenderTarget(
        QRhiTextureRenderTargetDescription(QRhiColorAttachment(outTexRes->get()))));
    rt->setRenderPassDescriptor(impl_->offscreenPassDesc.get());
    if (!rt->create()) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Failed to create offscreen Dual QRhiTextureRenderTarget");
    }

    QRhiCommandBuffer* cb = nullptr;
    if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess || cb == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi::beginOffscreenFrame failed");
    }

    std::vector<PooledTexture> transientPlanes;
    const auto passRes = recordDualCompositePass(
        cb, rt.get(), impl_->offscreenPassDesc.get(), dualDesc, transientPlanes);
    if (!passRes) {
        (void)rhi->endOffscreenFrame();
        return core::Err(passRes.error().code, passRes.error().message);
    }

    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi::endOffscreenFrame failed");
    }

    return ReadbackHelper::readbackTexture(rhi, outTexRes->get());
}

} // namespace cutpro::render
