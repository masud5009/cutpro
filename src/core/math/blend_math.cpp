#include <cutpro/core/math/blend_math.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace cutpro::core {

namespace {

constexpr std::array<BlendModeSpec, kTotalBlendModeCount> kBlendModeCatalog = {{
    // Normal
    {BlendMode::Normal, "normal", "Normal", "NORM", "Normal"},
    // Darken
    {BlendMode::Darken, "darken", "Darken", "DARKEN", "Darken"},
    {BlendMode::Multiply, "multiply", "Multiply", "MULTIPLY", "Darken"},
    {BlendMode::ColorBurn, "color_burn", "Color Burn", "C.BURN", "Darken"},
    {BlendMode::LinearBurn, "linear_burn", "Linear Burn", "L.BURN", "Darken"},
    {BlendMode::DarkerColor, "darker_color", "Darker Color", "DARKER", "Darken"},
    // Lighten
    {BlendMode::Lighten, "lighten", "Lighten", "LIGHTEN", "Lighten"},
    {BlendMode::Screen, "screen", "Screen", "SCREEN", "Lighten"},
    {BlendMode::ColorDodge, "color_dodge", "Color Dodge", "C.DODGE", "Lighten"},
    {BlendMode::LinearDodge, "add", "Linear Dodge (Add)", "ADD", "Lighten"},
    {BlendMode::LighterColor, "lighter_color", "Lighter Color", "LIGHTER", "Lighten"},
    // Contrast
    {BlendMode::Overlay, "overlay", "Overlay", "OVERLAY", "Contrast"},
    {BlendMode::SoftLight, "soft_light", "Soft Light", "SOFT", "Contrast"},
    {BlendMode::HardLight, "hard_light", "Hard Light", "HARD", "Contrast"},
    {BlendMode::VividLight, "vivid_light", "Vivid Light", "VIVID", "Contrast"},
    {BlendMode::LinearLight, "linear_light", "Linear Light", "L.LIGHT", "Contrast"},
    {BlendMode::PinLight, "pin_light", "Pin Light", "PIN", "Contrast"},
    {BlendMode::HardMix, "hard_mix", "Hard Mix", "H.MIX", "Contrast"},
    // Comparative
    {BlendMode::Difference, "difference", "Difference", "DIFF", "Comparative"},
    {BlendMode::Exclusion, "exclusion", "Exclusion", "EXCL", "Comparative"},
    {BlendMode::Subtract, "subtract", "Subtract", "SUB", "Comparative"},
    {BlendMode::Divide, "divide", "Divide", "DIV", "Comparative"},
    // Component (HSL Non-Separable)
    {BlendMode::Hue, "hue", "Hue", "HUE", "Component"},
    {BlendMode::Saturation, "saturation", "Saturation", "SAT", "Component"},
    {BlendMode::Color, "color", "Color", "COLOR", "Component"},
    {BlendMode::Luminosity, "luminosity", "Luminosity", "LUM", "Component"},
}};

[[nodiscard]] float clamp01(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0f;
    }
    return std::clamp(v, 0.0f, 1.0f);
}

[[nodiscard]] float sepColorBurn(float cb, float cs) noexcept {
    if (cb >= 1.0f - 1e-6f) {
        return 1.0f;
    }
    if (cs <= 1e-6f) {
        return 0.0f;
    }
    return 1.0f - std::min(1.0f, (1.0f - cb) / cs);
}

[[nodiscard]] float sepColorDodge(float cb, float cs) noexcept {
    if (cb <= 1e-6f) {
        return 0.0f;
    }
    if (cs >= 1.0f - 1e-6f) {
        return 1.0f;
    }
    return std::min(1.0f, cb / (1.0f - cs));
}

[[nodiscard]] float sepScreen(float cb, float cs) noexcept {
    return cb + cs - cb * cs;
}

[[nodiscard]] float sepHardLight(float cb, float cs) noexcept {
    if (cs <= 0.5f) {
        return 2.0f * cb * cs;
    }
    return sepScreen(cb, 2.0f * cs - 1.0f);
}

[[nodiscard]] float sepSoftLight(float cb, float cs) noexcept {
    if (cs <= 0.5f) {
        return cb - (1.0f - 2.0f * cs) * cb * (1.0f - cb);
    }
    const float d = (cb <= 0.25f) ? (((16.0f * cb - 12.0f) * cb + 4.0f) * cb)
                                  : std::sqrt(std::max(0.0f, cb));
    return cb + (2.0f * cs - 1.0f) * (d - cb);
}

[[nodiscard]] float sepVividLight(float cb, float cs) noexcept {
    if (cs <= 0.5f) {
        return sepColorBurn(cb, 2.0f * cs);
    }
    return sepColorDodge(cb, 2.0f * cs - 1.0f);
}

