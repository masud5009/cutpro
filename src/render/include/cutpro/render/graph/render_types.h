#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/model/time_remap.h>
#include <cutpro/core/model/transform.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/media/decode/video_frame.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cutpro::render {

enum class PreviewScale : std::uint8_t {
    Full = 0,    // 1.0x sequence resolution
    Half = 1,    // 0.5x sequence resolution
    Quarter = 2, // 0.25x sequence resolution
};

[[nodiscard]] constexpr double previewScaleFactor(PreviewScale scale) noexcept {
    switch (scale) {
        case PreviewScale::Half:
            return 0.5;
        case PreviewScale::Quarter:
            return 0.25;
        case PreviewScale::Full:
        default:
            return 1.0;
    }
}

// Computes positive, even output target dimensions for `scale` without distorting normalized transforms.
[[nodiscard]] inline std::pair<std::uint32_t, std::uint32_t> computePreviewTargetSize(
    std::uint32_t sequenceWidth,
    std::uint32_t sequenceHeight,
    PreviewScale scale) noexcept {
    if (sequenceWidth == 0 || sequenceHeight == 0) {
        return {0, 0};
    }
    const double f = previewScaleFactor(scale);
    auto toEvenAtLeast2 = [](double v) noexcept -> std::uint32_t {
        const auto r = static_cast<std::int64_t>(std::llround(v));
        const std::int64_t even = (r + 1) & ~std::int64_t{1};
        return static_cast<std::uint32_t>(std::max<std::int64_t>(2, even));
    };
    if (scale == PreviewScale::Full) {
        return {
            std::max<std::uint32_t>(2U, sequenceWidth),
            std::max<std::uint32_t>(2U, sequenceHeight),
        };
    }
    return {
        toEvenAtLeast2(static_cast<double>(sequenceWidth) * f),
        toEvenAtLeast2(static_cast<double>(sequenceHeight) * f),
    };
}

enum class SpatialFitMode : std::uint8_t {
    Fit = 0,            // Letterbox / pillarbox preserving aspect ratio inside canvas
    Fill = 1,           // Aspect-preserving fill cropping overflow
    Stretch = 2,        // Fill exact canvas bounds (default for full-frame SolidColor layers)
    NaturalOverlay = 3, // Pixel-accurate overlay quad scaled relative to `referenceCanvasHeight` (Text & Stickers)
};

// Immutable premultiplied `RGBA8` (`Format_RGBA8888_Premultiplied`) image payload used for
// rasterized rich-text titles and static/animated stickers.
struct RgbaImageFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t strideBytes = 0;
    float referenceCanvasWidth = 1920.0f;
    float referenceCanvasHeight = 1080.0f;
    std::vector<std::uint8_t> premulRgbaPixels;

    [[nodiscard]] std::size_t byteSize() const noexcept { return premulRgbaPixels.size(); }
};

struct EvaluatedTransform2D {
    core::Vec2 position{0.0f, 0.0f};
    core::Vec2 scale{1.0f, 1.0f};
    float rotationDegrees = 0.0f;
    float rotateXDegrees = 0.0f;
    float rotateYDegrees = 0.0f;
    float perspectiveStrength = 1.0f;
    float zDepthOffset = 0.0f;
    core::Vec2 anchor{0.5f, 0.5f};
    bool flipHorizontal = false;
    bool flipVertical = false;
    float cropLeft = 0.0f;
    float cropTop = 0.0f;
    float cropRight = 0.0f;
    float cropBottom = 0.0f;

    [[nodiscard]] static EvaluatedTransform2D evaluateAt(
        const core::Transform2D& t,
        const core::RationalTime& clipLocalTime) {
        EvaluatedTransform2D out;
        out.position = t.evaluatePosition(clipLocalTime);
        out.scale = t.evaluateScale(clipLocalTime);
        out.rotationDegrees = t.rotationDegrees.evaluate(clipLocalTime);
        out.rotateXDegrees = std::clamp(t.rotateXDegrees.evaluate(clipLocalTime), -85.0f, 85.0f);
        out.rotateYDegrees = std::clamp(t.rotateYDegrees.evaluate(clipLocalTime), -85.0f, 85.0f);
        out.perspectiveStrength = std::clamp(t.perspectiveStrength, 0.15f, 2.5f);
        out.zDepthOffset = std::clamp(t.zDepthOffset.evaluate(clipLocalTime), -1.5f, 1.5f);
        out.anchor = t.anchor.evaluate(clipLocalTime);
        out.flipHorizontal = t.flipHorizontal;
        out.flipVertical = t.flipVertical;
        out.cropLeft = std::clamp(t.crop.left.evaluate(clipLocalTime), 0.0f, 1.0f);
        out.cropTop = std::clamp(t.crop.top.evaluate(clipLocalTime), 0.0f, 1.0f);
        out.cropRight = std::clamp(t.crop.right.evaluate(clipLocalTime), 0.0f, 1.0f);
        out.cropBottom = std::clamp(t.crop.bottom.evaluate(clipLocalTime), 0.0f, 1.0f);
        return out;
    }
};

