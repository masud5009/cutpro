#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/time/rational_time.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace cutpro::core {

struct Clip;

struct ChromaKeySettings {
    bool enabled = false;
    ColorRGBA keyColor{0.0f, 0.85f, 0.10f, 1.0f}; // Default studio green (#00D91A)
    float similarity = 0.28f;                     // [0.0 .. 1.0] chroma key radius
    float smoothness = 0.10f;                     // [0.0 .. 1.0] alpha ramp softness
    float spillSuppression = 0.65f;               // [0.0 .. 1.0] green/blue fringe despill
    float feather = 0.08f;                        // [0.0 .. 1.0] spatial matte edge feather

    [[nodiscard]] friend bool operator==(const ChromaKeySettings&,
                                         const ChromaKeySettings&) noexcept = default;
};

struct MotionBlurSettings {
    bool enabled = false;
    float shutterAngleDegrees = 180.0f; // [0.0 .. 360.0] (180 deg = 0.5 frame exposure)
    int samples = 8;                    // [2 .. 16] multi-tap shutter samples

    [[nodiscard]] friend bool operator==(const MotionBlurSettings&,
                                         const MotionBlurSettings&) noexcept = default;
};

struct MotionBlurVelocity2D {
    Vec2 translationUv{0.0f, 0.0f}; // Shutter-integrated UV displacement
    Vec2 pivotUv{0.5f, 0.5f};       // Normalized canvas center of zoom/rotation
    float radialZoomDelta = 0.0f;   // Relative scale delta over shutter interval
    float rotationDeltaRad = 0.0f;  // Angular delta (radians) over shutter interval

    [[nodiscard]] bool hasNonZeroMotion(float uvEpsilon = 0.0006f) const noexcept {
        return (translationUv.x * translationUv.x + translationUv.y * translationUv.y) >
                   (uvEpsilon * uvEpsilon) ||
               std::abs(radialZoomDelta) > uvEpsilon || std::abs(rotationDeltaRad) > uvEpsilon;
    }
};

// Tracked cumulative 4-DOF camera motion sample indexed by source media timestamp (`sourcePts`),
// so splitting, trimming, slip-editing, or speed-ramping a stabilized clip stays 100% valid
// without re-tracking!
struct StabilizationSample {
    RationalTime sourcePts{0, Rational{30, 1}};
    Vec2 translationNorm{0.0f, 0.0f}; // Cumulative normalized [0..1]^2 camera displacement
    float scale = 1.0f;               // Cumulative camera zoom factor
    float rotationDegrees = 0.0f;     // Cumulative CW camera roll in degrees
    float confidence = 1.0f;

    [[nodiscard]] friend bool operator==(const StabilizationSample&,
                                         const StabilizationSample&) noexcept = default;
};

struct StabilizationSettings {
    bool enabled = false;
    float smoothness = 0.50f;    // [0.0 .. 1.0] Gaussian path smoothing strength
    float maxAutoCrop = 0.20f;   // [0.0 .. 0.35] max auto-zoom margin to hide black edges
    bool edgeMirrorPadding = false;
    std::uint64_t sourceFileSizeSnapshot = 0;
    std::int64_t sourceLastWriteTicksSnapshot = 0;
    std::vector<StabilizationSample> samples;

    [[nodiscard]] bool hasTrajectory() const noexcept { return samples.size() >= 2U; }

    [[nodiscard]] friend bool operator==(const StabilizationSettings&,
                                         const StabilizationSettings&) noexcept = default;
};

struct EvaluatedStabilizationTransform {
    bool active = false;
    Vec2 translationOffsetNorm{0.0f, 0.0f};
    float rotationOffsetDegrees = 0.0f;
    float scaleMultiplier = 1.0f; // Uniform non-breathing auto-zoom * inverse scale shake
    float mirrorUvOverscan = 1.0f; // > 1.0 when `edgeMirrorPadding` extends borders without zooming
    bool edgeMirrorPadding = false;
};

// Pure-C++20 VFX catalog & analytical solvers for Chroma Key, Motion Blur, and Video Stabilization.
class VfxEffectCatalog {
public:
    static constexpr std::string_view kChromaKeyDefinitionId = "cutpro.chroma_key";
    static constexpr std::string_view kMotionBlurDefinitionId = "cutpro.motion_blur";

    // ---- Chroma Key (`Clip::effects`) ----
    [[nodiscard]] static std::optional<ChromaKeySettings> evaluateChromaKey(
        const Clip& clip,
        const RationalTime& clipLocalTime);
    static void setOrUpdateChromaKey(Clip& clip, const ChromaKeySettings& settings);
    static bool removeChromaKey(Clip& clip);

    // Pure-CPU reference Chroma Key + Spill Suppression evaluator (returns premultiplied RGBA).
    [[nodiscard]] static ColorRGBA evaluateChromaKeyPixelCpu(const ColorRGBA& straightRgba,
                                                             const ChromaKeySettings& settings) noexcept;

    // ---- Motion Blur (`Clip::effects`) ----
    [[nodiscard]] static std::optional<MotionBlurSettings> evaluateMotionBlur(
        const Clip& clip,
        const RationalTime& clipLocalTime);
    static void setOrUpdateMotionBlur(Clip& clip, const MotionBlurSettings& settings);
    static bool removeMotionBlur(Clip& clip);

    // Computes shutter-integrated 2D screen-space velocity (translation + zoom + rotation) from
    // `clip.transform` keyframes (and any active camera motion) at `clipLocalTime`.
    [[nodiscard]] static MotionBlurVelocity2D computeClipMotionVelocity(
        const Clip& clip,
        const RationalTime& clipLocalTime,
        const Rational& sequenceFrameRate,
        float shutterAngleDegrees);

    // ---- Video Stabilization (`Clip::stabilization`) ----
    // Applies zero-phase Gaussian trajectory smoothing (`smoothness in [0..1]`) over the clip's
    // active source span and computes a constant non-breathing `autoZoom` scale factor that keeps
    // rotated/shifted frames inside the canvas without black borders.
    [[nodiscard]] static EvaluatedStabilizationTransform evaluateClipStabilization(
        const Clip& clip,
        const RationalTime& currentSourcePts,
        float canvasAspectWOverH = 16.0f / 9.0f);
};

} // namespace cutpro::core
