#include <cutpro/render/passes/compositor.h>

#include <cutpro/core/model/transition_catalog.h>

#include <QtCore/QByteArray>
#include <QtCore/qfloat16.h>
#include <QtGui/QColor>
#include <QtGui/QMatrix4x4>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>

namespace cutpro::render {

namespace {

// Matches `layout(std140, binding = 0) uniform LayerUniforms` across `compositor.vert`,
// `nv12_layer.frag`, `rgba_layer.frag`, `filter_layer.frag`, `transition.frag`,
// `color_grade.frag`, and `blend_layer.frag`.
struct alignas(16) LayerUniformBlock {
    float clipSpaceCorr[16]{};
    float canvasAndBase[4]{};    // targetW, targetH, baseW, baseH
    float posAndScale[4]{};      // posX, posY, effScaleX, effScaleY
    float anchorAndRot[4]{};     // anchorX, anchorY, cosTheta, sinTheta
    float cropRect[4]{};         // left, top, right, bottom
    float colorParams[4]{};      // mode-specific params
    float opacityAndOrient[4]{}; // opacity, sourceRotQuad(0..3), flipSampleY(0/1), maskSeam
    float solidColor[4]{};       // r, g, b, a (or filter/transition/colorGrade params)
    float extraParams0[4]{};     // filter shadowTint / matte / colorGrade params
    float extraParams1[4]{};     // filter highlightTint / matte / colorGrade params
    float gradeWheelLift[4]{};   // lift.r, lift.g, lift.b, lift.luma
    float gradeWheelGamma[4]{};  // gamma.r, gamma.g, gamma.b, gamma.luma
    float gradeWheelGain[4]{};   // gain.r, gain.g, gain.b, gain.luma
    float gradeWheelOffset[4]{}; // offset.r, offset.g, offset.b, offset.luma
    float gradeLutMin[4]{};      // domainMin.xyz, curveLutWidth
    float gradeLutMax[4]{};      // domainMax.xyz, gradeEnabled(0/1)
    float perspective3D[4]{};    // rotateXRad, rotateYRad, perspectiveStrength, zDepthOffset
    float gradeHsl[8][4]{};      // hueShift, saturationShift, lightnessShift per HSL range
    float gradeDetail[4]{};      // sharpen, hslSecondaryActive(0/1)
};
static_assert(sizeof(LayerUniformBlock) == 464, "std140 LayerUniformBlock size mismatch");

struct alignas(16) BeautyGpuFace {
    float box[4]{};   // upright x, y, w, h
    float eyes[4]{};  // leftEye.xy, rightEye.xy
    float mouth[4]{}; // mouth.xy, confidence, headTiltRad
    float pad[4]{};
};

struct alignas(16) BeautyUniformBlock {
    // Matches `compositor.vert` `LayerUniforms` through offset 320 (`perspective3D`).
    float clipSpaceCorr[16]{};
    float canvasAndBase[4]{};
    float posAndScale[4]{};
    float anchorAndRot[4]{};
    float cropRect[4]{};
    float colorParams[4]{};
    float opacityAndOrient[4]{};
    float solidColor[4]{};
    float extraParams0[4]{};
    float extraParams1[4]{};
    float gradeWheelLift[4]{};
    float gradeWheelGamma[4]{};
    float gradeWheelGain[4]{};
    float gradeWheelOffset[4]{};
    float gradeLutMin[4]{};
    float gradeLutMax[4]{};
    float perspective3D[4]{};
    float frameInfo[4]{};    // texelX, texelY, faceCount, sourceRotQuad
    float faceParams0[4]{};  // smooth, evenTone, brighten, darkCircles
    float faceParams1[4]{};  // brightenEyes, whitenTeeth, slimFace, enlargeEyes
    float faceParams2[4]{};  // noseSize, bodySlim, bodyWaist, bodyLegs
    float bodyParams[4]{};   // bodyShoulders, bodyEnabled, uprightAspect, reserved
    float lipColor[4]{};     // r, g, b, strength
    float blushColor[4]{};   // r, g, b, strength
    float shadowColor[4]{};  // r, g, b, strength
    float browColor[4]{};    // r, g, b, strength
    BeautyGpuFace faces[4]{};
};
static_assert(offsetof(BeautyUniformBlock, opacityAndOrient) == 144,
              "std140 BeautyUniformBlock opacityAndOrient offset mismatch");
static_assert(offsetof(BeautyUniformBlock, perspective3D) == 304,
              "std140 BeautyUniformBlock perspective3D offset mismatch");
static_assert(sizeof(BeautyUniformBlock) == 720, "std140 BeautyUniformBlock size mismatch");

struct alignas(16) RelightUniformBlock {
    // Matches `compositor.vert` `LayerUniforms` through offset 320 (`perspective3D`).
    float clipSpaceCorr[16]{};
    float canvasAndBase[4]{};
    float posAndScale[4]{};
    float anchorAndRot[4]{};
    float cropRect[4]{};
    float colorParams[4]{};
    float opacityAndOrient[4]{};
    float solidColor[4]{};
    float extraParams0[4]{};
    float extraParams1[4]{};
    float gradeWheelLift[4]{};
    float gradeWheelGamma[4]{};
    float gradeWheelGain[4]{};
    float gradeWheelOffset[4]{};
    float gradeLutMin[4]{};
    float gradeLutMax[4]{};
    float perspective3D[4]{};
    float frameInfo[4]{};     // texelX, texelY, faceCount, sourceRotQuad
    float lightPosAndSize[4]{}; // posX, posY, size, softness
    float lightColorStr[4]{}; // r, g, b, strength
    float lightOptions[4]{};  // ambient, subjectBoost, hasMatte, uprightAspect
    BeautyGpuFace faces[4]{};
};
static_assert(offsetof(RelightUniformBlock, opacityAndOrient) == 144,
              "std140 RelightUniformBlock opacityAndOrient offset mismatch");
static_assert(offsetof(RelightUniformBlock, perspective3D) == 304,
              "std140 RelightUniformBlock perspective3D offset mismatch");
static_assert(sizeof(RelightUniformBlock) == 640, "std140 RelightUniformBlock size mismatch");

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

[[nodiscard]] bool needsBackdropAccumulation(std::span<const LayerRenderItem> layers) noexcept {
    for (const LayerRenderItem& l : layers) {
        if (l.isAdjustmentLayer || l.blendMode != core::BlendMode::Normal) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] QColor toQColor(core::ColorRGBA c) noexcept {
    return QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f),
                            std::clamp(c.g, 0.0f, 1.0f),
                            std::clamp(c.b, 0.0f, 1.0f),
                            std::clamp(c.a, 0.0f, 1.0f));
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

    struct BeautySlot {
        std::unique_ptr<QRhiBuffer> ubo;
        std::unique_ptr<QRhiShaderResourceBindings> srb;
        QRhiTexture* boundTex = nullptr;
    };

    struct RelightSlot {
        std::unique_ptr<QRhiBuffer> ubo;
        std::unique_ptr<QRhiShaderResourceBindings> srb;
        QRhiTexture* boundTexFrame = nullptr;
        QRhiTexture* boundTexMatte = nullptr;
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

    struct CachedDeviceLut3D {
        std::string cacheKey;
        const PackedCubeLut2D* sourcePtr = nullptr;
        PooledTexture texture;
        std::uint64_t lastUsedTick = 0;
    };

    RhiContext& rhiCtx;
    QRhi* rawRhi = nullptr;
    TexturePool& pool;
    bool rhiAlive = false;
    bool initialized = false;
    bool geometryUploaded = false;
    bool dummyTexturesUploaded = false;
    bool useNativeP010 = false;
    bool useFloat16Lut = false;

    QShader vertShader;
    QShader yuvFragShader;
    QShader rgbaFragShader;
    QShader filterFragShader;
    QShader transitionFragShader;
    QShader transitionAdvancedFragShader;
    QShader colorGradeFragShader;
    QShader blendFragShader;
    QShader blurBackdropFragShader;
    QShader chromaKeyFragShader;
    QShader motionBlurFragShader;
    QShader opticalFlowBlendFragShader;
    QShader videoCleanupFragShader;
    QShader beautyFragShader;
    QShader relightFragShader;
    QShader videoFxStylizeFragShader;
    QShader videoFxOverlaysFragShader;

    std::unique_ptr<QRhiBuffer> quadVbo;
    std::unique_ptr<QRhiSampler> linearSampler;
    std::unique_ptr<QRhiTexture> dummyTexY;
    std::unique_ptr<QRhiTexture> dummyTexUV;
    std::unique_ptr<QRhiTexture> dummyTexMatte;
    std::unique_ptr<QRhiShaderResourceBindings> layoutTemplateSrb;
    std::unique_ptr<QRhiShaderResourceBindings> beautyLayoutTemplateSrb;
    std::unique_ptr<QRhiShaderResourceBindings> relightLayoutTemplateSrb;
    std::unique_ptr<QRhiRenderPassDescriptor> offscreenPassDesc;

    // Pipelines targeting `offscreenPassDesc` (for sub-passes & headless `renderOffscreen`)
    std::unique_ptr<QRhiGraphicsPipeline> offscreenYuvPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenRgbaPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenRgbaReplacePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenFilterPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenTransitionPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenTransitionAdvancedPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenColorGradePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenBlendPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenBlurBackdropPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenChromaKeyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenMotionBlurPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenOpticalFlowPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenVideoCleanupPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenBeautyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenRelightPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenVideoFxStylizePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> offscreenVideoFxOverlaysPipeline;

    // Pipelines targeting external `targetPassDesc` when different from `offscreenPassDesc`
    std::unique_ptr<QRhiGraphicsPipeline> externalYuvPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> externalRgbaPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> externalRgbaReplacePipeline;

