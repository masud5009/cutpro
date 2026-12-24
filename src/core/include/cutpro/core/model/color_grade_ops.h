#pragma once

#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace cutpro::core {

// Compact `width x 2` RGBA LUT packing all 8 `ColorCurves` splines:
// - Row 0 (`y = 0`): `(R = red(x), G = green(x), B = blue(x), A = masterRgb(x))`
// - Row 1 (`y = 1`): `(R = hueVsHue(h), G = hueVsSat(h), B = hueVsLuma(h), A = lumaVsSat(Y))`
struct BakedColorCurveLut {
    static constexpr std::size_t kDefaultWidth = 256U;
    static constexpr std::size_t kRows = 2U;

    std::size_t width = kDefaultWidth;
    bool primaryActive = false;
    bool secondaryActive = false;
    std::vector<float> rgbaFloatPixels;   // `width * 2 * 4` floats in `[0, 1]`
    std::vector<std::uint8_t> rgba8Pixels; // `width * 2 * 4` UNORM bytes `[0..255]`
};

[[nodiscard]] bool isBasicColorIdentity(const BasicColorControls& basic) noexcept;
[[nodiscard]] bool isColorWheelsIdentity(const ColorWheels& wheels) noexcept;
[[nodiscard]] bool isPrimaryCurvesIdentity(const ColorCurves& curves) noexcept;
[[nodiscard]] bool isSecondaryHueCurvesIdentity(const ColorCurves& curves) noexcept;
[[nodiscard]] bool isColorCurvesIdentity(const ColorCurves& curves) noexcept;
[[nodiscard]] bool isHslSecondaryIdentity(const HslSecondary& hsl) noexcept;
[[nodiscard]] bool isSharpenIdentity(float sharpen) noexcept;

// Returns true when `grade` has zero visual effect at `localTime` (either `enabled == false`
// or all Basic, Wheel, Curve, HSL, Sharpen, and 3D LUT parameters are at exact neutral defaults).
[[nodiscard]] bool isColorGradeIdentity(
    const ColorGrade& grade,
    const RationalTime& localTime = RationalTime{0, Rational{1, 1}}) noexcept;

// Returns true when `grade` contains any non-default Basic, Wheel, Curve, HSL, Sharpen, or LUT adjustment
// (ignoring `grade.enabled`, so UI knows whether a bypassed grade holds active edits).
[[nodiscard]] bool hasStoredColorGradeAdjustments(const ColorGrade& grade) noexcept;

// Bakes all 8 monotonic `CurveSpline` curves into a `width x 2` RGBA LUT for GPU upload.
[[nodiscard]] BakedColorCurveLut bakeColorGradeCurveLut(
    const ColorGrade& grade,
    std::size_t width = BakedColorCurveLut::kDefaultWidth);

// Bijective zero-luma-drift 2D Color Wheel puck (`dx, dy in [-1, +1]`, aligned with Vectorscope
// Cb/Cr chroma axes) <-> `Vec4{r, g, b, masterLuma}` conversion helpers.
[[nodiscard]] Vec4 wheelDiscToRgbOffset(float dx,
                                        float dy,
                                        float masterLuma = 0.0f,
                                        float maxStrength = 0.5f) noexcept;

[[nodiscard]] Vec2 rgbOffsetToWheelDisc(const Vec4& wheel,
                                        float maxStrength = 0.5f) noexcept;

// Lowercase id used by the project JSON (`"red"` .. `"magenta"`).
[[nodiscard]] std::string_view hslColorRangeId(HslColorRange range) noexcept;

// Share (`0..1`) of `range` at `hueDegrees`: `1` at the range centre, easing smoothly to `0` at the
// neighbouring centres. The eight weights always add up to `1`, so no hue is skipped or doubled.
[[nodiscard]] float hslColorRangeWeight(HslColorRange range, float hueDegrees) noexcept;

// HSL Secondary stage of `color_grade.frag`. Near-grey pixels have no reliable hue and fade out.
[[nodiscard]] Vec3 applyHslSecondary(Vec3 rgb, const HslSecondary& hsl) noexcept;

// Overshoot of `color_grade.frag`'s unsharp mask at `sharpen == 1`:
// `rgb += (luma(pixel) - luma(3x3 Gaussian)) * sharpen * kSharpenGain`.
inline constexpr float kSharpenGain = 2.0f;

// Exact CPU reference evaluator matching `color_grade.frag` stage-by-stage:
// Basic -> Lift/Gamma/Gain/Offset Wheels -> Master/RGB & Hue Curves -> HSL Secondary ->
// Vibrance/Saturation -> 3D LUT. Works on one pixel, so `ColorGrade::sharpen` (which needs the
// neighbouring pixels) is not included.
[[nodiscard]] Vec3 evaluateColorGradeCpu(
    Vec3 rgb,
    const ColorGrade& grade,
    const CubeLut* optionalLut = nullptr,
    const RationalTime& localTime = RationalTime{0, Rational{1, 1}});

} // namespace cutpro::core
