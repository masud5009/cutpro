#pragma once

#include <cutpro/core/math/curve_spline.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>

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

struct ColorGrade {
    bool enabled = true;
    BasicColorControls basic;
    ColorWheels wheels;
    ColorCurves curves;
    LutReference lut;

    [[nodiscard]] friend bool operator==(const ColorGrade&, const ColorGrade&) noexcept = default;
};

} // namespace cutpro::core