    std::vector<LayerSlot> layerSlots;
    std::vector<BeautySlot> beautySlots;
    std::size_t beautySlotCursor = 0;
    std::vector<RelightSlot> relightSlots;
    std::size_t relightSlotCursor = 0;
    std::vector<CachedDeviceLut3D> cachedLut3dTextures;
    std::uint64_t lutCacheTick = 1;
    // Transition wipe mattes kept on the GPU across frames (the plane pointer keeps the key unique)
    struct CachedDeviceMatte {
        std::shared_ptr<const R8MattePlane> source;
        PooledTexture texture;
        std::uint64_t lastUsedTick = 0;
    };
    std::vector<CachedDeviceMatte> cachedLumaMattes;
    std::uint64_t lumaMatteTick = 0;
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
        cachedLut3dTextures.clear();
        cachedLumaMattes.clear();
        layerSlots.clear();
        beautySlots.clear();
        relightSlots.clear();
        externalRgbaReplacePipeline.reset();
        externalRgbaPipeline.reset();
        externalYuvPipeline.reset();
        offscreenVideoFxOverlaysPipeline.reset();
        offscreenVideoFxStylizePipeline.reset();
        offscreenOpticalFlowPipeline.reset();
        offscreenBeautyPipeline.reset();
        offscreenRelightPipeline.reset();
        offscreenVideoCleanupPipeline.reset();
        offscreenMotionBlurPipeline.reset();
        offscreenChromaKeyPipeline.reset();
        offscreenBlurBackdropPipeline.reset();
        offscreenBlendPipeline.reset();
        offscreenColorGradePipeline.reset();
        offscreenTransitionAdvancedPipeline.reset();
        offscreenTransitionPipeline.reset();
        offscreenFilterPipeline.reset();
        offscreenRgbaReplacePipeline.reset();
        offscreenRgbaPipeline.reset();
        offscreenYuvPipeline.reset();
        offscreenPassDesc.reset();
        layoutTemplateSrb.reset();
        beautyLayoutTemplateSrb.reset();
        relightLayoutTemplateSrb.reset();
        relightFragShader = QShader{};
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
        QRhiRenderPassDescriptor* rpToUse,
        bool enablePremulBlend = true) {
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

        QRhiGraphicsPipeline::TargetBlend targetBlend;
        targetBlend.enable = enablePremulBlend;
        if (enablePremulBlend) {
            targetBlend.srcColor = QRhiGraphicsPipeline::One;
            targetBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            targetBlend.opColor = QRhiGraphicsPipeline::Add;
            targetBlend.srcAlpha = QRhiGraphicsPipeline::One;
            targetBlend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            targetBlend.opAlpha = QRhiGraphicsPipeline::Add;
        }
        pipe->setTargetBlends({targetBlend});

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
            auto transAdvFsRes = loadEmbeddedShader(":/cutpro/shaders/transition_advanced.frag.qsb");
            if (!transAdvFsRes) {
                return core::Err(transAdvFsRes.error().code, transAdvFsRes.error().message);
            }
            auto gradeFsRes = loadEmbeddedShader(":/cutpro/shaders/color_grade.frag.qsb");
            if (!gradeFsRes) return core::Err(gradeFsRes.error().code, gradeFsRes.error().message);
            auto blendFsRes = loadEmbeddedShader(":/cutpro/shaders/blend_layer.frag.qsb");
            if (!blendFsRes) return core::Err(blendFsRes.error().code, blendFsRes.error().message);
            auto blurBgFsRes = loadEmbeddedShader(":/cutpro/shaders/blur_backdrop.frag.qsb");
            if (!blurBgFsRes) {
                return core::Err(blurBgFsRes.error().code, blurBgFsRes.error().message);
            }
            auto chromaKeyFsRes = loadEmbeddedShader(":/cutpro/shaders/chroma_key.frag.qsb");
            if (!chromaKeyFsRes) {
                return core::Err(chromaKeyFsRes.error().code, chromaKeyFsRes.error().message);
            }
            auto motionBlurFsRes = loadEmbeddedShader(":/cutpro/shaders/motion_blur.frag.qsb");
            if (!motionBlurFsRes) {
                return core::Err(motionBlurFsRes.error().code, motionBlurFsRes.error().message);
            }
            auto optFlowFsRes = loadEmbeddedShader(":/cutpro/shaders/optical_flow_blend.frag.qsb");
            if (!optFlowFsRes) {
                return core::Err(optFlowFsRes.error().code, optFlowFsRes.error().message);
            }
            auto cleanupFsRes = loadEmbeddedShader(":/cutpro/shaders/video_cleanup.frag.qsb");
            if (!cleanupFsRes) {
                return core::Err(cleanupFsRes.error().code, cleanupFsRes.error().message);
            }
            auto beautyFsRes = loadEmbeddedShader(":/cutpro/shaders/beauty_retouch.frag.qsb");
            if (!beautyFsRes) {
                return core::Err(beautyFsRes.error().code, beautyFsRes.error().message);
            }
            auto vfxStylizeFsRes =
                loadEmbeddedShader(":/cutpro/shaders/video_fx_stylize.frag.qsb");
            if (!vfxStylizeFsRes) {
                return core::Err(vfxStylizeFsRes.error().code, vfxStylizeFsRes.error().message);
            }
            auto vfxOverlaysFsRes =
                loadEmbeddedShader(":/cutpro/shaders/video_fx_overlays.frag.qsb");
            if (!vfxOverlaysFsRes) {
                return core::Err(vfxOverlaysFsRes.error().code, vfxOverlaysFsRes.error().message);
            }

            vertShader = std::move(vsRes.value());
            yuvFragShader = std::move(yuvFsRes.value());
            rgbaFragShader = std::move(rgbaFsRes.value());
            filterFragShader = std::move(filterFsRes.value());
            transitionFragShader = std::move(transFsRes.value());
            transitionAdvancedFragShader = std::move(transAdvFsRes.value());
            colorGradeFragShader = std::move(gradeFsRes.value());
            blendFragShader = std::move(blendFsRes.value());
            blurBackdropFragShader = std::move(blurBgFsRes.value());
            chromaKeyFragShader = std::move(chromaKeyFsRes.value());
            motionBlurFragShader = std::move(motionBlurFsRes.value());
            opticalFlowBlendFragShader = std::move(optFlowFsRes.value());
            videoCleanupFragShader = std::move(cleanupFsRes.value());
            beautyFragShader = std::move(beautyFsRes.value());
            videoFxStylizeFragShader = std::move(vfxStylizeFsRes.value());
            videoFxOverlaysFragShader = std::move(vfxOverlaysFsRes.value());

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

            std::unique_ptr<QRhiBuffer> dummyBeautyUbo(rhi->newBuffer(
                QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(BeautyUniformBlock)));
            beautyLayoutTemplateSrb.reset(rhi->newShaderResourceBindings());
            beautyLayoutTemplateSrb->setBindings({
                QRhiShaderResourceBinding::uniformBuffer(
                    0,
                    QRhiShaderResourceBinding::VertexStage |
                        QRhiShaderResourceBinding::FragmentStage,
                    dummyBeautyUbo.get()),
                QRhiShaderResourceBinding::sampledTexture(
                    1,
                    QRhiShaderResourceBinding::FragmentStage,
                    dummyTexY.get(),
                    linearSampler.get()),
            });
            if (!dummyBeautyUbo->create() || !beautyLayoutTemplateSrb->create()) {
                return core::Err(core::ErrorCode::InvalidState, "Failed to create beauty template SRB");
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

            offscreenYuvPipeline =
                buildLayerPipeline(rhi, yuvFragShader, offscreenPassDesc.get(), true);
            offscreenRgbaPipeline =
                buildLayerPipeline(rhi, rgbaFragShader, offscreenPassDesc.get(), true);
            offscreenRgbaReplacePipeline =
                buildLayerPipeline(rhi, rgbaFragShader, offscreenPassDesc.get(), false);
            offscreenFilterPipeline =
                buildLayerPipeline(rhi, filterFragShader, offscreenPassDesc.get(), false);
            offscreenTransitionPipeline =
                buildLayerPipeline(rhi, transitionFragShader, offscreenPassDesc.get(), false);
            offscreenTransitionAdvancedPipeline = buildLayerPipeline(
                rhi, transitionAdvancedFragShader, offscreenPassDesc.get(), false);
            offscreenColorGradePipeline =
                buildLayerPipeline(rhi, colorGradeFragShader, offscreenPassDesc.get(), false);
            offscreenBlendPipeline =
                buildLayerPipeline(rhi, blendFragShader, offscreenPassDesc.get(), false);
            offscreenBlurBackdropPipeline =
                buildLayerPipeline(rhi, blurBackdropFragShader, offscreenPassDesc.get(), false);
            offscreenChromaKeyPipeline =
                buildLayerPipeline(rhi, chromaKeyFragShader, offscreenPassDesc.get(), false);
            offscreenMotionBlurPipeline =
                buildLayerPipeline(rhi, motionBlurFragShader, offscreenPassDesc.get(), false);
            offscreenOpticalFlowPipeline =
                buildLayerPipeline(rhi, opticalFlowBlendFragShader, offscreenPassDesc.get(), false);
            offscreenVideoCleanupPipeline =
                buildLayerPipeline(rhi, videoCleanupFragShader, offscreenPassDesc.get(), false);
            {
                auto pipe = std::unique_ptr<QRhiGraphicsPipeline>(rhi->newGraphicsPipeline());
                pipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
                pipe->setCullMode(QRhiGraphicsPipeline::None);
                pipe->setShaderStages({
                    QRhiShaderStage(QRhiShaderStage::Vertex, vertShader),
                    QRhiShaderStage(QRhiShaderStage::Fragment, beautyFragShader),
                });
                QRhiVertexInputLayout vLayout;
                vLayout.setBindings({QRhiVertexInputBinding(2 * sizeof(float))});
                vLayout.setAttributes(
                    {QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0)});
                pipe->setVertexInputLayout(vLayout);
                QRhiGraphicsPipeline::TargetBlend targetBlend;
                targetBlend.enable = false;
                pipe->setTargetBlends({targetBlend});
                pipe->setShaderResourceBindings(beautyLayoutTemplateSrb.get());
                pipe->setRenderPassDescriptor(offscreenPassDesc.get());
                if (pipe->create()) {
                    offscreenBeautyPipeline = std::move(pipe);
                }
            }
            offscreenVideoFxStylizePipeline =
                buildLayerPipeline(rhi, videoFxStylizeFragShader, offscreenPassDesc.get(), false);
            offscreenVideoFxOverlaysPipeline =
                buildLayerPipeline(rhi, videoFxOverlaysFragShader, offscreenPassDesc.get(), false);

            if (!offscreenYuvPipeline || !offscreenRgbaPipeline || !offscreenRgbaReplacePipeline ||
                !offscreenFilterPipeline || !offscreenTransitionPipeline ||
                !offscreenTransitionAdvancedPipeline ||
                !offscreenColorGradePipeline || !offscreenBlendPipeline ||
                !offscreenBlurBackdropPipeline || !offscreenChromaKeyPipeline ||
                !offscreenMotionBlurPipeline || !offscreenOpticalFlowPipeline ||
                !offscreenVideoCleanupPipeline || !offscreenBeautyPipeline ||
                !offscreenVideoFxStylizePipeline || !offscreenVideoFxOverlaysPipeline) {
                return core::Err(core::ErrorCode::InvalidState,
                                 "Failed to create offscreen compositor graphics pipelines");
            }

            useNativeP010 = rhiCtx.isP010TextureSupported();
            useFloat16Lut = rhi->isTextureFormatSupported(QRhiTexture::RGBA16F);
            initialized = true;
        }

