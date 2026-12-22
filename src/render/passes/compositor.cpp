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

// Matches `layout(std140, binding = 0) uniform LayerUniforms` in compositor.vert & nv12_layer.frag
struct alignas(16) LayerUniformBlock {
    float clipSpaceCorr[16]{};
    float canvasAndBase[4]{};    // targetW, targetH, baseW, baseH
    float posAndScale[4]{};      // posX, posY, effScaleX, effScaleY
    float anchorAndRot[4]{};     // anchorX, anchorY, cosTheta, sinTheta
    float cropRect[4]{};         // left, top, right, bottom
    float colorParams[4]{};      // layerMode(0=YUV,1=Solid), isP010, matrixId, isFullRange
    float opacityAndOrient[4]{}; // opacity, sourceRotQuad(0..3), gradeSeam, maskSeam
    float solidColor[4]{};       // r, g, b, a
};
static_assert(sizeof(LayerUniformBlock) == 176, "std140 LayerUniformBlock size mismatch");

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

// Software fallback downsampling P010LE (10-bit in upper bits of uint16) to 8-bit NV12
// if a GPU/RHI backend does not support `R16`/`RG16` UNORM textures.
[[nodiscard]] QByteArray downsampleP010PlaneTo8Bit(const std::uint8_t* srcBytes,
                                                   std::uint32_t srcStrideBytes,
                                                   std::uint32_t samplesPerRow,
                                                   std::uint32_t rows) {
    QByteArray out(static_cast<qsizetype>(samplesPerRow) * static_cast<qsizetype>(rows),
                   Qt::Uninitialized);
    auto* dst = reinterpret_cast<std::uint8_t*>(out.data());
    for (std::uint32_t r = 0; r < rows; ++r) {
        const auto* row16 =
            reinterpret_cast<const std::uint16_t*>(srcBytes + static_cast<std::size_t>(r) * srcStrideBytes);
        std::uint8_t* dstRow = dst + static_cast<std::size_t>(r) * samplesPerRow;
        for (std::uint32_t c = 0; c < samplesPerRow; ++c) {
            // P010 word = (val10 << 6); shifting right by 8 yields top 8 bits (val10 >> 2)
            dstRow[c] = static_cast<std::uint8_t>(row16[c] >> 8U);
        }
    }
    return out;
}

} // namespace

struct Compositor::Impl {
    struct LayerSlot {
        std::unique_ptr<QRhiBuffer> ubo;
        std::unique_ptr<QRhiShaderResourceBindings> srb;
        QRhiTexture* boundY = nullptr;
        QRhiTexture* boundUV = nullptr;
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
    QShader fragShader;

    std::unique_ptr<QRhiBuffer> quadVbo;
    std::unique_ptr<QRhiSampler> linearSampler;
    std::unique_ptr<QRhiTexture> dummyTexY;
    std::unique_ptr<QRhiTexture> dummyTexUV;
    std::unique_ptr<QRhiShaderResourceBindings> layoutTemplateSrb;
    std::unique_ptr<QRhiRenderPassDescriptor> offscreenPassDesc;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;

    std::vector<LayerSlot> layerSlots;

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
        layerSlots.clear();
        pipeline.reset();
        offscreenPassDesc.reset();
        layoutTemplateSrb.reset();
        dummyTexUV.reset();
        dummyTexY.reset();
        linearSampler.reset();
        quadVbo.reset();
        initialized = false;
        geometryUploaded = false;
        dummyTexturesUploaded = false;
    }

    [[nodiscard]] core::Result<void> ensureInitialized(QRhiRenderPassDescriptor* compatiblePassDesc) {
        QRhi* rhi = rhiCtx.rhi();
        if (!rhiAlive || rhi == nullptr) {
            return core::Err(core::ErrorCode::InvalidState, "QRhi context is null or destroyed");
        }

        if (!initialized) {
            auto vsRes = loadEmbeddedShader(":/cutpro/shaders/compositor.vert.qsb");
            if (!vsRes) {
                return core::Err(vsRes.error().code, vsRes.error().message);
            }
            auto fsRes = loadEmbeddedShader(":/cutpro/shaders/nv12_layer.frag.qsb");
            if (!fsRes) {
                return core::Err(fsRes.error().code, fsRes.error().message);
            }
            vertShader = std::move(vsRes.value());
            fragShader = std::move(fsRes.value());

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
                return core::Err(core::ErrorCode::InvalidState, "Failed to create YUV sampler");
            }

            dummyTexY.reset(rhi->newTexture(QRhiTexture::R8, QSize(2, 2), 1));
            dummyTexUV.reset(rhi->newTexture(QRhiTexture::RG8, QSize(2, 2), 1));
            if (!dummyTexY || !dummyTexY->create() || !dummyTexUV || !dummyTexUV->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create fallback dummy YUV textures");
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
            });
            if (!layoutTemplateSrb->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Failed to create template SRB");
            }

