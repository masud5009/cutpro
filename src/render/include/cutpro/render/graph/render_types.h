#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transform.h>
#include <cutpro/media/decode/video_frame.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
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

struct FilterRenderParams {
    core::FilterLookParams look{};
    float intensity = 1.0f; // [0.0 .. 1.0]; 0.0 is exact identity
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

struct LayerRenderItem {
    std::shared_ptr<const media::VideoFrame> videoFrame;
    std::shared_ptr<const RgbaImageFrame> rgbaFrame;
    std::optional<core::ColorRGBA> solidColor;
    // Optional single-channel `R8` AI background-removal alpha matte bound to `nv12_layer.frag`.
    std::shared_ptr<const R8MattePlane> alphaMatte;
    std::optional<MatteRenderParams> matteParams;
    // When non-null, this item represents a GPU transition blending `outgoingLayers` -> `incomingLayers`.
    std::shared_ptr<TransitionSubPass> transitionPass;
    std::optional<FilterRenderParams> filter;
    EvaluatedTransform2D transform{};
    SpatialFitMode fitMode = SpatialFitMode::Fit;
    float opacity = 1.0f;
    int sourceRotationDegrees = 0;
    core::BlendMode blendMode = core::BlendMode::Normal; // Extension seam for Phase 4
};

struct TransitionSubPass {
    std::vector<LayerRenderItem> outgoingLayers;
    std::vector<LayerRenderItem> incomingLayers;
    int shaderMode = 0;     // 0..10 matching `transition.frag`
    float progress01 = 0.0f; // [0.0 .. 1.0]
    float softness = 0.06f;
    float blurRadius = 0.035f;
    float zoomFactor = 1.6f;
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