        if (targetPassDesc != nullptr && !offscreenPassDesc->isCompatible(targetPassDesc)) {
            if (!externalYuvPipeline ||
                !externalYuvPipeline->renderPassDescriptor()->isCompatible(targetPassDesc)) {
                externalYuvPipeline = buildLayerPipeline(rhi, yuvFragShader, targetPassDesc, true);
                externalRgbaPipeline =
                    buildLayerPipeline(rhi, rgbaFragShader, targetPassDesc, true);
                externalRgbaReplacePipeline =
                    buildLayerPipeline(rhi, rgbaFragShader, targetPassDesc, false);
                if (!externalYuvPipeline || !externalRgbaPipeline ||
                    !externalRgbaReplacePipeline) {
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

    [[nodiscard]] core::Result<QRhiTextureRenderTarget*> createTransientSubRt(
        QRhiTexture* colorTex) {
        QRhi* rhi = rhiCtx.rhi();
        auto rt = std::unique_ptr<QRhiTextureRenderTarget>(rhi->newTextureRenderTarget(
            QRhiTextureRenderTargetDescription(QRhiColorAttachment(colorTex))));
        rt->setRenderPassDescriptor(offscreenPassDesc.get());
        if (!rt->create()) {
            return core::Err(core::ErrorCode::InvalidState,
                             "Failed to create transient offscreen QRhiTextureRenderTarget");
        }
        QRhiTextureRenderTarget* rawPtr = rt.get();
        frameTransientRts.push_back(std::move(rt));
        return rawPtr;
    }

    [[nodiscard]] core::Result<QRhiTexture*> uploadR8MaskPlane(
        const R8MattePlane& mp,
        QRhiResourceUpdateBatch* batch,
        std::vector<PooledTexture>& outTransientTextures) {
        auto maskTexRes = pool.acquire(mp.width, mp.height, QRhiTexture::R8);
        if (!maskTexRes) {
            return core::Err(maskTexRes.error().code, maskTexRes.error().message);
        }
        const std::uint32_t srcStride =
            (mp.strideBytes >= mp.width) ? mp.strideBytes : mp.width;
        const QByteArray packed =
            packTightPlaneRows(mp.data(), srcStride, mp.width, mp.height);
        batch->uploadTexture(
            maskTexRes->get(),
            QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                0, 0, QRhiTextureSubresourceUploadDescription(packed))));
        QRhiTexture* rawPtr = maskTexRes->get();
        outTransientTextures.push_back(std::move(maskTexRes.value()));
        return rawPtr;
    }

    [[nodiscard]] core::Result<QRhiTexture*> acquireLumaMatteTexture(
        const std::shared_ptr<const R8MattePlane>& matte,
        QRhiResourceUpdateBatch* batch,
        std::vector<PooledTexture>& outTransientTextures) {
        for (CachedDeviceMatte& slot : cachedLumaMattes) {
            if (slot.source == matte) {
                slot.lastUsedTick = ++lumaMatteTick;
                return slot.texture.get();
            }
        }
        std::vector<PooledTexture> uploaded;
        auto texRes = uploadR8MaskPlane(*matte, batch, uploaded);
        if (!texRes) {
            return core::Err(texRes.error().code, texRes.error().message);
        }
        constexpr std::size_t kMaxDeviceMattes = 4;
        if (cachedLumaMattes.size() >= kMaxDeviceMattes) {
            const auto victim = std::min_element(
                cachedLumaMattes.begin(), cachedLumaMattes.end(), [](const auto& a, const auto& b) {
                    return a.lastUsedTick < b.lastUsedTick;
                });
            // An earlier draw of this same frame may still sample it
            outTransientTextures.push_back(std::move(victim->texture));
            cachedLumaMattes.erase(victim);
        }
        cachedLumaMattes.push_back(
            CachedDeviceMatte{matte, std::move(uploaded.front()), ++lumaMatteTick});
        return texRes.value();
    }

    // Prepares a transformed & cropped `RGBA8` GPU texture draw (used for offscreen Nested
    // Sequences, combined AI-matte + User-mask video layers, and Adjustment Layer backdrop quads).
    [[nodiscard]] core::Result<PreparedDraw> prepareTransformedGpuRgbaDraw(
        QRhiTexture* srcTex,
        std::uint32_t srcW,
        std::uint32_t srcH,
        const LayerRenderItem& layer,
        std::uint32_t targetW,
        std::uint32_t targetH,
        float opacity,
        bool flipSampleY,
        QRhiGraphicsPipeline* targetRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<PooledTexture>& outTransientTextures) {
        QRhi* rhi = rhiCtx.rhi();
        const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
        const auto targetWf = static_cast<float>(targetW);
        const auto targetHf = static_cast<float>(targetH);

        const int rotQuad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
        const float orientedSrcW =
            (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(srcH) : static_cast<float>(srcW);
        const float orientedSrcH =
            (rotQuad == 1 || rotQuad == 3) ? static_cast<float>(srcW) : static_cast<float>(srcH);

        const auto [baseW, baseH] = computeBaseQuadSize(
            layer.fitMode, orientedSrcW, orientedSrcH, targetWf, targetHf, targetWf, targetHf);

        QRhiTexture* maskTex = dummyTexMatte.get();
        bool hasUserMask = false;
        if (layer.userMask != nullptr && layer.userMask->byteSize() > 0 &&
            layer.userMask->width > 0 && layer.userMask->height > 0) {
            auto mRes = uploadR8MaskPlane(*layer.userMask, batch, outTransientTextures);
            if (!mRes) {
                return core::Err(mRes.error().code, mRes.error().message);
            }
            maskTex = mRes.value();
            hasUserMask = true;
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
        constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
        uboData.anchorAndRot[0] = layer.transform.anchor.x;
        uboData.anchorAndRot[1] = layer.transform.anchor.y;
        uboData.anchorAndRot[2] = std::cos(rad);
        uboData.anchorAndRot[3] = std::sin(rad);
        uboData.perspective3D[0] = layer.transform.rotateXDegrees * kDegToRad;
        uboData.perspective3D[1] = layer.transform.rotateYDegrees * kDegToRad;
        uboData.perspective3D[2] = std::clamp(layer.transform.perspectiveStrength, 0.15f, 2.5f);
        uboData.perspective3D[3] = std::clamp(layer.transform.zDepthOffset, -1.5f, 1.5f);

        uboData.cropRect[0] = layer.transform.cropLeft;
        uboData.cropRect[1] = layer.transform.cropTop;
        uboData.cropRect[2] = layer.transform.cropRight;
        uboData.cropRect[3] = layer.transform.cropBottom;
        uboData.colorParams[0] = 2.0f;
        uboData.opacityAndOrient[0] = std::clamp(opacity, 0.0f, 1.0f);
        uboData.opacityAndOrient[1] = static_cast<float>(rotQuad);
        uboData.opacityAndOrient[2] = flipSampleY ? 1.0f : 0.0f;
        uboData.opacityAndOrient[3] = hasUserMask ? 1.0f : 0.0f;
        if (layer.edgeMirrorPadding && layer.mirrorZoomRatio > 1.0005f) {
            uboData.extraParams1[2] = layer.mirrorZoomRatio;
        }

        auto slotRes = acquireLayerSlot(ioSlotIdx++, srcTex, dummyTexUV.get(), maskTex);
        if (!slotRes) {
            return core::Err(slotRes.error().code, slotRes.error().message);
        }
        batch->updateDynamicBuffer(
            slotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &uboData);
        return PreparedDraw{targetRgbaPipe, slotRes.value()->srb.get()};
    }

    // A pass that fills a new `width` x `height` texture with what `draw` prepares.
    template <typename Prepare>
    [[nodiscard]] core::Result<QRhiTexture*> recordTexturePass(std::uint32_t width,
                                                               std::uint32_t height,
                                                               std::vector<RecordedSubPass>& outSubPasses,
                                                               std::vector<PooledTexture>& outTransientTextures,
                                                               Prepare prepare) {
        core::Result<std::optional<PreparedDraw>> draw = prepare();
        if (!draw) return core::Err(draw.error().code, draw.error().message);
        if (!draw->has_value()) {
            return core::Err(core::ErrorCode::InvalidState, "Nothing to draw for a source frame");
        }
        auto tex = pool.acquire(width, height, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
        if (!tex) return core::Err(tex.error().code, tex.error().message);
        auto rt = createTransientSubRt(tex->get());
        if (!rt) return core::Err(rt.error().code, rt.error().message);
        RecordedSubPass pass;
        pass.rt = rt.value();
        pass.clearColor = QColor(0, 0, 0, 0);
        pass.viewW = static_cast<float>(width);
        pass.viewH = static_cast<float>(height);
        pass.draws.push_back(**draw);
        outSubPasses.push_back(std::move(pass));
        QRhiTexture* out = tex->get();
        outTransientTextures.push_back(std::move(tex.value()));
        return out;
    }

    // Lazily loads `relight.frag.qsb`, template SRB, and graphics pipeline on first active use
    // so projects without Relight pay zero startup, shader, UBO, or GPU memory overhead.
    [[nodiscard]] core::Result<void> ensureRelightPipeline(QRhi* rhi) {
        if (offscreenRelightPipeline) {
            return core::Result<void>::ok();
        }
        auto relightFsRes = loadEmbeddedShader(":/cutpro/shaders/relight.frag.qsb");
        if (!relightFsRes) {
            return core::Err(relightFsRes.error().code, relightFsRes.error().message);
        }
        relightFragShader = std::move(relightFsRes.value());

        std::unique_ptr<QRhiBuffer> dummyRelightUbo(rhi->newBuffer(
            QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(RelightUniformBlock)));
        relightLayoutTemplateSrb.reset(rhi->newShaderResourceBindings());
        relightLayoutTemplateSrb->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(
                0,
                QRhiShaderResourceBinding::VertexStage |
                    QRhiShaderResourceBinding::FragmentStage,
                dummyRelightUbo.get()),
            QRhiShaderResourceBinding::sampledTexture(
                1,
                QRhiShaderResourceBinding::FragmentStage,
                dummyTexY.get(),
                linearSampler.get()),
            QRhiShaderResourceBinding::sampledTexture(
                2,
                QRhiShaderResourceBinding::FragmentStage,
                dummyTexMatte.get(),
                linearSampler.get()),
        });
        if (!dummyRelightUbo || !dummyRelightUbo->create() || !relightLayoutTemplateSrb->create()) {
            relightLayoutTemplateSrb.reset();
            relightFragShader = QShader{};
            return core::Err(core::ErrorCode::InvalidState, "Failed to create relight template SRB");
        }

        auto pipe = std::unique_ptr<QRhiGraphicsPipeline>(rhi->newGraphicsPipeline());
        pipe->setTopology(QRhiGraphicsPipeline::TriangleStrip);
        pipe->setCullMode(QRhiGraphicsPipeline::None);
        pipe->setShaderStages({
            QRhiShaderStage(QRhiShaderStage::Vertex, vertShader),
            QRhiShaderStage(QRhiShaderStage::Fragment, relightFragShader),
        });
        QRhiVertexInputLayout vLayout;
        vLayout.setBindings({QRhiVertexInputBinding(2 * sizeof(float))});
        vLayout.setAttributes(
            {QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0)});
        pipe->setVertexInputLayout(vLayout);
        QRhiGraphicsPipeline::TargetBlend targetBlend;
        targetBlend.enable = false;
        pipe->setTargetBlends({targetBlend});
        pipe->setShaderResourceBindings(relightLayoutTemplateSrb.get());
        pipe->setRenderPassDescriptor(offscreenPassDesc.get());
        if (!pipe->create()) {
            relightLayoutTemplateSrb.reset();
            relightFragShader = QShader{};
            return core::Err(core::ErrorCode::InvalidState, "Failed to create relight graphics pipeline");
        }
        offscreenRelightPipeline = std::move(pipe);
        return core::Result<void>::ok();
    }

    // Cleans up a video frame (`video_cleanup.frag`) and/or blends it with the next one
    // (`optical_flow_blend.frag`) before it is placed on the canvas.
    [[nodiscard]] core::Result<std::optional<PreparedDraw>> prepareSourceSpaceDraw(
        const LayerRenderItem& layer,
        bool blendsFrames,
        std::uint32_t targetW,
        std::uint32_t targetH,
        float opacity,
        QRhiGraphicsPipeline* targetRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<RecordedSubPass>& outSubPasses,
        std::vector<PooledTexture>& outTransientTextures,
        int nestingDepth) {
        QRhi* rhi = rhiCtx.rhi();
        const media::VideoFrame& vf = *layer.videoFrame;
        std::uint32_t srcW = vf.width;
        std::uint32_t srcH = vf.height;
        if (layer.cleanup.has_value()) {
            // No finer than it will be seen. In steps, so a slow zoom does not need new textures.
            const int quad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
            const auto w = static_cast<float>(quad % 2 == 1 ? srcH : srcW);
            const auto h = static_cast<float>(quad % 2 == 1 ? srcW : srcH);
            const auto tw = static_cast<float>(targetW);
            const auto th = static_cast<float>(targetH);
            const auto [baseW, baseH] = computeBaseQuadSize(layer.fitMode, w, h, tw, th, tw, th);
            const float shown = std::max(baseW * std::abs(layer.transform.scale.x) / w,
                                         baseH * std::abs(layer.transform.scale.y) / h);
            for (const float step : {0.25f, 0.375f, 0.5f, 0.75f}) {
                if (shown <= step * 1.02f) {
                    srcW = std::max<std::uint32_t>(2U, static_cast<std::uint32_t>(static_cast<float>(srcW) * step) & ~1U);
                    srcH = std::max<std::uint32_t>(2U, static_cast<std::uint32_t>(static_cast<float>(srcH) * step) & ~1U);
                    break;
                }
            }
        }

        const auto sourceFrame = [&](const std::shared_ptr<const media::VideoFrame>& frame,
                                     bool withMatte) -> core::Result<QRhiTexture*> {
            LayerRenderItem plain;
            plain.videoFrame = frame;
            plain.inputColor = layer.inputColor;
            plain.fitMode = SpatialFitMode::Stretch;
            if (withMatte) {
                plain.alphaMatte = layer.alphaMatte;
                plain.matteParams = layer.matteParams;
            }
            return recordTexturePass(srcW, srcH, outSubPasses, outTransientTextures, [&] {
                return prepareLeafLayerDraw(plain, srcW, srcH, offscreenYuvPipeline.get(), offscreenRgbaPipeline.get(),
                                            batch, ioSlotIdx, outSubPasses, outTransientTextures, nestingDepth);
            });
        };
        const auto fullPass = [&](QRhiGraphicsPipeline* pipeline, QRhiTexture* a, QRhiTexture* b, QRhiTexture* c,
                                  const auto& fill) -> core::Result<QRhiTexture*> {
            return recordTexturePass(srcW, srcH, outSubPasses, outTransientTextures,
                                     [&]() -> core::Result<std::optional<PreparedDraw>> {
                LayerUniformBlock ubo{};
                initIdentityFullScreenUbo(ubo, rhi->clipSpaceCorrMatrix(), static_cast<float>(srcW),
                                          static_cast<float>(srcH), 1.0f, rhi->isYUpInFramebuffer());
                ubo.colorParams[2] = 1.0f / static_cast<float>(srcW);
                ubo.colorParams[3] = 1.0f / static_cast<float>(srcH);
                fill(ubo);
                auto slot = acquireLayerSlot(ioSlotIdx++, a, b, c);
                if (!slot) return core::Err(slot.error().code, slot.error().message);
                batch->updateDynamicBuffer(slot.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &ubo);
                return std::optional<PreparedDraw>{PreparedDraw{pipeline, slot.value()->srb.get()}};
            });
        };
        const auto cleaned = [&](QRhiTexture* frame, const core::FlickerGains& gains,
                                 QRhiTexture* before, const core::FlickerGains& beforeGains,
                                 QRhiTexture* after, const core::FlickerGains& afterGains) {
            return fullPass(offscreenVideoCleanupPipeline.get(), frame,
                            before != nullptr ? before : dummyTexUV.get(), after != nullptr ? after : dummyTexMatte.get(),
                            [&](LayerUniformBlock& ubo) {
                ubo.colorParams[0] = std::clamp(layer.cleanup->noiseReduction, 0.0f, 1.0f);
                ubo.solidColor[0] = before != nullptr ? 1.0f : 0.0f;
                ubo.solidColor[1] = after != nullptr ? 1.0f : 0.0f;
                for (std::size_t i = 0; i < gains.size(); ++i) {
                    ubo.gradeHsl[i / 4][i % 4] = gains[i];
                    ubo.gradeHsl[2 + i / 4][i % 4] = beforeGains[i];
                    ubo.gradeHsl[4 + i / 4][i % 4] = afterGains[i];
                }
            });
        };

        auto current = sourceFrame(layer.videoFrame, false);
        if (!current) return core::Err(current.error().code, current.error().message);
        QRhiTexture* picture = current.value();
        QRhiTexture* next = nullptr;
        if (blendsFrames) {
            auto tex = sourceFrame(layer.subframeBlend->nextVideoFrame, false);
            if (!tex) return core::Err(tex.error().code, tex.error().message);
            next = tex.value();
        }
        if (layer.cleanup.has_value()) {
            const VideoCleanupRenderParams& c = *layer.cleanup;
            const auto usable = [&](const std::shared_ptr<const media::VideoFrame>& f) {
                return c.noiseReduction > 0.001f && f != nullptr && f->width == vf.width && f->height == vf.height;
            };
            QRhiTexture* before = nullptr;
            QRhiTexture* after = next;
            if (usable(c.previousFrame)) {
                auto tex = sourceFrame(c.previousFrame, false);
                if (!tex) return core::Err(tex.error().code, tex.error().message);
                before = tex.value();
            }
            if (after == nullptr && usable(c.nextFrame)) {
                auto tex = sourceFrame(c.nextFrame, false);
                if (!tex) return core::Err(tex.error().code, tex.error().message);
                after = tex.value();
            }
            auto tex = cleaned(picture, c.gains, before, c.previousGains, after, c.nextGains);
            if (!tex) return core::Err(tex.error().code, tex.error().message);
            if (blendsFrames) {
                auto cleanNext = cleaned(next, c.nextGains, picture, c.gains, nullptr, c.gains);
                if (!cleanNext) return core::Err(cleanNext.error().code, cleanNext.error().message);
                next = cleanNext.value();
            }
            picture = tex.value();
        }
        if (blendsFrames) {
            auto tex = fullPass(offscreenOpticalFlowPipeline.get(), picture, next, nullptr, [&](LayerUniformBlock& ubo) {
                ubo.colorParams[0] = std::clamp(layer.subframeBlend->alpha01, 0.0f, 1.0f);
                ubo.colorParams[1] = layer.subframeBlend->mode == core::FrameBlendMode::OpticalFlow ? 1.0f : 0.0f;
            });
            if (!tex) return core::Err(tex.error().code, tex.error().message);
            picture = tex.value();
        }
        if (layer.beauty.has_value() && !layer.beauty->faces.empty()) {
            const BeautyRenderParams& bp = *layer.beauty;
            auto bTex = recordTexturePass(
                srcW, srcH, outSubPasses, outTransientTextures,
                [&]() -> core::Result<std::optional<PreparedDraw>> {
                    BeautyUniformBlock ubo{};
                    const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
                    std::memcpy(ubo.clipSpaceCorr, clipCorr.constData(), sizeof(ubo.clipSpaceCorr));
                    ubo.canvasAndBase[0] = static_cast<float>(srcW);
                    ubo.canvasAndBase[1] = static_cast<float>(srcH);
                    ubo.canvasAndBase[2] = static_cast<float>(srcW);
                    ubo.canvasAndBase[3] = static_cast<float>(srcH);
                    ubo.posAndScale[2] = 1.0f;
                    ubo.posAndScale[3] = 1.0f;
                    ubo.anchorAndRot[0] = 0.5f;
                    ubo.anchorAndRot[1] = 0.5f;
                    ubo.anchorAndRot[2] = 1.0f;
                    ubo.opacityAndOrient[0] = 1.0f;
                    ubo.opacityAndOrient[2] = rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;

                    const int rotQuad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
                    const bool sideways = (rotQuad == 1 || rotQuad == 3);
                    const float upW = static_cast<float>(sideways ? srcH : srcW);
                    const float upH = static_cast<float>(sideways ? srcW : srcH);
                    const std::size_t faceCount =
                        std::min<std::size_t>(bp.faces.size(), core::VideoBeautySettings::kMaxGpuFaces);

                    ubo.frameInfo[0] = 1.0f / static_cast<float>(srcW);
                    ubo.frameInfo[1] = 1.0f / static_cast<float>(srcH);
                    ubo.frameInfo[2] = static_cast<float>(faceCount);
                    ubo.frameInfo[3] = static_cast<float>(rotQuad);

                    ubo.faceParams0[0] = std::clamp(bp.face.smooth, 0.0f, 1.0f);
                    ubo.faceParams0[1] = std::clamp(bp.face.evenTone, 0.0f, 1.0f);
                    ubo.faceParams0[2] = std::clamp(bp.face.brighten, 0.0f, 1.0f);
                    ubo.faceParams0[3] = std::clamp(bp.darkCircles, 0.0f, 1.0f);

                    ubo.faceParams1[0] = std::clamp(bp.face.brightenEyes, 0.0f, 1.0f);
                    ubo.faceParams1[1] = std::clamp(bp.face.whitenTeeth, 0.0f, 1.0f);
                    ubo.faceParams1[2] = std::clamp(bp.face.slimFace, 0.0f, 1.0f);
                    ubo.faceParams1[3] = std::clamp(bp.face.enlargeEyes, 0.0f, 1.0f);

                    ubo.faceParams2[0] = std::clamp(bp.noseSize, -1.0f, 1.0f);
                    ubo.faceParams2[1] = std::clamp(bp.body.slim, -1.0f, 1.0f);
                    ubo.faceParams2[2] = std::clamp(bp.body.waist, -1.0f, 1.0f);
                    ubo.faceParams2[3] = std::clamp(bp.body.legs, -1.0f, 1.0f);

                    ubo.bodyParams[0] = std::clamp(bp.body.shoulders, -1.0f, 1.0f);
                    ubo.bodyParams[1] = bp.bodyEnabled ? 1.0f : 0.0f;
                    ubo.bodyParams[2] = upW / std::max(1.0f, upH);

                    ubo.lipColor[0] = bp.makeup.lipstickColor.r;
                    ubo.lipColor[1] = bp.makeup.lipstickColor.g;
                    ubo.lipColor[2] = bp.makeup.lipstickColor.b;
                    ubo.lipColor[3] = std::clamp(bp.makeup.lipstickStrength, 0.0f, 1.0f);

                    ubo.blushColor[0] = bp.makeup.blushColor.r;
                    ubo.blushColor[1] = bp.makeup.blushColor.g;
                    ubo.blushColor[2] = bp.makeup.blushColor.b;
                    ubo.blushColor[3] = std::clamp(bp.makeup.blushStrength, 0.0f, 1.0f);

                    ubo.shadowColor[0] = bp.makeup.eyeShadowColor.r;
                    ubo.shadowColor[1] = bp.makeup.eyeShadowColor.g;
                    ubo.shadowColor[2] = bp.makeup.eyeShadowColor.b;
                    ubo.shadowColor[3] = std::clamp(bp.makeup.eyeShadowStrength, 0.0f, 1.0f);

                    ubo.browColor[0] = bp.makeup.eyebrowColor.r;
                    ubo.browColor[1] = bp.makeup.eyebrowColor.g;
                    ubo.browColor[2] = bp.makeup.eyebrowColor.b;
                    ubo.browColor[3] = std::clamp(bp.makeup.eyebrowStrength, 0.0f, 1.0f);

                    for (std::size_t fi = 0; fi < faceCount; ++fi) {
                        const core::EvaluatedVideoFace& ev = bp.faces[fi];
                        ubo.faces[fi].box[0] = ev.box.x;
                        ubo.faces[fi].box[1] = ev.box.y;
                        ubo.faces[fi].box[2] = ev.box.width;
                        ubo.faces[fi].box[3] = ev.box.height;
                        ubo.faces[fi].eyes[0] = ev.leftEye.x;
                        ubo.faces[fi].eyes[1] = ev.leftEye.y;
                        ubo.faces[fi].eyes[2] = ev.rightEye.x;
                        ubo.faces[fi].eyes[3] = ev.rightEye.y;
                        ubo.faces[fi].mouth[0] = ev.mouth.x;
                        ubo.faces[fi].mouth[1] = ev.mouth.y;
                        ubo.faces[fi].mouth[2] = ev.confidence;
                        ubo.faces[fi].mouth[3] = ev.headTiltRad;
                    }

                    const std::size_t bSlotIdx = beautySlotCursor++;
                    while (beautySlots.size() <= bSlotIdx) {
                        BeautySlot bs;
                        bs.ubo.reset(rhi->newBuffer(
                            QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(BeautyUniformBlock)));
                        if (!bs.ubo || !bs.ubo->create()) {
                            return core::Err(core::ErrorCode::InvalidState,
                                             "Failed to allocate beauty uniform buffer");
                        }
                        bs.srb.reset(rhi->newShaderResourceBindings());
                        beautySlots.push_back(std::move(bs));
                    }
                    BeautySlot& slot = beautySlots[bSlotIdx];
                    if (slot.boundTex != picture) {
                        slot.srb->setBindings({
                            QRhiShaderResourceBinding::uniformBuffer(
                                0,
                                QRhiShaderResourceBinding::VertexStage |
                                    QRhiShaderResourceBinding::FragmentStage,
                                slot.ubo.get()),
                            QRhiShaderResourceBinding::sampledTexture(
                                1,
                                QRhiShaderResourceBinding::FragmentStage,
                                picture,
                                linearSampler.get()),
                        });
                        if (!slot.srb->create()) {
                            return core::Err(core::ErrorCode::InvalidState,
                                             "Failed to create beauty SRB");
                        }
                        slot.boundTex = picture;
                    }
                    batch->updateDynamicBuffer(slot.ubo.get(), 0, sizeof(BeautyUniformBlock), &ubo);
                    return std::optional<PreparedDraw>{
                        PreparedDraw{offscreenBeautyPipeline.get(), slot.srb.get()}};
                });
            if (!bTex) return core::Err(bTex.error().code, bTex.error().message);
            picture = bTex.value();
        }
        QRhiTexture* cachedMatteCut = nullptr;
        const bool hasAiMattePlane =
            (layer.alphaMatte != nullptr && layer.alphaMatte->byteSize() > 0 && layer.matteParams.has_value());
        if (layer.relight.has_value() && layer.relight->strength > 1e-4f) {
            if (const auto ok = ensureRelightPipeline(rhi); !ok) {
                return core::Err(ok.error().code, ok.error().message);
            }
            if (hasAiMattePlane) {
                auto cut = sourceFrame(layer.videoFrame, true);
                if (!cut) return core::Err(cut.error().code, cut.error().message);
                cachedMatteCut = cut.value();
            }
            const RelightRenderParams& rp = *layer.relight;
            QRhiTexture* matteTex = cachedMatteCut != nullptr ? cachedMatteCut : dummyTexMatte.get();
            auto rTex = recordTexturePass(
                srcW, srcH, outSubPasses, outTransientTextures,
                [&]() -> core::Result<std::optional<PreparedDraw>> {
                    RelightUniformBlock ubo{};
                    const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
                    std::memcpy(ubo.clipSpaceCorr, clipCorr.constData(), sizeof(ubo.clipSpaceCorr));
                    ubo.canvasAndBase[0] = static_cast<float>(srcW);
                    ubo.canvasAndBase[1] = static_cast<float>(srcH);
                    ubo.canvasAndBase[2] = static_cast<float>(srcW);
                    ubo.canvasAndBase[3] = static_cast<float>(srcH);
                    ubo.posAndScale[2] = 1.0f;
                    ubo.posAndScale[3] = 1.0f;
                    ubo.anchorAndRot[0] = 0.5f;
                    ubo.anchorAndRot[1] = 0.5f;
                    ubo.anchorAndRot[2] = 1.0f;
                    ubo.opacityAndOrient[0] = 1.0f;
                    ubo.opacityAndOrient[2] = rhi->isYUpInFramebuffer() ? 1.0f : 0.0f;

                    const int rotQuad = normalizeRotationQuadrant(layer.sourceRotationDegrees);
                    const bool sideways = (rotQuad == 1 || rotQuad == 3);
                    const float upW = static_cast<float>(sideways ? srcH : srcW);
                    const float upH = static_cast<float>(sideways ? srcW : srcH);
                    const std::size_t faceCount =
                        std::min<std::size_t>(rp.faces.size(), core::VideoBeautySettings::kMaxGpuFaces);

                    ubo.frameInfo[0] = 1.0f / static_cast<float>(srcW);
                    ubo.frameInfo[1] = 1.0f / static_cast<float>(srcH);
                    ubo.frameInfo[2] = static_cast<float>(faceCount);
                    ubo.frameInfo[3] = static_cast<float>(rotQuad);

                    ubo.lightPosAndSize[0] = rp.position.x;
                    ubo.lightPosAndSize[1] = rp.position.y;
                    ubo.lightPosAndSize[2] = std::clamp(rp.size, 0.05f, 2.0f);
                    ubo.lightPosAndSize[3] = std::clamp(rp.softness, 0.0f, 1.0f);

                    ubo.lightColorStr[0] = std::clamp(rp.color.r, 0.0f, 1.0f);
                    ubo.lightColorStr[1] = std::clamp(rp.color.g, 0.0f, 1.0f);
                    ubo.lightColorStr[2] = std::clamp(rp.color.b, 0.0f, 1.0f);
                    ubo.lightColorStr[3] = std::clamp(rp.strength, 0.0f, 1.0f);

                    ubo.lightOptions[0] = std::clamp(rp.ambient, 0.0f, 1.5f);
                    ubo.lightOptions[1] = std::clamp(rp.subjectBoost, 0.0f, 1.0f);
                    ubo.lightOptions[2] = hasAiMattePlane ? 1.0f : 0.0f;
                    ubo.lightOptions[3] = upW / std::max(1.0f, upH);

                    for (std::size_t fi = 0; fi < faceCount; ++fi) {
                        const core::EvaluatedVideoFace& ev = rp.faces[fi];
                        ubo.faces[fi].box[0] = ev.box.x;
                        ubo.faces[fi].box[1] = ev.box.y;
                        ubo.faces[fi].box[2] = ev.box.width;
                        ubo.faces[fi].box[3] = ev.box.height;
                        ubo.faces[fi].eyes[0] = ev.leftEye.x;
                        ubo.faces[fi].eyes[1] = ev.leftEye.y;
                        ubo.faces[fi].eyes[2] = ev.rightEye.x;
                        ubo.faces[fi].eyes[3] = ev.rightEye.y;
                        ubo.faces[fi].mouth[0] = ev.mouth.x;
                        ubo.faces[fi].mouth[1] = ev.mouth.y;
                        ubo.faces[fi].mouth[2] = ev.confidence;
                        ubo.faces[fi].mouth[3] = ev.headTiltRad;
                    }

                    const std::size_t rSlotIdx = relightSlotCursor++;
                    while (relightSlots.size() <= rSlotIdx) {
                        RelightSlot rs;
                        rs.ubo.reset(rhi->newBuffer(
                            QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(RelightUniformBlock)));
                        if (!rs.ubo || !rs.ubo->create()) {
                            return core::Err(core::ErrorCode::InvalidState,
                                             "Failed to allocate relight uniform buffer");
                        }
                        rs.srb.reset(rhi->newShaderResourceBindings());
                        relightSlots.push_back(std::move(rs));
                    }
                    RelightSlot& slot = relightSlots[rSlotIdx];
                    if (slot.boundTexFrame != picture || slot.boundTexMatte != matteTex) {
                        slot.srb->setBindings({
                            QRhiShaderResourceBinding::uniformBuffer(
                                0,
                                QRhiShaderResourceBinding::VertexStage |
                                    QRhiShaderResourceBinding::FragmentStage,
                                slot.ubo.get()),
                            QRhiShaderResourceBinding::sampledTexture(
                                1,
                                QRhiShaderResourceBinding::FragmentStage,
                                picture,
                                linearSampler.get()),
                            QRhiShaderResourceBinding::sampledTexture(
                                2,
                                QRhiShaderResourceBinding::FragmentStage,
                                matteTex,
                                linearSampler.get()),
                        });
                        if (!slot.srb->create()) {
                            return core::Err(core::ErrorCode::InvalidState,
                                             "Failed to create relight SRB");
                        }
                        slot.boundTexFrame = picture;
                        slot.boundTexMatte = matteTex;
                    }
                    batch->updateDynamicBuffer(slot.ubo.get(), 0, sizeof(RelightUniformBlock), &ubo);
                    return std::optional<PreparedDraw>{
                        PreparedDraw{offscreenRelightPipeline.get(), slot.srb.get()}};
                });
            if (!rTex) return core::Err(rTex.error().code, rTex.error().message);
            picture = rTex.value();
        }
        if (hasAiMattePlane) {
            QRhiTexture* cutTex = cachedMatteCut;
            if (cutTex == nullptr) {
                auto cut = sourceFrame(layer.videoFrame, true);
                if (!cut) return core::Err(cut.error().code, cut.error().message);
                cutTex = cut.value();
            }
            auto tex = fullPass(offscreenVideoCleanupPipeline.get(), picture, cutTex, nullptr,
                                [](LayerUniformBlock& ubo) { ubo.colorParams[1] = 1.0f; });
            if (!tex) return core::Err(tex.error().code, tex.error().message);
            picture = tex.value();
        }

        auto draw = prepareTransformedGpuRgbaDraw(picture, vf.width, vf.height, layer, targetW, targetH, opacity,
                                                  rhi->isYUpInFramebuffer(), targetRgbaPipe, batch, ioSlotIdx,
                                                  outTransientTextures);
        if (!draw) return core::Err(draw.error().code, draw.error().message);
        return std::optional<PreparedDraw>{draw.value()};
    }

    // Prepares an atomic leaf layer draw (uploading NV12/P010/RGBA8 planes or evaluating a
    // recursive `nestedSequencePass` into `batch`).
    [[nodiscard]] core::Result<std::optional<PreparedDraw>> prepareLeafLayerDraw(
        const LayerRenderItem& layer,
        std::uint32_t targetW,
        std::uint32_t targetH,
        QRhiGraphicsPipeline* targetYuvPipe,
        QRhiGraphicsPipeline* targetRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<RecordedSubPass>& outSubPasses,
        std::vector<PooledTexture>& outTransientTextures,
        int nestingDepth) {
        const float clampedOpacity = std::clamp(layer.opacity, 0.0f, 1.0f);
        if (clampedOpacity <= 0.0f) {
            return std::optional<PreparedDraw>{std::nullopt};
        }

        QRhi* rhi = rhiCtx.rhi();

        // Recursive Nested Sequence offscreen sub-pass (`RGBA8`, transparent clear)
        if (layer.nestedSequencePass != nullptr) {
            if (nestingDepth >= kMaxRenderNestingDepth) {
                return std::optional<PreparedDraw>{std::nullopt};
            }
            const RenderFrameDescriptor& nestedDesc = *layer.nestedSequencePass;
            if (nestedDesc.layers.empty() || nestedDesc.targetWidth == 0 ||
                nestedDesc.targetHeight == 0) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            auto nestedTexRes = recordLayersToOffscreenTexture(nestedDesc.layers,
                                                               nestedDesc.targetWidth,
                                                               nestedDesc.targetHeight,
                                                               nestedDesc.clearColor,
                                                               batch,
                                                               ioSlotIdx,
                                                               outSubPasses,
                                                               outTransientTextures,
                                                               nestingDepth + 1);
            if (!nestedTexRes) {
                return core::Err(nestedTexRes.error().code, nestedTexRes.error().message);
            }

            auto drawRes = prepareTransformedGpuRgbaDraw(nestedTexRes.value(),
                                                         nestedDesc.targetWidth,
                                                         nestedDesc.targetHeight,
                                                         layer,
                                                         targetW,
                                                         targetH,
                                                         clampedOpacity,
                                                         rhi->isYUpInFramebuffer(),
                                                         targetRgbaPipe,
                                                         batch,
                                                         ioSlotIdx,
                                                         outTransientTextures);
            if (!drawRes) {
                return core::Err(drawRes.error().code, drawRes.error().message);
            }
            return std::optional<PreparedDraw>{drawRes.value()};
        }

        const bool hasVideo = (layer.videoFrame != nullptr && layer.videoFrame->byteSize() > 0);

        // Frames that are cleaned up or blended with the next one are prepared in the layout of the
        // file first, and drawn onto the canvas from there
        const bool blendsFrames = hasVideo && layer.subframeBlend.has_value() &&
                                  layer.subframeBlend->nextVideoFrame != nullptr &&
                                  layer.subframeBlend->nextVideoFrame->byteSize() > 0;
        if (hasVideo && (blendsFrames || layer.cleanup.has_value() || layer.beauty.has_value() ||
                         layer.relight.has_value()) &&
            layer.videoFrame->width >= 2U && layer.videoFrame->height >= 2U) {
            return prepareSourceSpaceDraw(layer, blendsFrames, targetW, targetH, clampedOpacity, targetRgbaPipe,
                                          batch, ioSlotIdx, outSubPasses, outTransientTextures, nestingDepth);
        }

        const bool hasAiMatte =
            hasVideo && layer.alphaMatte != nullptr && layer.alphaMatte->byteSize() > 0 &&
            layer.alphaMatte->width > 0 && layer.alphaMatte->height > 0 &&
            layer.matteParams.has_value();
        const bool hasUserMask =
            layer.userMask != nullptr && layer.userMask->byteSize() > 0 &&
            layer.userMask->width > 0 && layer.userMask->height > 0;

        // Combined AI Background-Removal `R8` Matte × User `R8` Mask:
        // Evaluate `NV12 + alphaMatte` into an un-transformed offscreen `RGBA8` texture, then
        // draw that texture via `prepareTransformedGpuRgbaDraw` multiplying `userMask`!
        if (hasAiMatte && hasUserMask) {
            const media::VideoFrame& vf = *layer.videoFrame;
            if (vf.width < 2 || vf.height < 2) {
                return std::optional<PreparedDraw>{std::nullopt};
            }
            LayerRenderItem aiOnlyItem;
            aiOnlyItem.videoFrame = layer.videoFrame;
            aiOnlyItem.inputColor = layer.inputColor;
            aiOnlyItem.alphaMatte = layer.alphaMatte;
            aiOnlyItem.matteParams = layer.matteParams;
            aiOnlyItem.fitMode = SpatialFitMode::Stretch;
            aiOnlyItem.opacity = 1.0f;

            auto aiDrawRes = prepareLeafLayerDraw(aiOnlyItem,
                                                  vf.width,
                                                  vf.height,
                                                  offscreenYuvPipeline.get(),
                                                  offscreenRgbaPipeline.get(),
                                                  batch,
                                                  ioSlotIdx,
                                                  outSubPasses,
                                                  outTransientTextures,
                                                  nestingDepth);
            if (!aiDrawRes) return aiDrawRes;
            if (!aiDrawRes->has_value()) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            auto aiTexRes =
                pool.acquire(vf.width, vf.height, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!aiTexRes) return core::Err(aiTexRes.error().code, aiTexRes.error().message);
            auto aiRtRes = createTransientSubRt(aiTexRes->get());
            if (!aiRtRes) return core::Err(aiRtRes.error().code, aiRtRes.error().message);

            RecordedSubPass aiPass;
            aiPass.rt = aiRtRes.value();
            aiPass.clearColor = QColor(0, 0, 0, 0);
            aiPass.viewW = static_cast<float>(vf.width);
            aiPass.viewH = static_cast<float>(vf.height);
            aiPass.draws.push_back(**aiDrawRes);
            outSubPasses.push_back(std::move(aiPass));

            QRhiTexture* aiTex = aiTexRes->get();
            outTransientTextures.push_back(std::move(aiTexRes.value()));

            auto combinedRes = prepareTransformedGpuRgbaDraw(aiTex,
                                                             vf.width,
                                                             vf.height,
                                                             layer,
                                                             targetW,
                                                             targetH,
                                                             clampedOpacity,
                                                             rhi->isYUpInFramebuffer(),
                                                             targetRgbaPipe,
                                                             batch,
                                                             ioSlotIdx,
                                                             outTransientTextures);
            if (!combinedRes) {
                return core::Err(combinedRes.error().code, combinedRes.error().message);
            }
            return std::optional<PreparedDraw>{combinedRes.value()};
        }
        const bool hasRgba =
            (!hasVideo && layer.rgbaFrame != nullptr && layer.rgbaFrame->byteSize() > 0);
        const bool hasSolid = (!hasVideo && !hasRgba && layer.solidColor.has_value());
        if (!hasVideo && !hasRgba && !hasSolid) {
            return std::optional<PreparedDraw>{std::nullopt};
        }

        const QMatrix4x4 clipCorr = rhi->clipSpaceCorrMatrix();
        const auto targetWf = static_cast<float>(targetW);
        const auto targetHf = static_cast<float>(targetH);

        QRhiTexture* tex1 = dummyTexY.get();
        QRhiTexture* tex2 = dummyTexUV.get();
        QRhiTexture* tex3 = dummyTexMatte.get();
        QRhiGraphicsPipeline* chosenPipeline = targetYuvPipe;
        bool layerUsesNativeP010 = false;
        bool layerHasMatte = false;
        bool layerUsesPreRasterizedUserMask = false;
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
            } else if (hasUserMask) {
                auto umRes = uploadR8MaskPlane(*layer.userMask, batch, outTransientTextures);
                if (!umRes) return core::Err(umRes.error().code, umRes.error().message);
                tex3 = umRes.value();
                layerUsesPreRasterizedUserMask = true;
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
            if (hasUserMask) {
                auto umRes = uploadR8MaskPlane(*layer.userMask, batch, outTransientTextures);
                if (!umRes) return core::Err(umRes.error().code, umRes.error().message);
                tex3 = umRes.value();
                layerUsesPreRasterizedUserMask = true;
            }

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
        constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
        uboData.anchorAndRot[0] = layer.transform.anchor.x;
        uboData.anchorAndRot[1] = layer.transform.anchor.y;
        uboData.anchorAndRot[2] = std::cos(rad);
        uboData.anchorAndRot[3] = std::sin(rad);
        uboData.perspective3D[0] = layer.transform.rotateXDegrees * kDegToRad;
        uboData.perspective3D[1] = layer.transform.rotateYDegrees * kDegToRad;
        uboData.perspective3D[2] = std::clamp(layer.transform.perspectiveStrength, 0.15f, 2.5f);
        uboData.perspective3D[3] = std::clamp(layer.transform.zDepthOffset, -1.5f, 1.5f);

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

            if (layer.inputColor.has_value() && layer.inputColor->active()) {
                const auto& profInfo = core::inputColorProfileInfo(layer.inputColor->profile);
                const core::Mat3 gamutM = core::gamutToRec709Matrix(layer.inputColor->profile);
                uboData.gradeDetail[0] = static_cast<float>(static_cast<int>(profInfo.curveId));
                uboData.gradeDetail[1] =
                    std::exp2(std::clamp(layer.inputColor->exposureEv, -6.0f, 6.0f));
                uboData.gradeWheelLift[0] = gamutM.m[0];
                uboData.gradeWheelLift[1] = gamutM.m[1];
                uboData.gradeWheelLift[2] = gamutM.m[2];
                uboData.gradeWheelGamma[0] = gamutM.m[3];
                uboData.gradeWheelGamma[1] = gamutM.m[4];
                uboData.gradeWheelGamma[2] = gamutM.m[5];
                uboData.gradeWheelGain[0] = gamutM.m[6];
                uboData.gradeWheelGain[1] = gamutM.m[7];
                uboData.gradeWheelGain[2] = gamutM.m[8];
            }
        } else if (hasRgba) {
            uboData.colorParams[0] = 2.0f;
        } else {
            uboData.colorParams[0] = 1.0f;
            uboData.solidColor[0] = layer.solidColor->r;
            uboData.solidColor[1] = layer.solidColor->g;
            uboData.solidColor[2] = layer.solidColor->b;
            uboData.solidColor[3] = layer.solidColor->a;
            if (hasUserMask) {
                auto umRes = uploadR8MaskPlane(*layer.userMask, batch, outTransientTextures);
                if (!umRes) return core::Err(umRes.error().code, umRes.error().message);
                tex3 = umRes.value();
                layerUsesPreRasterizedUserMask = true;
            }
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
        } else if (layerUsesPreRasterizedUserMask) {
            uboData.opacityAndOrient[3] = 1.0f;
            uboData.extraParams1[1] = 1.0f;
        }
        if (layer.edgeMirrorPadding && layer.mirrorZoomRatio > 1.0005f) {
            uboData.extraParams1[2] = layer.mirrorZoomRatio;
        }

        auto slotRes = acquireLayerSlot(ioSlotIdx++, tex1, tex2, tex3);
        if (!slotRes) {
            return core::Err(slotRes.error().code, slotRes.error().message);
        }
        batch->updateDynamicBuffer(
            slotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &uboData);
        return std::optional<PreparedDraw>{PreparedDraw{chosenPipeline, slotRes.value()->srb.get()}};
    }