struct R8MattePlane;

struct FilterRenderParams {
    core::FilterLookParams look{};
    float intensity = 1.0f; // [0.0 .. 1.0]; 0.0 is exact identity
    std::shared_ptr<const R8MattePlane> effectMask;
};

struct ChromaKeyRenderParams {
    core::ChromaKeySettings settings{};
    std::shared_ptr<const R8MattePlane> effectMask;
};

struct MotionBlurRenderParams {
    core::MotionBlurSettings settings{};
    core::MotionBlurVelocity2D velocity{};
    std::shared_ptr<const R8MattePlane> effectMask;
};

struct VideoFxPassParams {
    core::VideoFxShaderPass shaderPass = core::VideoFxShaderPass::Stylize;
    int shaderMode = 0;
    float intensity = 0.0f;
    float speed = 1.0f;
    float paramA = 0.50f;
    float paramB = 0.50f;
    core::ColorRGBA tintColor{1.0f, 1.0f, 1.0f, 1.0f};
    float timeSeconds = 0.0f;
    std::shared_ptr<const R8MattePlane> effectMask;
};

struct SubframeBlendParams {
    std::shared_ptr<const media::VideoFrame> nextVideoFrame;
    float alpha01 = 0.0f;
    core::FrameBlendMode mode = core::FrameBlendMode::FrameBlend;
};

// Flicker and noise clean-up of a video frame. The frames around it are only there when noise is
// taken out, and only where the media has them.
struct VideoCleanupRenderParams {
    float noiseReduction = 0.0f; // [0 .. 1]
    std::shared_ptr<const media::VideoFrame> previousFrame;
    std::shared_ptr<const media::VideoFrame> nextFrame;
    core::FlickerGains gains{};
    core::FlickerGains previousGains{};
    core::FlickerGains nextGains{};
};

struct BeautyRenderParams {
    core::FaceRetouch face{};
    float darkCircles = 0.0f;
    float noseSize = 0.0f;
    core::VideoMakeupSettings makeup{};
    core::BodyRetouch body{};
    bool bodyEnabled = false;
    std::vector<core::EvaluatedVideoFace> faces; // Up to `kMaxGpuFaces` (4) active faces
};

struct RelightRenderParams {
    core::Vec2 position{0.50f, 0.30f};
    float strength = 0.0f;
    core::ColorRGBA color{1.0f, 0.94f, 0.85f, 1.0f};
    float size = 0.45f;
    float softness = 0.65f;
    float ambient = 0.65f;
    float subjectBoost = 0.70f;
    std::vector<core::EvaluatedVideoFace> faces; // Optional face dome normals (up to 4)
};

// Pre-packed 2D strip atlas (`width = N * N`, `height = N`) representing a `.cube` 3D LUT
// (`x = ib * N + ir`, `y = ig`) in both `RGBA16F` and `RGBA8` layouts.
struct PackedCubeLut2D {
    std::string cacheKey;
    std::uint32_t lutSize = 0;
    std::uint32_t atlasWidth = 0;
    std::uint32_t atlasHeight = 0;
    core::Vec3 domainMin{0.0f, 0.0f, 0.0f};
    core::Vec3 domainMax{1.0f, 1.0f, 1.0f};
    std::vector<std::uint16_t> rgba16fHalfWords;
    std::vector<std::uint8_t> rgba8Pixels;

    [[nodiscard]] std::size_t byteSize() const noexcept {
        return rgba16fHalfWords.size() * sizeof(std::uint16_t) + rgba8Pixels.size();
    }
};

struct ColorGradeRenderParams {
    core::ColorGrade grade{};
    core::BakedColorCurveLut bakedCurves{};
    std::shared_ptr<const PackedCubeLut2D> packedLut3D;
    float evaluatedLutIntensity = 0.0f;
};

// Single-channel 8-bit grayscale (`R8`, `1 byte/px`) alpha matte payload for GPU compositing.
// Supports either owned `r8Pixels` (for standalone render tests) or zero-copy aliasing of an
// immutable `ai::AlphaMatteFrame` via `externalData` + `ownerKeepAlive`.
struct R8MattePlane {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t strideBytes = 0;
    std::vector<std::uint8_t> r8Pixels;
    const std::uint8_t* externalData = nullptr;
    std::size_t externalByteSize = 0;
    std::shared_ptr<const void> ownerKeepAlive;

    [[nodiscard]] const std::uint8_t* data() const noexcept {
        return (externalData != nullptr) ? externalData : r8Pixels.data();
    }

    [[nodiscard]] std::size_t byteSize() const noexcept {
        return (externalData != nullptr) ? externalByteSize : r8Pixels.size();
    }
};

struct MatteRenderParams {
    float feather = 0.0f;    // [0.0 .. 1.0] soft edge transition
    float edgeExpand = 0.0f; // [-1.0 .. +1.0] negative = choke, positive = expand
    bool invert = false;
};

