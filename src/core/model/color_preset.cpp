#include <cutpro/core/model/color_preset.h>

#include <cutpro/core/model/color_grade_ops.h>

#include <algorithm>
#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] std::string_view trimAscii(std::string_view s) noexcept {
    constexpr std::string_view kSpace = " \t\r\n\v\f";
    const auto b = s.find_first_not_of(kSpace);
    return b == std::string_view::npos ? std::string_view{} : s.substr(b, s.find_last_not_of(kSpace) - b + 1);
}

void clampCurve(CurveSpline& curve) {
    std::vector<Vec2> points = curve.points();
    for (Vec2& p : points) {
        p.x = std::clamp(p.x, 0.0f, 1.0f);
        p.y = std::clamp(p.y, 0.0f, 1.0f);
    }
    curve.setPoints(std::move(points));
}

[[nodiscard]] std::vector<ColorPreset> makeBuiltIns() {
    std::vector<ColorPreset> out;
    const auto add = [&out](const char* id, const char* name) -> ColorGrade& {
        out.push_back(ColorPreset{id, name, {}});
        return out.back().grade;
    };
    {
        ColorGrade& g = add("clean_boost", "Clean Boost");
        g.basic.exposure = 0.12f;
        g.basic.contrast = 1.1f;
        g.basic.highlights = -0.2f;
        g.basic.shadows = 0.25f;
        g.basic.vibrance = 0.3f;
        g.sharpen = 0.2f;
    }
    {
        ColorGrade& g = add("warm_sunset", "Warm Sunset");
        g.basic.temperature = 0.32f;
        g.basic.tint = 0.06f;
        g.basic.highlights = -0.15f;
        g.basic.vibrance = 0.2f;
        g.wheels.gain = Vec4{0.06f, 0.01f, -0.07f, 0.0f};
        g.wheels.lift = Vec4{0.03f, 0.0f, 0.02f, 0.0f};
    }
    {
        ColorGrade& g = add("teal_and_orange", "Teal and Orange");
        g.basic.contrast = 1.12f;
        g.basic.vibrance = 0.15f;
        g.wheels.lift = Vec4{-0.10f, 0.03f, 0.07f, 0.0f};
        g.wheels.gain = Vec4{0.12f, 0.01f, -0.13f, 0.0f};
        g.hslSecondary[HslColorRange::Orange].saturationShift = 0.2f;
        g.hslSecondary[HslColorRange::Green].saturationShift = -0.35f;
    }
    {
        ColorGrade& g = add("soft_matte", "Soft Matte");
        g.basic.saturation = 0.82f;
        g.curves.masterRgb = CurveSpline{{{0.0f, 0.1f}, {0.25f, 0.29f}, {0.75f, 0.76f}, {1.0f, 0.93f}}};
        g.wheels.lift = Vec4{0.02f, 0.0f, 0.03f, 0.0f};
    }
    {
        ColorGrade& g = add("cool_night", "Cool Night");
        g.basic.exposure = -0.45f;
        g.basic.contrast = 1.15f;
        g.basic.temperature = -0.38f;
        g.basic.saturation = 0.85f;
        g.wheels.lift = Vec4{-0.03f, 0.0f, 0.08f, 0.0f};
    }
    {
        ColorGrade& g = add("rich_mono", "Rich Mono");
        g.basic.saturation = 0.0f;
        g.basic.contrast = 1.08f;
        g.curves.masterRgb = CurveSpline{{{0.0f, 0.0f}, {0.25f, 0.18f}, {0.75f, 0.82f}, {1.0f, 1.0f}}};
        g.sharpen = 0.25f;
    }
    return out;
}

} // namespace

const std::vector<ColorPreset>& ColorPresetCatalog::builtInPresets() {
    static const std::vector<ColorPreset> kPresets = makeBuiltIns();
    return kPresets;
}

const ColorPreset* ColorPresetCatalog::find(std::string_view id) noexcept {
    const auto& all = builtInPresets();
    const auto it = std::find_if(all.begin(), all.end(), [id](const ColorPreset& p) { return p.id == id; });
    return it != all.end() ? &*it : nullptr;
}

std::string makeColorPresetId(std::string_view name) {
    constexpr std::string_view kPrefix = "color_";
    constexpr std::size_t kMaxLength = 64;
    std::string out(kPrefix);
    for (const char ch : name) {
        if (out.size() >= kMaxLength) {
            break;
        }
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
        } else if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else if (out.back() != '_') {
            out.push_back('_');
        }
    }
    while (out.back() == '_') {
        out.pop_back();
    }
    return out.size() < kPrefix.size() ? std::string("color_preset") : out;
}

Result<ColorPreset> makeColorPreset(const ColorGrade& grade,
                                    std::string_view name,
                                    const RationalTime& localTime) {
    const std::string_view clean = trimAscii(name);
    if (clean.empty()) {
        return Err(ErrorCode::InvalidArgument, "Give the preset a name");
    }
    ColorPreset p;
    p.id = makeColorPresetId(clean);
    p.name = std::string(clean);
    p.grade = grade;
    p.grade.enabled = true;
    if (p.grade.lut.enabled && !p.grade.lut.lutPath.empty()) {
        p.grade.lut.intensity = AnimatableProperty<float>{grade.lut.intensity.evaluate(localTime)};
    } else {
        p.grade.lut = LutReference{};
    }
    if (isColorGradeIdentity(p.grade)) {
        return Err(ErrorCode::InvalidArgument, "This clip has no color changes to save");
    }
    return p;
}

ColorGrade clampColorGrade(ColorGrade g) {
    const auto limit = [](float& v, float lo, float hi) { v = std::clamp(v, lo, hi); };
    BasicColorControls& b = g.basic;
    limit(b.exposure, -4.0f, 4.0f);
    limit(b.contrast, 0.0f, 2.5f);
    limit(b.saturation, 0.0f, 2.5f);
    for (float* v : {&b.highlights, &b.shadows, &b.whites, &b.blacks, &b.temperature, &b.tint, &b.vibrance}) {
        limit(*v, -1.0f, 1.0f);
    }
    for (Vec4* w : {&g.wheels.lift, &g.wheels.gamma, &g.wheels.gain, &g.wheels.offset}) {
        for (float* v : {&w->x, &w->y, &w->z, &w->w}) {
            limit(*v, -0.75f, 0.75f);
        }
    }
    limit(g.wheels.lumaMix, 0.0f, 1.0f);
    ColorCurves& c = g.curves;
    for (CurveSpline* curve : {&c.masterRgb, &c.red, &c.green, &c.blue, &c.hueVsSat, &c.hueVsHue, &c.hueVsLuma, &c.lumaVsSat}) {
        clampCurve(*curve);
    }
    for (HslRangeAdjustment& a : g.hslSecondary.ranges) {
        for (float* v : {&a.hueShift, &a.saturationShift, &a.lightnessShift}) {
            limit(*v, -1.0f, 1.0f);
        }
    }
    limit(g.sharpen, 0.0f, 1.0f);
    // A preset has no timeline of its own
    g.lut.intensity = AnimatableProperty<float>{std::clamp(g.lut.intensity.staticValue(), 0.0f, 1.0f)};
    return g;
}

} // namespace cutpro::core