    // Prepares a full-screen texture blit draw (used after offscreen filter/transition/blend sub-passes)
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

    // Applies optional `chroma_key.frag`, `filter_layer.frag`, `color_grade.frag`,
    // stacked `video_fx_*.frag`, and/or `motion_blur.frag` passes onto `currentTex` (shared
    // between regular clips and `AdjustmentLayerSource` backdrop grading).
    [[nodiscard]] core::Result<QRhiTexture*> applyPostPassesToTexture(
        QRhiTexture* currentTex,
        const std::optional<FilterRenderParams>& filter,
        const std::optional<ColorGradeRenderParams>& colorGrade,
        float finalLayerOpacity,
        std::uint32_t targetW,
        std::uint32_t targetH,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<RecordedSubPass>& outSubPasses,
        std::vector<PooledTexture>& outTransientTextures,
        const std::optional<ChromaKeyRenderParams>& chromaKey = std::nullopt,
        const std::optional<MotionBlurRenderParams>& motionBlur = std::nullopt,
        std::span<const VideoFxPassParams> videoFxPasses = {}) {
        QRhi* rhi = rhiCtx.rhi();
        const auto targetWf = static_cast<float>(targetW);
        const auto targetHf = static_cast<float>(targetH);

        if (chromaKey.has_value()) {
            auto ckTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!ckTexRes) {
                return core::Err(ckTexRes.error().code, ckTexRes.error().message);
            }
            auto ckRtRes = createTransientSubRt(ckTexRes->get());
            if (!ckRtRes) return core::Err(ckRtRes.error().code, ckRtRes.error().message);

            const ChromaKeyRenderParams& ckp = *chromaKey;
            const bool hasLaterPass = filter.has_value() || colorGrade.has_value() ||
                                      !videoFxPasses.empty() || motionBlur.has_value();
            const float passOp = hasLaterPass ? 1.0f : finalLayerOpacity;

            LayerUniformBlock ckUbo{};
            initIdentityFullScreenUbo(ckUbo,
                                      rhi->clipSpaceCorrMatrix(),
                                      targetWf,
                                      targetHf,
                                      passOp,
                                      rhi->isYUpInFramebuffer());
            ckUbo.colorParams[0] = ckp.settings.similarity;
            ckUbo.colorParams[1] = ckp.settings.smoothness;
            ckUbo.colorParams[2] = ckp.settings.spillSuppression;
            ckUbo.colorParams[3] = ckp.settings.feather;
            ckUbo.solidColor[0] = ckp.settings.keyColor.r;
            ckUbo.solidColor[1] = ckp.settings.keyColor.g;
            ckUbo.solidColor[2] = ckp.settings.keyColor.b;
            ckUbo.solidColor[3] = 1.0f;
            ckUbo.extraParams0[0] = 1.0f / std::max(1.0f, targetWf);
            ckUbo.extraParams0[1] = 1.0f / std::max(1.0f, targetHf);

            QRhiTexture* fxMaskTex = dummyTexMatte.get();
            if (ckp.effectMask != nullptr && ckp.effectMask->byteSize() > 0 &&
                ckp.effectMask->width > 0 && ckp.effectMask->height > 0) {
                auto fxMaskRes = uploadR8MaskPlane(*ckp.effectMask, batch, outTransientTextures);
                if (!fxMaskRes) {
                    return core::Err(fxMaskRes.error().code, fxMaskRes.error().message);
                }
                fxMaskTex = fxMaskRes.value();
                ckUbo.opacityAndOrient[3] = 1.0f;
            }

            auto ckSlotRes = acquireLayerSlot(ioSlotIdx++, currentTex, dummyTexUV.get(), fxMaskTex);
            if (!ckSlotRes) {
                return core::Err(ckSlotRes.error().code, ckSlotRes.error().message);
            }
            batch->updateDynamicBuffer(
                ckSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &ckUbo);

            RecordedSubPass ckSub;
            ckSub.rt = ckRtRes.value();
            ckSub.viewW = targetWf;
            ckSub.viewH = targetHf;
            ckSub.draws.push_back(
                PreparedDraw{offscreenChromaKeyPipeline.get(), ckSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(ckSub));

            currentTex = ckTexRes->get();
            outTransientTextures.push_back(std::move(ckTexRes.value()));
        }

        if (filter.has_value()) {
            auto filtTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!filtTexRes) {
                return core::Err(filtTexRes.error().code, filtTexRes.error().message);
            }
            auto filtRtRes = createTransientSubRt(filtTexRes->get());
            if (!filtRtRes) return core::Err(filtRtRes.error().code, filtRtRes.error().message);

            const FilterRenderParams& fp = *filter;
            const float passOp =
                (colorGrade.has_value() || !videoFxPasses.empty() || motionBlur.has_value())
                    ? 1.0f
                    : finalLayerOpacity;
            LayerUniformBlock fltUbo{};
            initIdentityFullScreenUbo(fltUbo,
                                      rhi->clipSpaceCorrMatrix(),
                                      targetWf,
                                      targetHf,
                                      passOp,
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

            QRhiTexture* fxMaskTex = dummyTexMatte.get();
            if (fp.effectMask != nullptr && fp.effectMask->byteSize() > 0 &&
                fp.effectMask->width > 0 && fp.effectMask->height > 0) {
                auto fxMaskRes = uploadR8MaskPlane(*fp.effectMask, batch, outTransientTextures);
                if (!fxMaskRes) {
                    return core::Err(fxMaskRes.error().code, fxMaskRes.error().message);
                }
                fxMaskTex = fxMaskRes.value();
                fltUbo.opacityAndOrient[3] = 1.0f;
            }

            auto fltSlotRes = acquireLayerSlot(ioSlotIdx++, currentTex, dummyTexUV.get(), fxMaskTex);
            if (!fltSlotRes) {
                return core::Err(fltSlotRes.error().code, fltSlotRes.error().message);
            }
            batch->updateDynamicBuffer(
                fltSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &fltUbo);

            RecordedSubPass fltSub;
            fltSub.rt = filtRtRes.value();
            fltSub.viewW = targetWf;
            fltSub.viewH = targetHf;
            fltSub.draws.push_back(
                PreparedDraw{offscreenFilterPipeline.get(), fltSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(fltSub));

            currentTex = filtTexRes->get();
            outTransientTextures.push_back(std::move(filtTexRes.value()));
        }

        if (colorGrade.has_value()) {
            auto gradeTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!gradeTexRes) {
                return core::Err(gradeTexRes.error().code, gradeTexRes.error().message);
            }
            auto gradeRtRes = createTransientSubRt(gradeTexRes->get());
            if (!gradeRtRes) {
                return core::Err(gradeRtRes.error().code, gradeRtRes.error().message);
            }

            const ColorGradeRenderParams& cgp = *colorGrade;
            const core::ColorGrade& g = cgp.grade;

            // Optional `256 x 2` Curves LUT texture (`binding 2`)
            QRhiTexture* curveTexPtr = dummyTexUV.get();
            std::size_t curveLutWidth = core::BakedColorCurveLut::kDefaultWidth;
            const bool hasCurves =
                cgp.bakedCurves.primaryActive || cgp.bakedCurves.secondaryActive;
            if (hasCurves && cgp.bakedCurves.width >= 2U &&
                !cgp.bakedCurves.rgbaFloatPixels.empty()) {
                curveLutWidth = cgp.bakedCurves.width;
                const QRhiTexture::Format curveFmt =
                    useFloat16Lut ? QRhiTexture::RGBA16F : QRhiTexture::RGBA8;
                auto curveTexRes = pool.acquire(
                    static_cast<std::uint32_t>(curveLutWidth),
                    static_cast<std::uint32_t>(core::BakedColorCurveLut::kRows),
                    curveFmt);
                if (!curveTexRes) {
                    return core::Err(curveTexRes.error().code, curveTexRes.error().message);
                }

                QByteArray curveBytes;
                if (useFloat16Lut) {
                    const std::size_t nFloats = cgp.bakedCurves.rgbaFloatPixels.size();
                    curveBytes.resize(static_cast<qsizetype>(nFloats * sizeof(std::uint16_t)));
                    auto* dstHalf = reinterpret_cast<std::uint16_t*>(curveBytes.data());
                    for (std::size_t k = 0; k < nFloats; ++k) {
                        const qfloat16 hf(cgp.bakedCurves.rgbaFloatPixels[k]);
                        std::memcpy(&dstHalf[k], &hf, sizeof(std::uint16_t));
                    }
                } else {
                    curveBytes = QByteArray(
                        reinterpret_cast<const char*>(cgp.bakedCurves.rgba8Pixels.data()),
                        static_cast<qsizetype>(cgp.bakedCurves.rgba8Pixels.size()));
                }

                batch->uploadTexture(
                    curveTexRes->get(),
                    QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                        0, 0, QRhiTextureSubresourceUploadDescription(curveBytes))));
                curveTexPtr = curveTexRes->get();
                outTransientTextures.push_back(std::move(curveTexRes.value()));
            }

