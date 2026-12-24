#pragma once

#include <cutpro/core/math/curve_spline.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace cutpro::core {

struct BasicColorControls {
    float exposure = 0.0f;
    float contrast = 1.0f;
    float highlights = 0.0f;
    float shadows = 0.0f;
    float whites = 0.0f;
    float blacks = 0.0f;
    float temperature = 0.0f;
    float tint = 0.0f;
    float vibrance = 0.0f;
    float saturation = 1.0f;

    [[nodiscard]] friend bool operator==(const BasicColorControls&,
                                         const BasicColorControls&) noexcept = default;
};

struct ColorWheels {
    // { R, G, B, MasterLuma } zero-centered offsets
    Vec4 lift{0.0f, 0.0f, 0.0f, 0.0f};
    Vec4 gamma{0.0f, 0.0f, 0.0f, 0.0f};
    Vec4 gain{0.0f, 0.0f, 0.0f, 0.0f};
    Vec4 offset{0.0f, 0.0f, 0.0f, 0.0f};
    float lumaMix = 1.0f;

    [[nodiscard]] friend bool operator==(const ColorWheels&,
                                         const ColorWheels&) noexcept = default;
};

struct ColorCurves {
    CurveSpline masterRgb = CurveSpline::identity();
    CurveSpline red = CurveSpline::identity();
    CurveSpline green = CurveSpline::identity();
    CurveSpline blue = CurveSpline::identity();
    CurveSpline hueVsSat = CurveSpline::flat(0.5f);
    CurveSpline hueVsHue = CurveSpline::flat(0.5f);
    CurveSpline hueVsLuma = CurveSpline::flat(0.5f);
    CurveSpline lumaVsSat = CurveSpline::flat(0.5f);

    [[nodiscard]] friend bool operator==(const ColorCurves&,
                                         const ColorCurves&) noexcept = default;
};

struct LutReference {
    bool enabled = false;
    std::filesystem::path lutPath;
    AnimatableProperty<float> intensity{1.0f};

    [[nodiscard]] friend bool operator==(const LutReference&,
                                         const LutReference&) noexcept = default;
};

// Standard HSL Secondary colour ranges, in hue order (stored and uploaded in this order)
enum class HslColorRange : std::uint8_t {
    Red = 0,
    Orange = 1,
    Yellow = 2,
    Green = 3,
    Cyan = 4,
    Blue = 5,
    Purple = 6,
    Magenta = 7,
};

inline constexpr std::size_t kHslColorRangeCount = 8U;

// Zero-centered shifts, each `[-1, +1]`:
// - `hueShift`:        +/-1 turns the hue by +/-30 degrees
// - `saturationShift`: -1 removes all colour, +1 doubles the saturation
// - `lightnessShift`:  +/-1 moves the lightness half way to white / black
struct HslRangeAdjustment {
    float hueShift = 0.0f;
    float saturationShift = 0.0f;
    float lightnessShift = 0.0f;

    [[nodiscard]] friend bool operator==(const HslRangeAdjustment&,
                                         const HslRangeAdjustment&) noexcept = default;
};

struct HslSecondary {
    std::array<HslRangeAdjustment, kHslColorRangeCount> ranges{};

    [[nodiscard]] HslRangeAdjustment& operator[](HslColorRange r) noexcept {
        return ranges[static_cast<std::size_t>(r)];
    }
    [[nodiscard]] const HslRangeAdjustment& operator[](HslColorRange r) const noexcept {
        return ranges[static_cast<std::size_t>(r)];
    }

    [[nodiscard]] friend bool operator==(const HslSecondary&,
                                         const HslSecondary&) noexcept = default;
};

struct ColorGrade {
    bool enabled = true;
    BasicColorControls basic;
    ColorWheels wheels;
    ColorCurves curves;
    LutReference lut;
    HslSecondary hslSecondary;
    float sharpen = 0.0f; // Unsharp mask amount `[0, 1]`

    [[nodiscard]] friend bool operator==(const ColorGrade&, const ColorGrade&) noexcept = default;
};

} // namespace cutpro::core