[[nodiscard]] float sepPinLight(float cb, float cs) noexcept {
    if (cs <= 0.5f) {
        return std::min(cb, 2.0f * cs);
    }
    return std::max(cb, 2.0f * cs - 1.0f);
}

[[nodiscard]] float sepDivide(float cb, float cs) noexcept {
    if (cb <= 1e-6f) {
        return 0.0f;
    }
    if (cs <= 1e-6f) {
        return 1.0f;
    }
    return std::min(1.0f, cb / cs);
}

// W3C Compositing & Blending Level 1 Section 10.2 non-separable helpers
[[nodiscard]] float pdfLum(Vec3 c) noexcept {
    return 0.30f * c.x + 0.59f * c.y + 0.11f * c.z;
}

[[nodiscard]] Vec3 pdfClipColor(Vec3 c) noexcept {
    const float l = pdfLum(c);
    const float n = std::min({c.x, c.y, c.z});
    const float x = std::max({c.x, c.y, c.z});

    if (n < 0.0f) {
        const float denom = std::max(1e-6f, l - n);
        c.x = l + ((c.x - l) * l) / denom;
        c.y = l + ((c.y - l) * l) / denom;
        c.z = l + ((c.z - l) * l) / denom;
    }
    if (x > 1.0f) {
        const float denom = std::max(1e-6f, x - l);
        c.x = l + ((c.x - l) * (1.0f - l)) / denom;
        c.y = l + ((c.y - l) * (1.0f - l)) / denom;
        c.z = l + ((c.z - l) * (1.0f - l)) / denom;
    }
    return Vec3{clamp01(c.x), clamp01(c.y), clamp01(c.z)};
}

[[nodiscard]] Vec3 pdfSetLum(Vec3 c, float targetLum) noexcept {
    const float d = targetLum - pdfLum(c);
    return pdfClipColor(Vec3{c.x + d, c.y + d, c.z + d});
}

[[nodiscard]] float pdfSat(Vec3 c) noexcept {
    return std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z});
}

[[nodiscard]] Vec3 pdfSetSat(Vec3 c, float s) noexcept {
    float vals[3] = {c.x, c.y, c.z};
    int idx[3] = {0, 1, 2};
    if (vals[idx[0]] > vals[idx[1]]) std::swap(idx[0], idx[1]);
    if (vals[idx[1]] > vals[idx[2]]) std::swap(idx[1], idx[2]);
    if (vals[idx[0]] > vals[idx[1]]) std::swap(idx[0], idx[1]);

    const float cMin = vals[idx[0]];
    const float cMid = vals[idx[1]];
    const float cMax = vals[idx[2]];

    float out[3] = {0.0f, 0.0f, 0.0f};
    if (cMax > cMin + 1e-6f) {
        out[idx[1]] = ((cMid - cMin) * s) / (cMax - cMin);
        out[idx[2]] = s;
    }
    out[idx[0]] = 0.0f;
    return Vec3{out[0], out[1], out[2]};
}

template <typename Fn>
[[nodiscard]] Vec3 applySeparable(Vec3 cs, Vec3 cb, Fn&& fn) noexcept {
    return Vec3{
        clamp01(fn(cb.x, cs.x)),
        clamp01(fn(cb.y, cs.y)),
        clamp01(fn(cb.z, cs.z)),
    };
}

} // namespace

std::span<const BlendModeSpec, kTotalBlendModeCount> allBlendModes() noexcept {
    return std::span<const BlendModeSpec, kTotalBlendModeCount>(kBlendModeCatalog);
}

const BlendModeSpec* findBlendModeSpec(BlendMode mode) noexcept {
    for (const auto& spec : kBlendModeCatalog) {
        if (spec.mode == mode) {
            return &spec;
        }
    }
    return &kBlendModeCatalog[0];
}

const BlendModeSpec* findBlendModeById(std::string_view id) noexcept {
    if (id == "linear_dodge") {
        id = "add";
    }
    for (const auto& spec : kBlendModeCatalog) {
        if (spec.id == id) {
            return &spec;
        }
    }
    return nullptr;
}