            // Optional `.cube` 3D LUT 2D-atlas texture (`binding 3`, cached across frames!)
            QRhiTexture* lut3dTexPtr = dummyTexMatte.get();
            std::uint32_t activeLutSize = 0U;
            float activeLutIntensity = 0.0f;
            core::Vec3 lutDomMin{0.0f, 0.0f, 0.0f};
            core::Vec3 lutDomMax{1.0f, 1.0f, 1.0f};

            if (g.lut.enabled && cgp.packedLut3D != nullptr &&
                cgp.packedLut3D->lutSize >= 2U && cgp.evaluatedLutIntensity > 0.0001f) {
                const PackedCubeLut2D& pl = *cgp.packedLut3D;
                activeLutSize = pl.lutSize;
                activeLutIntensity = std::clamp(cgp.evaluatedLutIntensity, 0.0f, 1.0f);
                lutDomMin = pl.domainMin;
                lutDomMax = pl.domainMax;

                QRhiTexture* cachedGpuLut = nullptr;
                for (auto& slot : cachedLut3dTextures) {
                    if (slot.sourcePtr == &pl && slot.cacheKey == pl.cacheKey &&
                        slot.texture.get() != nullptr) {
                        slot.lastUsedTick = ++lutCacheTick;
                        cachedGpuLut = slot.texture.get();
                        break;
                    }
                }

                if (cachedGpuLut == nullptr) {
                    const QRhiTexture::Format lutFmt =
                        useFloat16Lut ? QRhiTexture::RGBA16F : QRhiTexture::RGBA8;
                    auto newLutTexRes = pool.acquire(pl.atlasWidth, pl.atlasHeight, lutFmt);
                    if (!newLutTexRes) {
                        return core::Err(newLutTexRes.error().code, newLutTexRes.error().message);
                    }

                    QByteArray lutBytes;
                    if (useFloat16Lut) {
                        lutBytes = QByteArray(
                            reinterpret_cast<const char*>(pl.rgba16fHalfWords.data()),
                            static_cast<qsizetype>(pl.rgba16fHalfWords.size() *
                                                   sizeof(std::uint16_t)));
                    } else {
                        lutBytes = QByteArray(
                            reinterpret_cast<const char*>(pl.rgba8Pixels.data()),
                            static_cast<qsizetype>(pl.rgba8Pixels.size()));
                    }

                    batch->uploadTexture(
                        newLutTexRes->get(),
                        QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                            0, 0, QRhiTextureSubresourceUploadDescription(lutBytes))));
                    cachedGpuLut = newLutTexRes->get();

