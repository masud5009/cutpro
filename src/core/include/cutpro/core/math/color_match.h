#pragma once

#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace cutpro::core {

// Downscaled straight-alpha RGB frame (`0..1` per channel) used for off-thread colour analysis and
// lightweight preview thumbnails without ever holding full-resolution RGBA frames in memory.
struct ColorMatchFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<Vec3> rgb;      // `width * height` gamma-encoded RGB samples in `[0, 1]`
    std::vector<float> alpha;   // Empty when fully opaque, else `width * height` straight alpha `[0, 1]`

    [[nodiscard]] bool valid() const noexcept {
        const std::size_t n = static_cast<std::size_t>(width) * height;
        return width > 0U && height > 0U && rgb.size() == n &&
               (alpha.empty() || alpha.size() == n);
    }
};

struct ActiveContentRect {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool strippedBars = false;
};

// Detects letterbox (top/bottom) and pillarbox (left/right) black bars on `frame` and returns the
// active picture region so bars do not skew brightness, contrast, white balance, or saturation.
[[nodiscard]] ActiveContentRect detectActiveContentRect(const ColorMatchFrame& frame) noexcept;

struct ColorMatchZoneChroma {
    float redMinusBlue = 0.0f;
    float greenMinusMidRB = 0.0f;
    std::uint32_t sampleCount = 0;
};

struct ColorMatchStats {
    bool usable = false;
    std::uint32_t sampleCount = 0;
    std::uint32_t unclippedCount = 0;

    // Robust active-picture luma quantiles (`0..1`)
    float q05 = 0.0f;
    float q10 = 0.0f;
    float q20 = 0.0f;
    float q25 = 0.0f;
    float q50 = 0.5f;
    float q75 = 1.0f;
    float q80 = 1.0f;
    float q90 = 1.0f;
    float q95 = 1.0f;

    // 10%-trimmed opponent chroma on non-clipped samples
    ColorMatchZoneChroma globalChroma;
    ColorMatchZoneChroma shadowChroma;
    ColorMatchZoneChroma midtoneChroma;
    ColorMatchZoneChroma highlightChroma;

    // Robust chroma spread `sqrt((R-Y)^2 + (G-Y)^2 + (B-Y)^2)` on non-clipped midtones
    float chromaSpread = 0.0f;
    float lowSatChromaSpread = 0.0f;
    float highSatChromaSpread = 0.0f;

    // Detected natural skin-tone cluster statistics (`h in [8 deg, 48 deg]`)
    float skinShare = 0.0f;
    Vec3 meanSkinRgb{0.70f, 0.52f, 0.43f};
};

// Bounded sample set extracted across multiple frames of a clip or a reference picture.
// Retains at most `kMaxRetainedSamples` (`4096` pixels = 48 KB) so strength & option tweaks
// re-solve instantaneously without keeping video frames in RAM.
struct ColorMatchSampleSet {
    static constexpr std::size_t kMaxRetainedSamples = 4096U;

    bool usable = false;
    bool hadBlackBars = false;
    std::uint32_t framesUsed = 0;
    std::uint32_t totalValidPixels = 0;
    std::vector<Vec3> samples;
    ColorMatchStats stats;
};

[[nodiscard]] ColorMatchStats computeColorMatchStats(std::span<const Vec3> activeSamples) noexcept;

[[nodiscard]] ColorMatchSampleSet buildColorMatchSampleSet(
    std::span<const ColorMatchFrame> frames);

[[nodiscard]] inline ColorMatchSampleSet buildColorMatchSampleSet(const ColorMatchFrame& frame) {
    return buildColorMatchSampleSet(std::span<const ColorMatchFrame>(&frame, 1U));
}

// Evaluates `grade` (+ `optionalLut`) over every pixel of `frame`, returning a graded copy.
[[nodiscard]] ColorMatchFrame evaluateGradeOnColorMatchFrame(
    const ColorMatchFrame& frame,
    const ColorGrade& grade,
    const CubeLut* optionalLut = nullptr,
    const RationalTime& localTime = RationalTime{0, Rational{1, 1}});

struct ColorMatchOptions {
    float strength = 1.0f;          // `[0, 1]` (`0% .. 100%`)
    bool protectSkinTones = false;  // Counter-protects skin hue & saturation via editable Hue curves
    bool keepExistingExtras = true; // Preserves target clip's LUT, HSL Secondary, and Sharpen
};

struct ColorMatchResult {
    bool usable = false;
    ColorGrade grade;
};

// True when `existingGrade` already holds adjustments that applying Match Color will change or replace.
[[nodiscard]] bool willColorMatchOverwriteExistingGrade(const ColorGrade& existingGrade,
                                                        bool keepExistingExtras) noexcept;

// Solves normal, editable `ColorGrade` controls (`BasicColorControls`, `ColorWheels`, `ColorCurves`)
// matching `targetUngraded` to `reference` without any baked LUT or AI model.
[[nodiscard]] ColorMatchResult solveColorMatchGrade(
    const ColorMatchSampleSet& reference,
    const ColorMatchSampleSet& targetUngraded,
    const ColorGrade& existingTargetGrade = {},
    const ColorMatchOptions& options = {},
    const CubeLut* existingTargetLut = nullptr,
    const RationalTime& localTime = RationalTime{0, Rational{1, 1}});

} // namespace cutpro::core