Vec3 evaluateBlendMode(BlendMode mode, Vec3 srcRgb, Vec3 dstRgb) noexcept {
    const Vec3 cs{clamp01(srcRgb.x), clamp01(srcRgb.y), clamp01(srcRgb.z)};
    const Vec3 cb{clamp01(dstRgb.x), clamp01(dstRgb.y), clamp01(dstRgb.z)};

    switch (mode) {
        case BlendMode::Normal:
            return cs;
        case BlendMode::Darken:
            return applySeparable(cs, cb, [](float b, float s) { return std::min(b, s); });
        case BlendMode::Multiply:
            return applySeparable(cs, cb, [](float b, float s) { return b * s; });
        case BlendMode::ColorBurn:
            return applySeparable(cs, cb, sepColorBurn);
        case BlendMode::LinearBurn:
            return applySeparable(cs, cb, [](float b, float s) { return std::max(0.0f, b + s - 1.0f); });
        case BlendMode::DarkerColor:
            return (pdfLum(cs) < pdfLum(cb)) ? cs : cb;
        case BlendMode::Lighten:
            return applySeparable(cs, cb, [](float b, float s) { return std::max(b, s); });
        case BlendMode::Screen:
            return applySeparable(cs, cb, sepScreen);
        case BlendMode::ColorDodge:
            return applySeparable(cs, cb, sepColorDodge);
        case BlendMode::Add: // & BlendMode::LinearDodge
            return applySeparable(cs, cb, [](float b, float s) { return std::min(1.0f, b + s); });
        case BlendMode::LighterColor:
            return (pdfLum(cs) > pdfLum(cb)) ? cs : cb;
        case BlendMode::Overlay:
            return applySeparable(cs, cb, [](float b, float s) { return sepHardLight(s, b); });
        case BlendMode::SoftLight:
            return applySeparable(cs, cb, sepSoftLight);
        case BlendMode::HardLight:
            return applySeparable(cs, cb, sepHardLight);
        case BlendMode::VividLight:
            return applySeparable(cs, cb, sepVividLight);
        case BlendMode::LinearLight:
            return applySeparable(cs, cb, [](float b, float s) {
                return std::clamp(b + 2.0f * s - 1.0f, 0.0f, 1.0f);
            });
        case BlendMode::PinLight:
            return applySeparable(cs, cb, sepPinLight);
        case BlendMode::HardMix:
            return applySeparable(cs, cb, [](float b, float s) {
                return (b + s >= 1.0f) ? 1.0f : 0.0f;
            });
        case BlendMode::Difference:
            return applySeparable(cs, cb, [](float b, float s) { return std::abs(b - s); });
        case BlendMode::Exclusion:
            return applySeparable(cs, cb, [](float b, float s) { return b + s - 2.0f * b * s; });
        case BlendMode::Subtract:
            return applySeparable(cs, cb, [](float b, float s) { return std::max(0.0f, b - s); });
        case BlendMode::Divide:
            return applySeparable(cs, cb, sepDivide);
        case BlendMode::Hue:
            return pdfSetLum(pdfSetSat(cs, pdfSat(cb)), pdfLum(cb));
        case BlendMode::Saturation:
            return pdfSetLum(pdfSetSat(cb, pdfSat(cs)), pdfLum(cb));
        case BlendMode::Color:
            return pdfSetLum(cs, pdfLum(cb));
        case BlendMode::Luminosity:
            return pdfSetLum(cb, pdfLum(cs));
    }
    return cs;
}

ColorRGBA compositePremultipliedBlend(BlendMode mode,
                                      ColorRGBA srcPremul,
                                      ColorRGBA dstPremul,
                                      float extraOpacity) noexcept {
    const float op = clamp01(extraOpacity);
    const float rawAs = clamp01(srcPremul.a);
    const float as = rawAs * op;
    const float ab = clamp01(dstPremul.a);

    if (as <= 1e-6f) {
        return ColorRGBA{
            clamp01(dstPremul.r),
            clamp01(dstPremul.g),
            clamp01(dstPremul.b),
            ab,
        };
    }

    const Vec3 cs = (rawAs > 1e-5f)
                        ? Vec3{clamp01(srcPremul.r / rawAs),
                               clamp01(srcPremul.g / rawAs),
                               clamp01(srcPremul.b / rawAs)}
                        : Vec3{0.0f, 0.0f, 0.0f};

    if (ab <= 1e-6f) {
        return ColorRGBA{cs.x * as, cs.y * as, cs.z * as, as};
    }

    const Vec3 cb{
        clamp01(dstPremul.r / ab),
        clamp01(dstPremul.g / ab),
        clamp01(dstPremul.b / ab),
    };

    const Vec3 blended = evaluateBlendMode(mode, cs, cb);
    const float wSrcOnly = (1.0f - ab) * as;
    const float wDstOnly = (1.0f - as) * ab;
    const float wBoth = as * ab;

    return ColorRGBA{
        clamp01(wSrcOnly * cs.x + wDstOnly * cb.x + wBoth * blended.x),
        clamp01(wSrcOnly * cs.y + wDstOnly * cb.y + wBoth * blended.y),
        clamp01(wSrcOnly * cs.z + wDstOnly * cb.z + wBoth * blended.z),
        clamp01(as + ab * (1.0f - as)),
    };
}

} // namespace cutpro::core