            useNativeP010 = rhiCtx.isP010TextureSupported();
            initialized = true;
        }

        if (!pipeline || (compatiblePassDesc != nullptr &&
                          !pipeline->renderPassDescriptor()->isCompatible(compatiblePassDesc))) {
            QRhiRenderPassDescriptor* rpToUse = compatiblePassDesc;
            if (rpToUse == nullptr) {
                if (!offscreenPassDesc) {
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
                        rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(
                            QRhiColorAttachment(probeTex.get()))));
                    offscreenPassDesc.reset(probeRt->newCompatibleRenderPassDescriptor());
                    if (!offscreenPassDesc) {
                        return core::Err(core::ErrorCode::InvalidState,
                                         "Failed to create compatible render pass descriptor");
                    }
                }
                rpToUse = offscreenPassDesc.get();
            }

            auto newPipe = std::unique_ptr<QRhiGraphicsPipeline>(rhi->newGraphicsPipeline());
            newPipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
            newPipe->setCullMode(QRhiGraphicsPipeline::None);
            newPipe->setShaderStages({
                QRhiShaderStage(QRhiShaderStage::Vertex, vertShader),
                QRhiShaderStage(QRhiShaderStage::Fragment, fragShader),
            });

            QRhiVertexInputLayout vLayout;
            vLayout.setBindings({QRhiVertexInputBinding(2 * sizeof(float))});
            vLayout.setAttributes(
                {QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0)});
            newPipe->setVertexInputLayout(vLayout);

            QRhiGraphicsPipeline::TargetBlend premulBlend;
            premulBlend.enable = true;
            premulBlend.srcColor = QRhiGraphicsPipeline::One;
            premulBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            premulBlend.opColor = QRhiGraphicsPipeline::Add;
            premulBlend.srcAlpha = QRhiGraphicsPipeline::One;
            premulBlend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            premulBlend.opAlpha = QRhiGraphicsPipeline::Add;
            newPipe->setTargetBlends({premulBlend});

            newPipe->setShaderResourceBindings(layoutTemplateSrb.get());
            newPipe->setRenderPassDescriptor(rpToUse);

            if (!newPipe->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create QRhi compositor graphics pipeline");
            }
            pipeline = std::move(newPipe);
        }

        return {};
    }

    [[nodiscard]] core::Result<LayerSlot*> acquireLayerSlot(std::size_t index,
                                                            QRhiTexture* texY,
                                                            QRhiTexture* texUV) {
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
        if (slot.boundY != texY || slot.boundUV != texUV) {
            slot.srb->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(
                    0,
                    QRhiShaderResourceBinding::VertexStage |
                        QRhiShaderResourceBinding::FragmentStage,
                    slot.ubo.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    1, QRhiShaderResourceBinding::FragmentStage, texY, linearSampler.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    2, QRhiShaderResourceBinding::FragmentStage, texUV, linearSampler.get()),
            });
            if (!slot.srb->create()) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to bind per-layer YUV shader resources");
            }
            slot.boundY = texY;
            slot.boundUV = texUV;
        }
        return &slot;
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
        batch->uploadTexture(
            impl_->dummyTexY.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(zero4.constData(), 4))));
        batch->uploadTexture(
            impl_->dummyTexUV.get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(uvNeutral.constData(), 8))));
        impl_->dummyTexturesUploaded = true;
    }

    const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
    const auto targetWf = static_cast<float>(desc.targetWidth);
    const auto targetHf = static_cast<float>(desc.targetHeight);

    struct PreparedDraw {
        QRhiShaderResourceBindings* srb = nullptr;
    };
    std::vector<PreparedDraw> draws;
    draws.reserve(desc.layers.size());

    std::size_t slotIdx = 0;
    for (const LayerRenderItem& layer : desc.layers) {
        const float clampedOpacity = std::clamp(layer.opacity, 0.0f, 1.0f);
        if (clampedOpacity <= 0.0f) {
            continue;
        }
        const bool hasVideo = (layer.videoFrame != nullptr && layer.videoFrame->byteSize() > 0);
        const bool hasSolid = (!hasVideo && layer.solidColor.has_value());
        if (!hasVideo && !hasSolid) {
            continue;
        }

        QRhiTexture* texY = impl_->dummyTexY.get();
        QRhiTexture* texUV = impl_->dummyTexUV.get();
        bool layerUsesNativeP010 = false;
        float baseW = targetWf;
        float baseH = targetHf;
        int rotQuad = 0;

        if (hasVideo) {
            const media::VideoFrame& vf = *layer.videoFrame;
            if (vf.width < 2 || vf.height < 2) {
                continue;
            }
            const std::uint32_t uvW = vf.width / 2U;
            const std::uint32_t uvH = vf.height / 2U;

            const bool srcIsP010 = (vf.format == media::VideoPixelFormat::P010LE);
            layerUsesNativeP010 = (srcIsP010 && impl_->useNativeP010);

            const QRhiTexture::Format fmtY =
                layerUsesNativeP010 ? QRhiTexture::R16 : QRhiTexture::R8;
            const QRhiTexture::Format fmtUV =
                layerUsesNativeP010 ? QRhiTexture::RG16 : QRhiTexture::RG8;

            auto yTexRes = impl_->pool.acquire(vf.width, vf.height, fmtY);
            if (!yTexRes) {
                return core::Err(yTexRes.error().code, yTexRes.error().message);
            }
            auto uvTexRes = impl_->pool.acquire(uvW, uvH, fmtUV);
            if (!uvTexRes) {
                return core::Err(uvTexRes.error().code, uvTexRes.error().message);
            }

            QByteArray packedY;
            QByteArray packedUV;
            if (srcIsP010 && !layerUsesNativeP010) {
                packedY = downsampleP010PlaneTo8Bit(
                    vf.planeY.data(), vf.strideY, vf.width, vf.height);
                packedUV = downsampleP010PlaneTo8Bit(
                    vf.planeUV.data(), vf.strideUV, uvW * 2U, uvH);
            } else {
                const std::uint32_t bppY = layerUsesNativeP010 ? 2U : 1U;
                const std::uint32_t bppUV = layerUsesNativeP010 ? 4U : 2U;
                packedY = packTightPlaneRows(
                    vf.planeY.data(), vf.strideY, vf.width * bppY, vf.height);
                packedUV = packTightPlaneRows(
                    vf.planeUV.data(), vf.strideUV, uvW * bppUV, uvH);
            }

            batch->uploadTexture(
                yTexRes->get(),
                QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                    0, 0, QRhiTextureSubresourceUploadDescription(packedY))));
            batch->uploadTexture(
                uvTexRes->get(),
                QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                    0, 0, QRhiTextureSubresourceUploadDescription(packedUV))));

            texY = yTexRes->get();
            texUV = uvTexRes->get();
            outTransientTextures.push_back(std::move(yTexRes.value()));
            outTransientTextures.push_back(std::move(uvTexRes.value()));

            rotQuad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
            const float orientedSrcW =
                (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(vf.height)
                                               : static_cast<float>(vf.width);
            const float orientedSrcH =
                (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(vf.width)
                                               : static_cast<float>(vf.height);

            if (layer.fitMode == SpatialFitMode::Fit) {
                const float s = std::min(targetWf / orientedSrcW, targetHf / orientedSrcH);
                baseW = orientedSrcW * s;
                baseH = orientedSrcH * s;
            } else if (layer.fitMode == SpatialFitMode::Fill) {
                const float s = std::max(targetWf / orientedSrcW, targetHf / orientedSrcH);
                baseW = orientedSrcW * s;
                baseH = orientedSrcH * s;
            } else {
                baseW = targetWf;
                baseH = targetHf;
            }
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
            uboData.colorParams[0] = 0.0f; // YUV mode
            uboData.colorParams[1] = layerUsesNativeP010 ? 1.0f : 0.0f;
            uboData.colorParams[2] = static_cast<float>(mapMatrixCoefficientsId(cs.matrix));
            uboData.colorParams[3] = (cs.range == core::ColorRange::Full) ? 1.0f : 0.0f;
        } else {
            uboData.colorParams[0] = 1.0f; // SolidColor mode
            uboData.solidColor[0] = layer.solidColor->r;
            uboData.solidColor[1] = layer.solidColor->g;
            uboData.solidColor[2] = layer.solidColor->b;
            uboData.solidColor[3] = layer.solidColor->a;
        }

        uboData.opacityAndOrient[0] = clampedOpacity;
        uboData.opacityAndOrient[1] = static_cast<float>(rotQuad);
        uboData.opacityAndOrient[2] = 0.0f;
        uboData.opacityAndOrient[3] = 0.0f;

        auto slotRes = impl_->acquireLayerSlot(slotIdx++, texY, texUV);
        if (!slotRes) {
            batch->release();
            return core::Err(slotRes.error().code, slotRes.error().message);
        }
        Impl::LayerSlot* slot = slotRes.value();
        batch->updateDynamicBuffer(slot->ubo.get(), 0, sizeof(LayerUniformBlock), &uboData);
        draws.push_back(PreparedDraw{slot->srb.get()});
    }

    const QColor qClear = QColor::fromRgbF(std::clamp(desc.clearColor.r, 0.0f, 1.0f),
                                           std::clamp(desc.clearColor.g, 0.0f, 1.0f),
                                           std::clamp(desc.clearColor.b, 0.0f, 1.0f),
                                           std::clamp(desc.clearColor.a, 0.0f, 1.0f));

    cb->beginPass(target, qClear, {1.0f, 0}, batch);
    if (!draws.empty()) {
        cb->setGraphicsPipeline(impl_->pipeline.get());
        cb->setViewport(QRhiViewport(0.0f, 0.0f, targetWf, targetHf));
        const QRhiCommandBuffer::VertexInput vboBinding(impl_->quadVbo.get(), 0U);
        cb->setVertexInput(0, 1, &vboBinding);

        for (const PreparedDraw& cmd : draws) {
            cb->setShaderResources(cmd.srb);
            cb->draw(4);
        }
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

} // namespace cutpro::render