                    if (cachedLut3dTextures.size() >= 4U) {
                        auto victim = cachedLut3dTextures.begin();
                        for (auto it = cachedLut3dTextures.begin();
                             it != cachedLut3dTextures.end();
                             ++it) {
                            if (it->lastUsedTick < victim->lastUsedTick) {
                                victim = it;
                            }
                        }
                        cachedLut3dTextures.erase(victim);
                    }
                    cachedLut3dTextures.push_back(CachedDeviceLut3D{
                        pl.cacheKey,
                        &pl,
                        std::move(newLutTexRes.value()),
                        ++lutCacheTick,
                    });
                }
                lut3dTexPtr = cachedGpuLut;
            }

            LayerUniformBlock cgUbo{};
            initIdentityFullScreenUbo(
                cgUbo,
                rhi->clipSpaceCorrMatrix(),
                targetWf,
                targetHf,
                (!videoFxPasses.empty() || motionBlur.has_value()) ? 1.0f : finalLayerOpacity,
                rhi->isYUpInFramebuffer());
            cgUbo.colorParams[0] = g.basic.exposure;
            cgUbo.colorParams[1] = g.basic.contrast;
            cgUbo.colorParams[2] = g.basic.highlights;
            cgUbo.colorParams[3] = g.basic.shadows;

            cgUbo.solidColor[0] = g.basic.whites;
            cgUbo.solidColor[1] = g.basic.blacks;
            cgUbo.solidColor[2] = g.basic.temperature;
            cgUbo.solidColor[3] = g.basic.tint;

            cgUbo.extraParams0[0] = g.basic.vibrance;
            cgUbo.extraParams0[1] = g.basic.saturation;
            cgUbo.extraParams0[2] = std::clamp(g.wheels.lumaMix, 0.0f, 1.0f);
            cgUbo.extraParams0[3] = core::isColorWheelsIdentity(g.wheels) ? 0.0f : 1.0f;

            cgUbo.extraParams1[0] = cgp.bakedCurves.primaryActive ? 1.0f : 0.0f;
            cgUbo.extraParams1[1] = cgp.bakedCurves.secondaryActive ? 1.0f : 0.0f;
            cgUbo.extraParams1[2] = static_cast<float>(activeLutSize);
            cgUbo.extraParams1[3] = activeLutIntensity;

            cgUbo.gradeWheelLift[0] = g.wheels.lift.x;
            cgUbo.gradeWheelLift[1] = g.wheels.lift.y;
            cgUbo.gradeWheelLift[2] = g.wheels.lift.z;
            cgUbo.gradeWheelLift[3] = g.wheels.lift.w;

            cgUbo.gradeWheelGamma[0] = g.wheels.gamma.x;
            cgUbo.gradeWheelGamma[1] = g.wheels.gamma.y;
            cgUbo.gradeWheelGamma[2] = g.wheels.gamma.z;
            cgUbo.gradeWheelGamma[3] = g.wheels.gamma.w;

            cgUbo.gradeWheelGain[0] = g.wheels.gain.x;
            cgUbo.gradeWheelGain[1] = g.wheels.gain.y;
            cgUbo.gradeWheelGain[2] = g.wheels.gain.z;
            cgUbo.gradeWheelGain[3] = g.wheels.gain.w;

            cgUbo.gradeWheelOffset[0] = g.wheels.offset.x;
            cgUbo.gradeWheelOffset[1] = g.wheels.offset.y;
            cgUbo.gradeWheelOffset[2] = g.wheels.offset.z;
            cgUbo.gradeWheelOffset[3] = g.wheels.offset.w;

            cgUbo.gradeLutMin[0] = lutDomMin.x;
            cgUbo.gradeLutMin[1] = lutDomMin.y;
            cgUbo.gradeLutMin[2] = lutDomMin.z;
            cgUbo.gradeLutMin[3] = static_cast<float>(curveLutWidth);

            cgUbo.gradeLutMax[0] = lutDomMax.x;
            cgUbo.gradeLutMax[1] = lutDomMax.y;
            cgUbo.gradeLutMax[2] = lutDomMax.z;
            cgUbo.gradeLutMax[3] = g.enabled ? 1.0f : 0.0f;

            for (std::size_t r = 0; r < core::kHslColorRangeCount; ++r) {
                const core::HslRangeAdjustment& a = g.hslSecondary.ranges[r];
                cgUbo.gradeHsl[r][0] = std::clamp(a.hueShift, -1.0f, 1.0f);
                cgUbo.gradeHsl[r][1] = std::clamp(a.saturationShift, -1.0f, 1.0f);
                cgUbo.gradeHsl[r][2] = std::clamp(a.lightnessShift, -1.0f, 1.0f);
            }
            cgUbo.gradeDetail[0] =
                core::isSharpenIdentity(g.sharpen) ? 0.0f : std::min(g.sharpen, 1.0f);
            cgUbo.gradeDetail[1] = core::isHslSecondaryIdentity(g.hslSecondary) ? 0.0f : 1.0f;

            auto cgSlotRes = acquireLayerSlot(ioSlotIdx++, currentTex, curveTexPtr, lut3dTexPtr);
            if (!cgSlotRes) {
                return core::Err(cgSlotRes.error().code, cgSlotRes.error().message);
            }
            batch->updateDynamicBuffer(
                cgSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &cgUbo);

            RecordedSubPass cgSub;
            cgSub.rt = gradeRtRes.value();
            cgSub.viewW = targetWf;
            cgSub.viewH = targetHf;
            cgSub.draws.push_back(
                PreparedDraw{offscreenColorGradePipeline.get(), cgSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(cgSub));

            currentTex = gradeTexRes->get();
            outTransientTextures.push_back(std::move(gradeTexRes.value()));
        }

        for (std::size_t fxIdx = 0; fxIdx < videoFxPasses.size(); ++fxIdx) {
            const VideoFxPassParams& vfx = videoFxPasses[fxIdx];
            if (vfx.intensity <= 0.0001f) {
                continue;
            }
            bool hasRemainingActiveFx = false;
            for (std::size_t rem = fxIdx + 1U; rem < videoFxPasses.size(); ++rem) {
                if (videoFxPasses[rem].intensity > 0.0001f) {
                    hasRemainingActiveFx = true;
                    break;
                }
            }
            const bool isLastPostPass = !hasRemainingActiveFx && !motionBlur.has_value();
            const float passOp = isLastPostPass ? finalLayerOpacity : 1.0f;

            auto vfxTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!vfxTexRes) {
                return core::Err(vfxTexRes.error().code, vfxTexRes.error().message);
            }
            auto vfxRtRes = createTransientSubRt(vfxTexRes->get());
            if (!vfxRtRes) {
                return core::Err(vfxRtRes.error().code, vfxRtRes.error().message);
            }

            LayerUniformBlock vfxUbo{};
            initIdentityFullScreenUbo(vfxUbo,
                                      rhi->clipSpaceCorrMatrix(),
                                      targetWf,
                                      targetHf,
                                      passOp,
                                      rhi->isYUpInFramebuffer());
            vfxUbo.colorParams[0] = static_cast<float>(vfx.shaderMode);
            vfxUbo.colorParams[1] = std::clamp(vfx.intensity, 0.0f, 1.0f);
            vfxUbo.colorParams[2] = std::max(0.0f, vfx.timeSeconds);
            vfxUbo.colorParams[3] = std::clamp(vfx.speed, 0.0f, 3.0f);
            vfxUbo.solidColor[0] = std::clamp(vfx.paramA, 0.0f, 1.0f);
            vfxUbo.solidColor[1] = std::clamp(vfx.paramB, 0.0f, 1.0f);
            vfxUbo.solidColor[2] = 1.0f / std::max(1.0f, targetWf);
            vfxUbo.solidColor[3] = 1.0f / std::max(1.0f, targetHf);
            vfxUbo.extraParams0[0] = std::clamp(vfx.tintColor.r, 0.0f, 1.0f);
            vfxUbo.extraParams0[1] = std::clamp(vfx.tintColor.g, 0.0f, 1.0f);
            vfxUbo.extraParams0[2] = std::clamp(vfx.tintColor.b, 0.0f, 1.0f);
            vfxUbo.extraParams0[3] = targetWf / std::max(1.0f, targetHf);

            QRhiTexture* fxMaskTex = dummyTexMatte.get();
            if (vfx.effectMask != nullptr && vfx.effectMask->byteSize() > 0 &&
                vfx.effectMask->width > 0 && vfx.effectMask->height > 0) {
                auto fxMaskRes = uploadR8MaskPlane(*vfx.effectMask, batch, outTransientTextures);
                if (!fxMaskRes) {
                    return core::Err(fxMaskRes.error().code, fxMaskRes.error().message);
                }
                fxMaskTex = fxMaskRes.value();
                vfxUbo.opacityAndOrient[3] = 1.0f;
            }

            auto vfxSlotRes =
                acquireLayerSlot(ioSlotIdx++, currentTex, dummyTexUV.get(), fxMaskTex);
            if (!vfxSlotRes) {
                return core::Err(vfxSlotRes.error().code, vfxSlotRes.error().message);
            }
            batch->updateDynamicBuffer(
                vfxSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &vfxUbo);

            QRhiGraphicsPipeline* chosenVfxPipe =
                (vfx.shaderPass == core::VideoFxShaderPass::Overlays)
                    ? offscreenVideoFxOverlaysPipeline.get()
                    : offscreenVideoFxStylizePipeline.get();

            RecordedSubPass vfxSub;
            vfxSub.rt = vfxRtRes.value();
            vfxSub.viewW = targetWf;
            vfxSub.viewH = targetHf;
            vfxSub.draws.push_back(PreparedDraw{chosenVfxPipe, vfxSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(vfxSub));

            currentTex = vfxTexRes->get();
            outTransientTextures.push_back(std::move(vfxTexRes.value()));
        }

        if (motionBlur.has_value()) {
            auto mbTexRes = pool.acquire(
                targetW, targetH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!mbTexRes) {
                return core::Err(mbTexRes.error().code, mbTexRes.error().message);
            }
            auto mbRtRes = createTransientSubRt(mbTexRes->get());
            if (!mbRtRes) return core::Err(mbRtRes.error().code, mbRtRes.error().message);

            const MotionBlurRenderParams& mbp = *motionBlur;
            LayerUniformBlock mbUbo{};
            initIdentityFullScreenUbo(mbUbo,
                                      rhi->clipSpaceCorrMatrix(),
                                      targetWf,
                                      targetHf,
                                      finalLayerOpacity,
                                      rhi->isYUpInFramebuffer());
            mbUbo.colorParams[0] = mbp.velocity.translationUv.x;
            mbUbo.colorParams[1] = mbp.velocity.translationUv.y;
            mbUbo.colorParams[2] = mbp.velocity.pivotUv.x;
            mbUbo.colorParams[3] = mbp.velocity.pivotUv.y;
            mbUbo.solidColor[0] = mbp.velocity.radialZoomDelta;
            mbUbo.solidColor[1] = mbp.velocity.rotationDeltaRad;
            mbUbo.solidColor[2] = static_cast<float>(std::clamp(mbp.settings.samples, 2, 16));
            mbUbo.solidColor[3] = targetWf / std::max(1.0f, targetHf);

            QRhiTexture* fxMaskTex = dummyTexMatte.get();
            if (mbp.effectMask != nullptr && mbp.effectMask->byteSize() > 0 &&
                mbp.effectMask->width > 0 && mbp.effectMask->height > 0) {
                auto fxMaskRes = uploadR8MaskPlane(*mbp.effectMask, batch, outTransientTextures);
                if (!fxMaskRes) {
                    return core::Err(fxMaskRes.error().code, fxMaskRes.error().message);
                }
                fxMaskTex = fxMaskRes.value();
                mbUbo.opacityAndOrient[3] = 1.0f;
            }

            auto mbSlotRes = acquireLayerSlot(ioSlotIdx++, currentTex, dummyTexUV.get(), fxMaskTex);
            if (!mbSlotRes) {
                return core::Err(mbSlotRes.error().code, mbSlotRes.error().message);
            }
            batch->updateDynamicBuffer(
                mbSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &mbUbo);

            RecordedSubPass mbSub;
            mbSub.rt = mbRtRes.value();
            mbSub.viewW = targetWf;
            mbSub.viewH = targetHf;
            mbSub.draws.push_back(
                PreparedDraw{offscreenMotionBlurPipeline.get(), mbSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(mbSub));

            currentTex = mbTexRes->get();
            outTransientTextures.push_back(std::move(mbTexRes.value()));
        }

        return currentTex;
    }

    // Prepares a non-adjustment `Normal`-blended layer draw (including Transition, Nested Sequence,
    // Filter, and Color Grade sub-passes).
    [[nodiscard]] core::Result<std::optional<PreparedDraw>> prepareGeneralLayerDraw(
        const LayerRenderItem& layer,
        std::uint32_t targetW,
        std::uint32_t targetH,
        QRhiGraphicsPipeline* callerYuvPipe,
        QRhiGraphicsPipeline* callerRgbaPipe,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<RecordedSubPass>& outSubPasses,
        std::vector<PooledTexture>& outTransientTextures,
        int nestingDepth) {
        QRhi* rhi = rhiCtx.rhi();
        const auto targetWf = static_cast<float>(targetW);
        const auto targetHf = static_cast<float>(targetH);

        // 0. Blur Backdrop Sub-Pass (`1/4`-resolution Fill render + 2-pass 13-tap Gaussian blur)
        if (layer.isBlurBackdrop) {
            const std::uint32_t blurW =
                std::clamp<std::uint32_t>(((targetW / 4U) + 1U) & ~1U, 16U, 960U);
            const std::uint32_t blurH =
                std::clamp<std::uint32_t>(((targetH / 4U) + 1U) & ~1U, 16U, 960U);
            const auto blurWf = static_cast<float>(blurW);
            const auto blurHf = static_cast<float>(blurH);

            LayerRenderItem unblurredFill = layer;
            unblurredFill.isBlurBackdrop = false;
            unblurredFill.opacity = 1.0f;

            auto fillDrawRes = prepareGeneralLayerDraw(unblurredFill,
                                                       blurW,
                                                       blurH,
                                                       offscreenYuvPipeline.get(),
                                                       offscreenRgbaPipeline.get(),
                                                       batch,
                                                       ioSlotIdx,
                                                       outSubPasses,
                                                       outTransientTextures,
                                                       nestingDepth);
            if (!fillDrawRes) return fillDrawRes;
            if (!fillDrawRes->has_value()) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            auto rawBlurTexRes =
                pool.acquire(blurW, blurH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!rawBlurTexRes) {
                return core::Err(rawBlurTexRes.error().code, rawBlurTexRes.error().message);
            }
            auto rawBlurRtRes = createTransientSubRt(rawBlurTexRes->get());
            if (!rawBlurRtRes) {
                return core::Err(rawBlurRtRes.error().code, rawBlurRtRes.error().message);
            }

            RecordedSubPass rawPass;
            rawPass.rt = rawBlurRtRes.value();
            rawPass.clearColor = QColor(0, 0, 0, 255);
            rawPass.viewW = blurWf;
            rawPass.viewH = blurHf;
            rawPass.draws.push_back(**fillDrawRes);
            outSubPasses.push_back(std::move(rawPass));

            QRhiTexture* curTex = rawBlurTexRes->get();
            outTransientTextures.push_back(std::move(rawBlurTexRes.value()));

            const float strength = std::clamp(layer.blurBackdropStrength, 0.0f, 1.0f);
            const float darken = std::clamp(layer.blurBackdropDarken, 0.0f, 0.85f);
            const float stepRadius = (strength > 0.001f) ? (0.35f + 2.40f * strength) : 0.0f;

            auto record1DBlurPass = [&](QRhiTexture* inTex,
                                        float stepX,
                                        float stepY,
                                        float passDarken) -> core::Result<QRhiTexture*> {
                auto outTexRes =
                    pool.acquire(blurW, blurH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
                if (!outTexRes) {
                    return core::Err(outTexRes.error().code, outTexRes.error().message);
                }
                auto outRtRes = createTransientSubRt(outTexRes->get());
                if (!outRtRes) {
                    return core::Err(outRtRes.error().code, outRtRes.error().message);
                }

                LayerUniformBlock bUbo{};
                initIdentityFullScreenUbo(bUbo,
                                          rhi->clipSpaceCorrMatrix(),
                                          blurWf,
                                          blurHf,
                                          1.0f,
                                          rhi->isYUpInFramebuffer());
                bUbo.extraParams0[0] = stepX;
                bUbo.extraParams0[1] = stepY;
                bUbo.extraParams0[2] = passDarken;

                auto bSlotRes = acquireLayerSlot(ioSlotIdx++, inTex, dummyTexUV.get());
                if (!bSlotRes) {
                    return core::Err(bSlotRes.error().code, bSlotRes.error().message);
                }
                batch->updateDynamicBuffer(
                    bSlotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &bUbo);

                RecordedSubPass bp;
                bp.rt = outRtRes.value();
                bp.clearColor = QColor(0, 0, 0, 255);
                bp.viewW = blurWf;
                bp.viewH = blurHf;
                bp.draws.push_back(PreparedDraw{offscreenBlurBackdropPipeline.get(),
                                                bSlotRes.value()->srb.get()});
                outSubPasses.push_back(std::move(bp));

                QRhiTexture* outPtr = outTexRes->get();
                outTransientTextures.push_back(std::move(outTexRes.value()));
                return outPtr;
            };

            if (stepRadius > 0.0f) {
                auto horizRes = record1DBlurPass(curTex, stepRadius / blurWf, 0.0f, 0.0f);
                if (!horizRes) {
                    return core::Err(horizRes.error().code, horizRes.error().message);
                }
                auto vertRes =
                    record1DBlurPass(horizRes.value(), 0.0f, stepRadius / blurHf, darken);
                if (!vertRes) {
                    return core::Err(vertRes.error().code, vertRes.error().message);
                }
                curTex = vertRes.value();
            } else if (darken > 0.001f) {
                auto dimRes = record1DBlurPass(curTex, 0.0f, 0.0f, darken);
                if (!dimRes) {
                    return core::Err(dimRes.error().code, dimRes.error().message);
                }
                curTex = dimRes.value();
            }

            auto upscaleRes = prepareFullScreenTextureDraw(
                curTex, targetW, targetH, std::clamp(layer.opacity, 0.0f, 1.0f),
                callerRgbaPipe, batch, ioSlotIdx);
            if (!upscaleRes) {
                return core::Err(upscaleRes.error().code, upscaleRes.error().message);
            }
            return std::optional<PreparedDraw>{upscaleRes.value()};
        }

        // 1. Transition Sub-Pass (`outgoingLayers` + `incomingLayers` -> `transition*.frag`)
        if (layer.transitionPass != nullptr) {
            const TransitionSubPass& tr = *layer.transitionPass;
            const bool advanced = core::TransitionCatalog::isAdvancedShaderMode(tr.shaderMode);
            // An inverted shape or door reveal is the same reveal played backwards with the two
            // pictures swapped; the luma wipe inverts its matte in the shader instead.
            const bool reversed = tr.invert && !advanced;
            const auto& fromLayers = reversed ? tr.incomingLayers : tr.outgoingLayers;
            const auto& toLayers = reversed ? tr.outgoingLayers : tr.incomingLayers;
            const float progress = std::clamp(tr.progress01, 0.0f, 1.0f);
            const bool hasOut = !fromLayers.empty();
            const bool hasIn = !toLayers.empty();
            if (!hasOut && !hasIn) {
                return std::optional<PreparedDraw>{std::nullopt};
            }

            QRhiTexture* outTexPtr = dummyTexY.get();
            if (hasOut) {
                auto texARes = recordLayersToOffscreenTexture(
                    fromLayers,
                    targetW,
                    targetH,
                    core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.0f},
                    batch,
                    ioSlotIdx,
                    outSubPasses,
                    outTransientTextures,
                    nestingDepth);
                if (!texARes) return core::Err(texARes.error().code, texARes.error().message);
                outTexPtr = texARes.value();
            }

            QRhiTexture* inTexPtr = dummyTexY.get();
            if (hasIn) {
                auto texBRes = recordLayersToOffscreenTexture(
                    toLayers,
                    targetW,
                    targetH,
                    core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.0f},
                    batch,
                    ioSlotIdx,
                    outSubPasses,
                    outTransientTextures,
                    nestingDepth);
                if (!texBRes) return core::Err(texBRes.error().code, texBRes.error().message);
                inTexPtr = texBRes.value();
            }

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
            trUbo.colorParams[1] = reversed ? 1.0f - progress : progress;
            trUbo.colorParams[2] = tr.softness;
            trUbo.colorParams[3] = tr.blurRadius;
            trUbo.solidColor[0] = tr.zoomFactor;
            trUbo.solidColor[1] = hasOut ? 1.0f : 0.0f;
            trUbo.solidColor[2] = hasIn ? 1.0f : 0.0f;
            trUbo.extraParams0[0] = tr.colorTint.r;
            trUbo.extraParams0[1] = tr.colorTint.g;
            trUbo.extraParams0[2] = tr.colorTint.b;
            trUbo.extraParams0[3] = tr.colorTint.a;
            trUbo.extraParams1[0] =
                tr.directionAngleDegrees * (std::numbers::pi_v<float> / 180.0f);
            trUbo.extraParams1[1] = tr.invert ? 1.0f : 0.0f;

            QRhiTexture* matteTexPtr = nullptr;
            if (advanced && tr.lumaMatte != nullptr && tr.lumaMatte->byteSize() > 0) {
                auto matteRes = acquireLumaMatteTexture(tr.lumaMatte, batch, outTransientTextures);
                if (!matteRes) return core::Err(matteRes.error().code, matteRes.error().message);
                matteTexPtr = matteRes.value();
                trUbo.extraParams1[2] = 1.0f;
            }

            auto trSlotRes = acquireLayerSlot(ioSlotIdx++, outTexPtr, inTexPtr, matteTexPtr);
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
                PreparedDraw{advanced ? offscreenTransitionAdvancedPipeline.get()
                                      : offscreenTransitionPipeline.get(),
                             trSlotRes.value()->srb.get()});
            outSubPasses.push_back(std::move(transPass));

            QRhiTexture* finalTransTex = transOutRes->get();
            outTransientTextures.push_back(std::move(transOutRes.value()));

            auto blitRes = prepareFullScreenTextureDraw(
                finalTransTex, targetW, targetH, 1.0f, callerRgbaPipe, batch, ioSlotIdx);
            if (!blitRes) return core::Err(blitRes.error().code, blitRes.error().message);
            return std::optional<PreparedDraw>{blitRes.value()};
        }

        // 2. Post-Leaf GPU Chroma Key, Filter, Color Grade, Stacked Video FX & Motion Blur passes
        if (layer.chromaKey.has_value() || layer.filter.has_value() ||
            layer.colorGrade.has_value() || !layer.videoFxPasses.empty() ||
            layer.motionBlur.has_value()) {
            LayerRenderItem rawCopy = layer;
            rawCopy.chromaKey.reset();
            rawCopy.filter.reset();
            rawCopy.colorGrade.reset();
            rawCopy.videoFxPasses.clear();
            rawCopy.motionBlur.reset();
            const float finalLayerOp = std::clamp(layer.opacity, 0.0f, 1.0f);
            rawCopy.opacity = 1.0f;

            auto rawDrawRes = prepareLeafLayerDraw(rawCopy,
                                                   targetW,
                                                   targetH,
                                                   offscreenYuvPipeline.get(),
                                                   offscreenRgbaPipeline.get(),
                                                   batch,
                                                   ioSlotIdx,
                                                   outSubPasses,
                                                   outTransientTextures,
                                                   nestingDepth);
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

            QRhiTexture* currentTex = rawTexRes->get();
            outTransientTextures.push_back(std::move(rawTexRes.value()));

            auto postTexRes = applyPostPassesToTexture(currentTex,
                                                       layer.filter,
                                                       layer.colorGrade,
                                                       finalLayerOp,
                                                       targetW,
                                                       targetH,
                                                       batch,
                                                       ioSlotIdx,
                                                       outSubPasses,
                                                       outTransientTextures,
                                                       layer.chromaKey,
                                                       layer.motionBlur,
                                                       layer.videoFxPasses);
            if (!postTexRes) {
                return core::Err(postTexRes.error().code, postTexRes.error().message);
            }

            auto blitRes = prepareFullScreenTextureDraw(
                postTexRes.value(), targetW, targetH, 1.0f, callerRgbaPipe, batch, ioSlotIdx);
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
                                    outSubPasses,
                                    outTransientTextures,
                                    nestingDepth);
    }

    // Prepares a full-screen `blend_layer.frag` draw (`One / Zero` overwrite into `nextAccumTex`).
    [[nodiscard]] core::Result<PreparedDraw> prepareBlendCompositeDraw(
        QRhiTexture* fgTex,
        QRhiTexture* backdropTex,
        core::BlendMode mode,
        bool isAdjustmentLayer,
        float extraOpacity,
        std::uint32_t targetW,
        std::uint32_t targetH,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx) {
        QRhi* rhi = rhiCtx.rhi();
        LayerUniformBlock ubo{};
        initIdentityFullScreenUbo(ubo,
                                  rhi->clipSpaceCorrMatrix(),
                                  static_cast<float>(targetW),
                                  static_cast<float>(targetH),
                                  std::clamp(extraOpacity, 0.0f, 1.0f),
                                  rhi->isYUpInFramebuffer());
        ubo.colorParams[0] = static_cast<float>(static_cast<int>(mode));
        ubo.colorParams[1] = isAdjustmentLayer ? 1.0f : 0.0f;

        auto slotRes = acquireLayerSlot(ioSlotIdx++, fgTex, backdropTex);
        if (!slotRes) {
            return core::Err(slotRes.error().code, slotRes.error().message);
        }
        batch->updateDynamicBuffer(slotRes.value()->ubo.get(), 0, sizeof(LayerUniformBlock), &ubo);
        return PreparedDraw{offscreenBlendPipeline.get(), slotRes.value()->srb.get()};
    }

    // Evaluates `layers` into a pooled offscreen `RGBA8` texture, handling consecutive `Normal`
    // draws, `AdjustmentLayerSource` lower-track backdrop isolation, and all 26 `BlendMode`s.
    [[nodiscard]] core::Result<QRhiTexture*> recordLayersToOffscreenTexture(
        std::span<const LayerRenderItem> layers,
        std::uint32_t targetW,
        std::uint32_t targetH,
        core::ColorRGBA clearColor,
        QRhiResourceUpdateBatch* batch,
        std::size_t& ioSlotIdx,
        std::vector<RecordedSubPass>& outSubPasses,
        std::vector<PooledTexture>& outTransientTextures,
        int nestingDepth) {
        const std::uint32_t safeW = std::max<std::uint32_t>(2U, targetW);
        const std::uint32_t safeH = std::max<std::uint32_t>(2U, targetH);
        const auto targetWf = static_cast<float>(safeW);
        const auto targetHf = static_cast<float>(safeH);
        QRhi* rhi = rhiCtx.rhi();

        auto accumTexRes =
            pool.acquire(safeW, safeH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
        if (!accumTexRes) {
            return core::Err(accumTexRes.error().code, accumTexRes.error().message);
        }
        auto accumRtRes = createTransientSubRt(accumTexRes->get());
        if (!accumRtRes) {
            return core::Err(accumRtRes.error().code, accumRtRes.error().message);
        }

        QRhiTexture* accumTex = accumTexRes->get();
        outTransientTextures.push_back(std::move(accumTexRes.value()));

        RecordedSubPass activeAccumPass;
        activeAccumPass.rt = accumRtRes.value();
        activeAccumPass.clearColor = toQColor(clearColor);
        activeAccumPass.viewW = targetWf;
        activeAccumPass.viewH = targetHf;

        for (const LayerRenderItem& layer : layers) {
            const float clampedOpacity = std::clamp(layer.opacity, 0.0f, 1.0f);
            if (clampedOpacity <= 0.0f) {
                continue;
            }

            if (!layer.isAdjustmentLayer && layer.blendMode == core::BlendMode::Normal) {
                auto drawRes = prepareGeneralLayerDraw(layer,
                                                       safeW,
                                                       safeH,
                                                       offscreenYuvPipeline.get(),
                                                       offscreenRgbaPipeline.get(),
                                                       batch,
                                                       ioSlotIdx,
                                                       outSubPasses,
                                                       outTransientTextures,
                                                       nestingDepth);
                if (!drawRes) {
                    return core::Err(drawRes.error().code, drawRes.error().message);
                }
                if (drawRes->has_value()) {
                    activeAccumPass.draws.push_back(**drawRes);
                }
                continue;
            }

            if (layer.isAdjustmentLayer) {
                // 1. Finalize lower tracks (`V1..Vk-1`) into `accumTex`
                outSubPasses.push_back(std::move(activeAccumPass));

                // 2. Grade/filter/FX the accumulated lower-track snapshot (`opacity = 1.0`)
                auto gradedBackdropRes = applyPostPassesToTexture(accumTex,
                                                                  layer.filter,
                                                                  layer.colorGrade,
                                                                  1.0f,
                                                                  safeW,
                                                                  safeH,
                                                                  batch,
                                                                  ioSlotIdx,
                                                                  outSubPasses,
                                                                  outTransientTextures,
                                                                  std::nullopt,
                                                                  std::nullopt,
                                                                  layer.videoFxPasses);
                if (!gradedBackdropRes) {
                    return core::Err(gradedBackdropRes.error().code,
                                     gradedBackdropRes.error().message);
                }

                // 3. Rasterize the Adjustment Layer's transformed & cropped quad into `fgTex`
                auto fgTexRes =
                    pool.acquire(safeW, safeH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
                if (!fgTexRes) {
                    return core::Err(fgTexRes.error().code, fgTexRes.error().message);
                }
                auto fgRtRes = createTransientSubRt(fgTexRes->get());
                if (!fgRtRes) {
                    return core::Err(fgRtRes.error().code, fgRtRes.error().message);
                }

                auto adjQuadDrawRes = prepareTransformedGpuRgbaDraw(gradedBackdropRes.value(),
                                                                    safeW,
                                                                    safeH,
                                                                    layer,
                                                                    safeW,
                                                                    safeH,
                                                                    1.0f,
                                                                    rhi->isYUpInFramebuffer(),
                                                                    offscreenRgbaReplacePipeline.get(),
                                                                    batch,
                                                                    ioSlotIdx,
                                                                    outTransientTextures);
                if (!adjQuadDrawRes) {
                    return core::Err(adjQuadDrawRes.error().code, adjQuadDrawRes.error().message);
                }

                RecordedSubPass fgPass;
                fgPass.rt = fgRtRes.value();
                fgPass.clearColor = QColor(0, 0, 0, 0);
                fgPass.viewW = targetWf;
                fgPass.viewH = targetHf;
                fgPass.draws.push_back(adjQuadDrawRes.value());
                outSubPasses.push_back(std::move(fgPass));

                QRhiTexture* fgTex = fgTexRes->get();
                outTransientTextures.push_back(std::move(fgTexRes.value()));

                // 4. Composite `fgTex` back onto `accumTex` via `blend_layer.frag` -> `nextAccumTex`
                auto nextAccumRes =
                    pool.acquire(safeW, safeH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
                if (!nextAccumRes) {
                    return core::Err(nextAccumRes.error().code, nextAccumRes.error().message);
                }
                auto nextRtRes = createTransientSubRt(nextAccumRes->get());
                if (!nextRtRes) {
                    return core::Err(nextRtRes.error().code, nextRtRes.error().message);
                }

                auto blendDrawRes = prepareBlendCompositeDraw(fgTex,
                                                              accumTex,
                                                              layer.blendMode,
                                                              /*isAdjustmentLayer=*/true,
                                                              clampedOpacity,
                                                              safeW,
                                                              safeH,
                                                              batch,
                                                              ioSlotIdx);
                if (!blendDrawRes) {
                    return core::Err(blendDrawRes.error().code, blendDrawRes.error().message);
                }

                accumTex = nextAccumRes->get();
                outTransientTextures.push_back(std::move(nextAccumRes.value()));

                activeAccumPass = RecordedSubPass{};
                activeAccumPass.rt = nextRtRes.value();
                activeAccumPass.clearColor = QColor(0, 0, 0, 0);
                activeAccumPass.viewW = targetWf;
                activeAccumPass.viewH = targetHf;
                activeAccumPass.draws.push_back(blendDrawRes.value());
                continue;
            }

            // Non-Normal `BlendMode` on a regular / nested / transition layer:
            // Render foreground at unit clip opacity into `fgTex` so 8-bit straight RGB retains
            // full precision, then blend `(fgTex, accumTex)` with `extraOpacity = clampedOpacity`!
            LayerRenderItem fgItem = layer;
            fgItem.opacity = 1.0f;
            fgItem.blendMode = core::BlendMode::Normal;

            auto fgDrawRes = prepareGeneralLayerDraw(fgItem,
                                                     safeW,
                                                     safeH,
                                                     offscreenYuvPipeline.get(),
                                                     offscreenRgbaPipeline.get(),
                                                     batch,
                                                     ioSlotIdx,
                                                     outSubPasses,
                                                     outTransientTextures,
                                                     nestingDepth);
            if (!fgDrawRes) {
                return core::Err(fgDrawRes.error().code, fgDrawRes.error().message);
            }
            if (!fgDrawRes->has_value()) {
                continue;
            }

            outSubPasses.push_back(std::move(activeAccumPass));

            auto fgTexRes =
                pool.acquire(safeW, safeH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!fgTexRes) {
                return core::Err(fgTexRes.error().code, fgTexRes.error().message);
            }
            auto fgRtRes = createTransientSubRt(fgTexRes->get());
            if (!fgRtRes) {
                return core::Err(fgRtRes.error().code, fgRtRes.error().message);
            }

            RecordedSubPass fgPass;
            fgPass.rt = fgRtRes.value();
            fgPass.clearColor = QColor(0, 0, 0, 0);
            fgPass.viewW = targetWf;
            fgPass.viewH = targetHf;
            fgPass.draws.push_back(**fgDrawRes);
            outSubPasses.push_back(std::move(fgPass));

            QRhiTexture* fgTex = fgTexRes->get();
            outTransientTextures.push_back(std::move(fgTexRes.value()));

            auto nextAccumRes =
                pool.acquire(safeW, safeH, QRhiTexture::RGBA8, QRhiTexture::RenderTarget);
            if (!nextAccumRes) {
                return core::Err(nextAccumRes.error().code, nextAccumRes.error().message);
            }
            auto nextRtRes = createTransientSubRt(nextAccumRes->get());
            if (!nextRtRes) {
                return core::Err(nextRtRes.error().code, nextRtRes.error().message);
            }

            auto blendDrawRes = prepareBlendCompositeDraw(fgTex,
                                                          accumTex,
                                                          layer.blendMode,
                                                          /*isAdjustmentLayer=*/false,
                                                          clampedOpacity,
                                                          safeW,
                                                          safeH,
                                                          batch,
                                                          ioSlotIdx);
            if (!blendDrawRes) {
                return core::Err(blendDrawRes.error().code, blendDrawRes.error().message);
            }

            accumTex = nextAccumRes->get();
            outTransientTextures.push_back(std::move(nextAccumRes.value()));

            activeAccumPass = RecordedSubPass{};
            activeAccumPass.rt = nextRtRes.value();
            activeAccumPass.clearColor = QColor(0, 0, 0, 0);
            activeAccumPass.viewW = targetWf;
            activeAccumPass.viewH = targetHf;
            activeAccumPass.draws.push_back(blendDrawRes.value());
        }

        outSubPasses.push_back(std::move(activeAccumPass));
        return accumTex;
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
    QRhiGraphicsPipeline* mainRgbaReplacePipe =
        targetUsesExternalPipes ? impl_->externalRgbaReplacePipeline.get()
                                : impl_->offscreenRgbaReplacePipeline.get();

    std::vector<Impl::RecordedSubPass> subPasses;
    std::vector<Impl::PreparedDraw> mainDraws;
    std::size_t slotIdx = 0;
    impl_->beautySlotCursor = 0;
    impl_->relightSlotCursor = 0;

    if (!needsBackdropAccumulation(desc.layers)) {
        // Fast-path: `BlendMode::Normal` with no Adjustment Layers skips backdrop copy completely!
        mainDraws.reserve(desc.layers.size());
        for (const LayerRenderItem& layer : desc.layers) {
            auto drawRes = impl_->prepareGeneralLayerDraw(layer,
                                                          desc.targetWidth,
                                                          desc.targetHeight,
                                                          mainYuvPipe,
                                                          mainRgbaPipe,
                                                          batch,
                                                          slotIdx,
                                                          subPasses,
                                                          outTransientTextures,
                                                          0);
            if (!drawRes) {
                batch->release();
                return core::Err(drawRes.error().code, drawRes.error().message);
            }
            if (drawRes->has_value()) {
                mainDraws.push_back(**drawRes);
            }
        }
    } else {
        auto accumTexRes = impl_->recordLayersToOffscreenTexture(desc.layers,
                                                                 desc.targetWidth,
                                                                 desc.targetHeight,
                                                                 desc.clearColor,
                                                                 batch,
                                                                 slotIdx,
                                                                 subPasses,
                                                                 outTransientTextures,
                                                                 0);
        if (!accumTexRes) {
            batch->release();
            return core::Err(accumTexRes.error().code, accumTexRes.error().message);
        }
        auto copyDrawRes = impl_->prepareFullScreenTextureDraw(accumTexRes.value(),
                                                               desc.targetWidth,
                                                               desc.targetHeight,
                                                               1.0f,
                                                               mainRgbaReplacePipe,
                                                               batch,
                                                               slotIdx);
        if (!copyDrawRes) {
            batch->release();
            return core::Err(copyDrawRes.error().code, copyDrawRes.error().message);
        }
        mainDraws.push_back(copyDrawRes.value());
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

    // Execute any offscreen nested / filter / grade / transition / blend sub-passes sequentially
    // BEFORE `target` pass. The very first `beginPass` consumes `batch` so all uploads complete!
    QRhiResourceUpdateBatch* pendingBatch = batch;
    for (const Impl::RecordedSubPass& sp : subPasses) {
        cb->beginPass(sp.rt, sp.clearColor, {1.0f, 0}, pendingBatch);
        pendingBatch = nullptr;
        if (!sp.draws.empty()) {
            executeDrawList(sp.draws, sp.viewW, sp.viewH);
        }
        cb->endPass();
    }

    const QColor qClear = toQColor(desc.clearColor);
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
    if (rhi->isDeviceLost()) {
        impl_->releaseGpuResources();
        return core::Err(core::ErrorCode::InvalidState, "Graphics device was lost");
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
    const QRhi::FrameOpResult beginRes = rhi->beginOffscreenFrame(&cb);
    if (beginRes == QRhi::FrameOpDeviceLost) {
        impl_->releaseGpuResources();
        return core::Err(core::ErrorCode::InvalidState, "Graphics device was lost");
    }
    if (beginRes != QRhi::FrameOpSuccess || cb == nullptr) {
        return core::Err(core::ErrorCode::InvalidState, "QRhi::beginOffscreenFrame failed");
    }

    std::vector<PooledTexture> transientPlanes;
    const auto passRes = recordCompositePass(
        cb, rt.get(), impl_->offscreenPassDesc.get(), desc, transientPlanes);
    if (!passRes) {
        (void)rhi->endOffscreenFrame();
        return core::Err(passRes.error().code, passRes.error().message);
    }

    const QRhi::FrameOpResult endRes = rhi->endOffscreenFrame();
    if (endRes == QRhi::FrameOpDeviceLost) {
        impl_->releaseGpuResources();
        return core::Err(core::ErrorCode::InvalidState, "Graphics device was lost");
    }
    if (endRes != QRhi::FrameOpSuccess) {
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
    impl_->beautySlotCursor = 0;
    impl_->relightSlotCursor = 0;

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
        auto leftTexRes = impl_->recordLayersToOffscreenTexture(dualDesc.leftFrame->layers,
                                                                dualDesc.leftFrame->targetWidth,
                                                                dualDesc.leftFrame->targetHeight,
                                                                dualDesc.leftFrame->clearColor,
                                                                batch,
                                                                slotIdx,
                                                                subPasses,
                                                                outTransientTextures,
                                                                0);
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
        auto rightTexRes = impl_->recordLayersToOffscreenTexture(dualDesc.rightFrame->layers,
                                                                 dualDesc.rightFrame->targetWidth,
                                                                 dualDesc.rightFrame->targetHeight,
                                                                 dualDesc.rightFrame->clearColor,
                                                                 batch,
                                                                 slotIdx,
                                                                 subPasses,
                                                                 outTransientTextures,
                                                                 0);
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

    const QColor qClear = toQColor(dualDesc.clearColor);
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