struct TransitionSubPass;
struct RenderFrameDescriptor;

inline constexpr int kMaxRenderNestingDepth = 8;

struct LayerRenderItem {
    std::shared_ptr<const media::VideoFrame> videoFrame;
    std::shared_ptr<const RgbaImageFrame> rgbaFrame;
    std::optional<core::ColorRGBA> solidColor;
    // Optional single-channel `R8` AI background-removal alpha matte bound to `nv12_layer.frag`.
    std::shared_ptr<const R8MattePlane> alphaMatte;
    std::optional<MatteRenderParams> matteParams;
    // Optional pre-combined single-channel `R8` user mask (`Clip::masks`: Rect/Ellipse/BezierPath
    // with per-mask expansion, feather, invert, opacity, and Add/Subtract/Intersect Boolean ops).
    std::shared_ptr<const R8MattePlane> userMask;
    // When non-null, this item represents a GPU transition blending `outgoingLayers` -> `incomingLayers`.
    std::shared_ptr<TransitionSubPass> transitionPass;
    // When non-null, this item renders an isolated child `SequenceSnapshot` offscreen (`RGBA8`,
    // transparent clear) before applying this parent clip's `Transform2D`, `Crop`, `Filter`,
    // `ColorGrade`, `opacity`, and `BlendMode`.
    std::shared_ptr<RenderFrameDescriptor> nestedSequencePass;
    // When true, snapshots the accumulated lower tracks (`V1..Vk-1`), evaluates `filter` and/or
    // `colorGrade` on that snapshot, and composites the result back onto the backdrop without
    // leaking to parent sequences or affecting higher tracks (`Vk+1..Vn`).
    bool isAdjustmentLayer = false;
    // When true, renders this layer scaled-to-fill into a 1/4-resolution pooled target and runs a
    // 2-pass separable Gaussian blur + subtle darken behind letterboxed/pillarboxed canvas media.
    bool isBlurBackdrop = false;
    float blurBackdropStrength = 0.65f;
    float blurBackdropDarken = 0.12f;
    bool edgeMirrorPadding = false;
    float mirrorZoomRatio = 1.0f;
    std::optional<core::EvaluatedInputColor> inputColor;
    std::optional<SubframeBlendParams> subframeBlend;
    std::optional<VideoCleanupRenderParams> cleanup;
    std::optional<BeautyRenderParams> beauty;
    std::optional<RelightRenderParams> relight;
    std::optional<ChromaKeyRenderParams> chromaKey;
    std::optional<FilterRenderParams> filter;
    std::optional<ColorGradeRenderParams> colorGrade;
    std::vector<VideoFxPassParams> videoFxPasses;
    std::optional<MotionBlurRenderParams> motionBlur;
    EvaluatedTransform2D transform{};
    SpatialFitMode fitMode = SpatialFitMode::Fit;
    float opacity = 1.0f;
    int sourceRotationDegrees = 0;
    core::BlendMode blendMode = core::BlendMode::Normal;
};

struct TransitionSubPass {
    std::vector<LayerRenderItem> outgoingLayers;
    std::vector<LayerRenderItem> incomingLayers;
    int shaderMode = 0;     // 0..21 `transition.frag`, 22..32 `transition_advanced.frag`
    float progress01 = 0.0f; // [0.0 .. 1.0]
    float softness = 0.06f;
    float blurRadius = 0.035f;
    float zoomFactor = 1.6f;
    float directionAngleDegrees = 0.0f; // 0 = right, 90 = down
    core::ColorRGBA colorTint{1.0f, 1.0f, 1.0f, 0.0f}; // `a` = strength
    // Shape reveals and doors run backwards (incoming closes in); luma wipes invert the matte.
    bool invert = false;
    std::shared_ptr<const R8MattePlane> lumaMatte; // Null = linear left-to-right gradient
};

struct RenderFrameDescriptor {
    std::uint32_t targetWidth = 1920;
    std::uint32_t targetHeight = 1080;
    core::ColorRGBA clearColor{0.0f, 0.0f, 0.0f, 1.0f};
    core::ColorSpace outputColorSpace = core::ColorSpace::bt709Limited();
    std::vector<LayerRenderItem> layers; // Bottom-to-top compositing order
};

// Side-by-side (`leftFrame | rightFrame`) GPU Trim Monitor descriptor rendered on the exact same
// `QRhi*` device and `TexturePool` during interactive Ripple / Roll / Slip / Slide drags.
struct DualRenderFrameDescriptor {
    std::uint32_t targetWidth = 1280;
    std::uint32_t targetHeight = 360;
    core::ColorRGBA clearColor{0.03f, 0.033f, 0.042f, 1.0f};
    std::shared_ptr<const RenderFrameDescriptor> leftFrame;  // Nullable when at sequence START
    std::shared_ptr<const RenderFrameDescriptor> rightFrame; // Nullable when at sequence END
};

} // namespace cutpro::render
