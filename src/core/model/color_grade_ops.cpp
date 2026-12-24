#include <cutpro/core/model/color_grade_ops.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace cutpro::core {

namespace {

constexpr float kEps = 1e-5f;
constexpr float kCurveEps = 1.5e-4f;

// Range centres in degrees; the ninth entry closes the circle back to Red
constexpr std::array<float, kHslColorRangeCount + 1U> kHslRangeCentersDeg{
    0.0f, 30.0f, 60.0f, 120.0f, 180.0f, 240.0f, 270.0f, 300.0f, 360.0f};

[[nodiscard]] float smoothstep(float e0, float e1, float x) noexcept {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] bool isVec4Zero(const Vec4& v) noexcept {
    return std::abs(v.x) <= kEps && std::abs(v.y) <= kEps && std::abs(v.z) <= kEps &&
           std::abs(v.w) <= kEps;
}

[[nodiscard]] bool isIdentityDiagonalSpline(const CurveSpline& spline) noexcept {
    const auto& pts = spline.points();
    if (pts.size() == 2U && std::abs(pts[0].x - 0.0f) <= kEps &&
        std::abs(pts[0].y - 0.0f) <= kEps && std::abs(pts[1].x - 1.0f) <= kEps &&
        std::abs(pts[1].y - 1.0f) <= kEps) {
        return true;
    }
    for (int i = 0; i <= 32; ++i) {
        const float x = static_cast<float>(i) / 32.0f;
        if (std::abs(spline.evaluate(x) - x) > kCurveEps) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool isFlatHalfSpline(const CurveSpline& spline) noexcept {
    const auto& pts = spline.points();
    if (pts.size() == 2U && std::abs(pts[0].y - 0.5f) <= kEps &&
        std::abs(pts[1].y - 0.5f) <= kEps) {
        return true;
    }
    for (int i = 0; i <= 32; ++i) {
        const float x = static_cast<float>(i) / 32.0f;
        if (std::abs(spline.evaluate(x) - 0.5f) > kCurveEps) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Vec3 rgbToHsv(Vec3 rgb) noexcept {
    const float maxC = std::max({rgb.x, rgb.y, rgb.z});
    const float minC = std::min({rgb.x, rgb.y, rgb.z});
    const float delta = maxC - minC;

    float h = 0.0f;
    if (delta > 1e-6f) {
        if (maxC == rgb.x) {
            h = (rgb.y - rgb.z) / delta;
            if (h < 0.0f) h += 6.0f;
        } else if (maxC == rgb.y) {
            h = ((rgb.z - rgb.x) / delta) + 2.0f;
        } else {
            h = ((rgb.x - rgb.y) / delta) + 4.0f;
        }
        h /= 6.0f;
    }
    const float s = (maxC > 1e-6f) ? (delta / maxC) : 0.0f;
    return Vec3{std::clamp(h, 0.0f, 1.0f), std::clamp(s, 0.0f, 1.0f), maxC};
}

[[nodiscard]] Vec3 hsvToRgb(Vec3 hsv) noexcept {
    float h = hsv.x - std::floor(hsv.x);
    const float s = std::clamp(hsv.y, 0.0f, 1.0f);
    const float v = std::max(0.0f, hsv.z);
    if (s <= 1e-6f) {
        return Vec3{v, v, v};
    }

    const float sector = h * 6.0f;
    const int i = static_cast<int>(std::floor(sector)) % 6;
    const float f = sector - std::floor(sector);
    const float p = v * (1.0f - s);
    const float q = v * (1.0f - s * f);
    const float t = v * (1.0f - s * (1.0f - f));

    switch (i) {
        case 0: return Vec3{v, t, p};
        case 1: return Vec3{q, v, p};
        case 2: return Vec3{p, v, t};
        case 3: return Vec3{p, q, v};
        case 4: return Vec3{t, p, v};
        default: return Vec3{v, p, q};
    }
}

} // namespace

bool isBasicColorIdentity(const BasicColorControls& b) noexcept {
    return std::abs(b.exposure) <= kEps && std::abs(b.contrast - 1.0f) <= kEps &&
           std::abs(b.highlights) <= kEps && std::abs(b.shadows) <= kEps &&
           std::abs(b.whites) <= kEps && std::abs(b.blacks) <= kEps &&
           std::abs(b.temperature) <= kEps && std::abs(b.tint) <= kEps &&
           std::abs(b.vibrance) <= kEps && std::abs(b.saturation - 1.0f) <= kEps;
}

bool isColorWheelsIdentity(const ColorWheels& w) noexcept {
    return isVec4Zero(w.lift) && isVec4Zero(w.gamma) && isVec4Zero(w.gain) &&
           isVec4Zero(w.offset);
}

bool isPrimaryCurvesIdentity(const ColorCurves& c) noexcept {
    return isIdentityDiagonalSpline(c.masterRgb) && isIdentityDiagonalSpline(c.red) &&
           isIdentityDiagonalSpline(c.green) && isIdentityDiagonalSpline(c.blue);
}

bool isSecondaryHueCurvesIdentity(const ColorCurves& c) noexcept {
    return isFlatHalfSpline(c.hueVsHue) && isFlatHalfSpline(c.hueVsSat) &&
           isFlatHalfSpline(c.hueVsLuma) && isFlatHalfSpline(c.lumaVsSat);
}

bool isColorCurvesIdentity(const ColorCurves& c) noexcept {
    return isPrimaryCurvesIdentity(c) && isSecondaryHueCurvesIdentity(c);
}

bool isHslSecondaryIdentity(const HslSecondary& hsl) noexcept {
    return std::all_of(hsl.ranges.begin(), hsl.ranges.end(), [](const HslRangeAdjustment& a) {
        return std::abs(a.hueShift) <= kEps && std::abs(a.saturationShift) <= kEps &&
               std::abs(a.lightnessShift) <= kEps;
    });
}

bool isSharpenIdentity(float sharpen) noexcept {
    return !(sharpen > kEps);
}

bool isColorGradeIdentity(const ColorGrade& grade, const RationalTime& localTime) noexcept {
    if (!grade.enabled) {
        return true;
    }
    const bool lutActive = grade.lut.enabled && !grade.lut.lutPath.empty() &&
                           grade.lut.intensity.evaluate(localTime) > kEps;
    if (lutActive) {
        return false;
    }
    return isBasicColorIdentity(grade.basic) && isColorWheelsIdentity(grade.wheels) &&
           isColorCurvesIdentity(grade.curves) && isHslSecondaryIdentity(grade.hslSecondary) &&
           isSharpenIdentity(grade.sharpen);
}

bool hasStoredColorGradeAdjustments(const ColorGrade& grade) noexcept {
    const bool hasLut = !grade.lut.lutPath.empty();
    return hasLut || !isBasicColorIdentity(grade.basic) || !isColorWheelsIdentity(grade.wheels) ||
           !isColorCurvesIdentity(grade.curves) || !isHslSecondaryIdentity(grade.hslSecondary) ||
           !isSharpenIdentity(grade.sharpen);
}

BakedColorCurveLut bakeColorGradeCurveLut(const ColorGrade& grade, std::size_t width) {
    const std::size_t safeWidth = std::max<std::size_t>(2U, width);
    BakedColorCurveLut out;
    out.width = safeWidth;
    out.primaryActive = !isPrimaryCurvesIdentity(grade.curves);
    out.secondaryActive = !isSecondaryHueCurvesIdentity(grade.curves);

    const auto master = grade.curves.masterRgb.bake1DLut(safeWidth, 0.0f, 1.0f);
    const auto rLut = grade.curves.red.bake1DLut(safeWidth, 0.0f, 1.0f);
    const auto gLut = grade.curves.green.bake1DLut(safeWidth, 0.0f, 1.0f);
    const auto bLut = grade.curves.blue.bake1DLut(safeWidth, 0.0f, 1.0f);

    const auto hHue = grade.curves.hueVsHue.bake1DLut(safeWidth, 0.0f, 1.0f);
    const auto hSat = grade.curves.hueVsSat.bake1DLut(safeWidth, 0.0f, 1.0f);
    const auto hLum = grade.curves.hueVsLuma.bake1DLut(safeWidth, 0.0f, 1.0f);
    const auto lSat = grade.curves.lumaVsSat.bake1DLut(safeWidth, 0.0f, 1.0f);

    out.rgbaFloatPixels.resize(safeWidth * BakedColorCurveLut::kRows * 4U, 0.0f);
    out.rgba8Pixels.resize(safeWidth * BakedColorCurveLut::kRows * 4U, 0U);

    auto toByte = [](float v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(
            std::clamp(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f), 0L, 255L));
    };

    // Row 0: `(R = red, G = green, B = blue, A = masterRgb)`
    for (std::size_t x = 0; x < safeWidth; ++x) {
        const std::size_t base0 = x * 4U;
        out.rgbaFloatPixels[base0 + 0] = rLut[x];
        out.rgbaFloatPixels[base0 + 1] = gLut[x];
        out.rgbaFloatPixels[base0 + 2] = bLut[x];
        out.rgbaFloatPixels[base0 + 3] = master[x];

        out.rgba8Pixels[base0 + 0] = toByte(rLut[x]);
        out.rgba8Pixels[base0 + 1] = toByte(gLut[x]);
        out.rgba8Pixels[base0 + 2] = toByte(bLut[x]);
        out.rgba8Pixels[base0 + 3] = toByte(master[x]);
    }

    // Row 1: `(R = hueVsHue, G = hueVsSat, B = hueVsLuma, A = lumaVsSat)`
    const std::size_t row1Offset = safeWidth * 4U;
    for (std::size_t x = 0; x < safeWidth; ++x) {
        const std::size_t base1 = row1Offset + x * 4U;
        out.rgbaFloatPixels[base1 + 0] = hHue[x];
        out.rgbaFloatPixels[base1 + 1] = hSat[x];
        out.rgbaFloatPixels[base1 + 2] = hLum[x];
        out.rgbaFloatPixels[base1 + 3] = lSat[x];

        out.rgba8Pixels[base1 + 0] = toByte(hHue[x]);
        out.rgba8Pixels[base1 + 1] = toByte(hSat[x]);
        out.rgba8Pixels[base1 + 2] = toByte(hLum[x]);
        out.rgba8Pixels[base1 + 3] = toByte(lSat[x]);
    }

    return out;
}

Vec4 wheelDiscToRgbOffset(float dx, float dy, float masterLuma, float maxStrength) noexcept {
    // Clamp `(dx, dy)` inside unit disk `dx^2 + dy^2 <= 1`
    const float lenSq = dx * dx + dy * dy;
    if (lenSq > 1.0f) {
        const float invLen = 1.0f / std::sqrt(lenSq);
        dx *= invLen;
        dy *= invLen;
    }
    const float s = std::max(0.01f, maxStrength);
    // Zero-mean opponent chroma basis aligned with Vectorscope `(Cb, Cr)`:
    // e_x = (-0.5, -0.5, +1.0) [Blue/Yellow], e_y = (+1.0, -0.5, -0.5) [Red/Cyan]
    const float dr = s * (-0.5f * dx + 1.0f * dy);
    const float dg = s * (-0.5f * dx - 0.5f * dy);
    const float db = s * (+1.0f * dx - 0.5f * dy);
    return Vec4{dr, dg, db, masterLuma};
}

Vec2 rgbOffsetToWheelDisc(const Vec4& wheel, float maxStrength) noexcept {
    const float s = std::max(0.01f, maxStrength);
    const float mean = (wheel.x + wheel.y + wheel.z) / 3.0f;
    const float mr = wheel.x - mean;
    const float mb = wheel.z - mean;

    float dx = (mb + 0.5f * mr) / (0.75f * s);
    float dy = (mr + 0.5f * mb) / (0.75f * s);
    const float lenSq = dx * dx + dy * dy;
    if (lenSq > 1.0f) {
        const float invLen = 1.0f / std::sqrt(lenSq);
        dx *= invLen;
        dy *= invLen;
    }
    return Vec2{dx, dy};
}

std::string_view hslColorRangeId(HslColorRange range) noexcept {
    switch (range) {
        case HslColorRange::Red: return "red";
        case HslColorRange::Orange: return "orange";
        case HslColorRange::Yellow: return "yellow";
        case HslColorRange::Green: return "green";
        case HslColorRange::Cyan: return "cyan";
        case HslColorRange::Blue: return "blue";
        case HslColorRange::Purple: return "purple";
        case HslColorRange::Magenta: return "magenta";
    }
    return "red";
}

float hslColorRangeWeight(HslColorRange range, float hueDegrees) noexcept {
    const float hue = hueDegrees - 360.0f * std::floor(hueDegrees / 360.0f);
    std::size_t lower = 0U;
    while (lower + 1U < kHslColorRangeCount && hue >= kHslRangeCentersDeg[lower + 1U]) {
        ++lower;
    }
    const float t = smoothstep(kHslRangeCentersDeg[lower], kHslRangeCentersDeg[lower + 1U], hue);
    const auto index = static_cast<std::size_t>(range);
    if (index == lower) {
        return 1.0f - t;
    }
    return index == (lower + 1U) % kHslColorRangeCount ? t : 0.0f;
}

Vec3 applyHslSecondary(Vec3 rgb, const HslSecondary& hsl) noexcept {
    const float maxC = std::max({rgb.x, rgb.y, rgb.z});
    const float minC = std::min({rgb.x, rgb.y, rgb.z});
    const float chroma = maxC - minC;
    const float gate = smoothstep(0.01f, 0.12f, chroma);
    if (gate <= 0.0f) {
        return rgb;
    }

    float hue = rgbToHsv(rgb).x;
    HslRangeAdjustment shift;
    for (std::size_t i = 0; i < kHslColorRangeCount; ++i) {
        const float w = gate * hslColorRangeWeight(static_cast<HslColorRange>(i), hue * 360.0f);
        shift.hueShift += w * hsl.ranges[i].hueShift;
        shift.saturationShift += w * hsl.ranges[i].saturationShift;
        shift.lightnessShift += w * hsl.ranges[i].lightnessShift;
    }

    float light = 0.5f * (maxC + minC);
    float sat = std::clamp(chroma / std::max(1.0f - std::abs(2.0f * light - 1.0f), 1e-4f), 0.0f, 1.0f);
    hue += shift.hueShift / 12.0f; // 30 of 360 degrees
    sat = std::clamp(sat * (1.0f + shift.saturationShift), 0.0f, 1.0f);
    light += 0.5f * shift.lightnessShift * (shift.lightnessShift > 0.0f ? 1.0f - light : light);

    const float newChroma = sat * (1.0f - std::abs(2.0f * light - 1.0f));
    const auto channel = [&](float offset) noexcept {
        const float h = hue + offset;
        const float pure = std::clamp(std::abs((h - std::floor(h)) * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
        return std::clamp(light + (pure - 0.5f) * newChroma, 0.0f, 1.0f);
    };
    return Vec3{channel(0.0f), channel(2.0f / 3.0f), channel(1.0f / 3.0f)};
}

Vec3 evaluateColorGradeCpu(Vec3 origRgb,
                           const ColorGrade& grade,
                           const CubeLut* optionalLut,
                           const RationalTime& localTime) {
    Vec3 rgb{
        std::clamp(origRgb.x, 0.0f, 1.0f),
        std::clamp(origRgb.y, 0.0f, 1.0f),
        std::clamp(origRgb.z, 0.0f, 1.0f),
    };
    if (!grade.enabled) {
        return rgb;
    }

    auto luma709 = [](Vec3 c) noexcept -> float {
        return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    };

    const BasicColorControls& b = grade.basic;

    // 1. White Balance (Temperature & Tint) + Exposure + Contrast + Zone Tone Recovery
    rgb.x += b.temperature * 0.18f;
    rgb.y += b.temperature * 0.02f - b.tint * 0.12f;
    rgb.z -= b.temperature * 0.18f - b.tint * 0.06f;
    rgb.x = std::max(0.0f, rgb.x);
    rgb.y = std::max(0.0f, rgb.y);
    rgb.z = std::max(0.0f, rgb.z);

    const float expScale = std::exp2(b.exposure);
    rgb.x *= expScale;
    rgb.y *= expScale;
    rgb.z *= expScale;

    rgb.x = (rgb.x - 0.5f) * b.contrast + 0.5f;
    rgb.y = (rgb.y - 0.5f) * b.contrast + 0.5f;
    rgb.z = (rgb.z - 0.5f) * b.contrast + 0.5f;

    const float yTone = std::clamp(luma709(rgb), 0.0f, 1.0f);
    const float invY = 1.0f - yTone;
    const float shadowMask = invY * invY;
    const float highlightMask = yTone * yTone;
    const float blackMask = shadowMask * shadowMask;
    const float whiteMask = highlightMask * highlightMask;
    const float zoneDelta = (b.shadows * 0.25f * shadowMask) +
                            (b.highlights * 0.25f * highlightMask) +
                            (b.blacks * 0.20f * blackMask) +
                            (b.whites * 0.20f * whiteMask);
    rgb.x = std::clamp(rgb.x + zoneDelta, 0.0f, 1.0f);
    rgb.y = std::clamp(rgb.y + zoneDelta, 0.0f, 1.0f);
    rgb.z = std::clamp(rgb.z + zoneDelta, 0.0f, 1.0f);

    // 2. Lift / Gamma / Gain / Offset Color Wheels
    if (!isColorWheelsIdentity(grade.wheels)) {
        const float preWheelLuma = luma709(rgb);
        const ColorWheels& w = grade.wheels;

        const Vec3 liftV{
            0.5f * (w.lift.x + w.lift.w),
            0.5f * (w.lift.y + w.lift.w),
            0.5f * (w.lift.z + w.lift.w),
        };
        const Vec3 gainV{
            std::max(0.01f, 1.0f + w.gain.x + w.gain.w),
            std::max(0.01f, 1.0f + w.gain.y + w.gain.w),
            std::max(0.01f, 1.0f + w.gain.z + w.gain.w),
        };
        const Vec3 offV{
            w.offset.x + w.offset.w,
            w.offset.y + w.offset.w,
            w.offset.z + w.offset.w,
        };
        const Vec3 invGamma{
            std::exp2(-(w.gamma.x + w.gamma.w)),
            std::exp2(-(w.gamma.y + w.gamma.w)),
            std::exp2(-(w.gamma.z + w.gamma.w)),
        };

        Vec3 wheeled{
            std::clamp(gainV.x * rgb.x + liftV.x * (1.0f - rgb.x) + offV.x, 0.0f, 1.0f),
            std::clamp(gainV.y * rgb.y + liftV.y * (1.0f - rgb.y) + offV.y, 0.0f, 1.0f),
            std::clamp(gainV.z * rgb.z + liftV.z * (1.0f - rgb.z) + offV.z, 0.0f, 1.0f),
        };
        wheeled.x = std::pow(wheeled.x, invGamma.x);
        wheeled.y = std::pow(wheeled.y, invGamma.y);
        wheeled.z = std::pow(wheeled.z, invGamma.z);

        const float lMix = std::clamp(w.lumaMix, 0.0f, 1.0f);
        if (lMix < 0.9999f) {
            const float postLuma = luma709(wheeled);
            const float lumaDiff = preWheelLuma - postLuma;
            const Vec3 lumaPreserved{
                std::clamp(wheeled.x + lumaDiff, 0.0f, 1.0f),
                std::clamp(wheeled.y + lumaDiff, 0.0f, 1.0f),
                std::clamp(wheeled.z + lumaDiff, 0.0f, 1.0f),
            };
            rgb = Vec3{
                lumaPreserved.x + (wheeled.x - lumaPreserved.x) * lMix,
                lumaPreserved.y + (wheeled.y - lumaPreserved.y) * lMix,
                lumaPreserved.z + (wheeled.z - lumaPreserved.z) * lMix,
            };
        } else {
            rgb = wheeled;
        }
    }

    // 3. Master + R/G/B Curves & Secondary Hue Curves
    if (!isPrimaryCurvesIdentity(grade.curves)) {
        const float mR = std::clamp(grade.curves.masterRgb.evaluate(rgb.x), 0.0f, 1.0f);
        const float mG = std::clamp(grade.curves.masterRgb.evaluate(rgb.y), 0.0f, 1.0f);
        const float mB = std::clamp(grade.curves.masterRgb.evaluate(rgb.z), 0.0f, 1.0f);
        rgb.x = std::clamp(grade.curves.red.evaluate(mR), 0.0f, 1.0f);
        rgb.y = std::clamp(grade.curves.green.evaluate(mG), 0.0f, 1.0f);
        rgb.z = std::clamp(grade.curves.blue.evaluate(mB), 0.0f, 1.0f);
    }

    if (!isSecondaryHueCurvesIdentity(grade.curves)) {
        const float curY = std::clamp(luma709(rgb), 0.0f, 1.0f);
        Vec3 hsv = rgbToHsv(rgb);
        const float hShift = grade.curves.hueVsHue.evaluate(hsv.x) - 0.5f;
        const float hSatScale = std::max(0.0f, grade.curves.hueVsSat.evaluate(hsv.x) * 2.0f);
        const float lSatScale = std::max(0.0f, grade.curves.lumaVsSat.evaluate(curY) * 2.0f);
        const float hLumOffset = (grade.curves.hueVsLuma.evaluate(hsv.x) - 0.5f) * 0.5f;

        hsv.x = hsv.x + hShift;
        hsv.x = hsv.x - std::floor(hsv.x);
        hsv.y = std::clamp(hsv.y * hSatScale * lSatScale, 0.0f, 1.0f);
        rgb = hsvToRgb(hsv);
        rgb.x = std::clamp(rgb.x + hLumOffset * hsv.y, 0.0f, 1.0f);
        rgb.y = std::clamp(rgb.y + hLumOffset * hsv.y, 0.0f, 1.0f);
        rgb.z = std::clamp(rgb.z + hLumOffset * hsv.y, 0.0f, 1.0f);
    }

    if (!isHslSecondaryIdentity(grade.hslSecondary)) {
        rgb = applyHslSecondary(rgb, grade.hslSecondary);
    }

    // 4. Selective Vibrance & Global Saturation
    {
        const float luma = luma709(rgb);
        const float maxCh = std::max({rgb.x, rgb.y, rgb.z});
        const float minCh = std::min({rgb.x, rgb.y, rgb.z});
        const float curSat = maxCh - minCh;
        const float vibGain = 1.0f + b.vibrance * (1.0f - curSat);
        const float satFactor = std::max(0.0f, b.saturation * vibGain);
        rgb.x = std::clamp(luma + (rgb.x - luma) * satFactor, 0.0f, 1.0f);
        rgb.y = std::clamp(luma + (rgb.y - luma) * satFactor, 0.0f, 1.0f);
        rgb.z = std::clamp(luma + (rgb.z - luma) * satFactor, 0.0f, 1.0f);
    }

    // 5. `.cube` 3D LUT with Tetrahedral Interpolation
    if (optionalLut != nullptr && optionalLut->isValid() && grade.lut.enabled) {
        const float lutMix = std::clamp(grade.lut.intensity.evaluate(localTime), 0.0f, 1.0f);
        if (lutMix > kEps) {
            const Vec3 lutRgb = optionalLut->sampleTetrahedral(rgb);
            rgb.x = std::clamp(rgb.x + (lutRgb.x - rgb.x) * lutMix, 0.0f, 1.0f);
            rgb.y = std::clamp(rgb.y + (lutRgb.y - rgb.y) * lutMix, 0.0f, 1.0f);
            rgb.z = std::clamp(rgb.z + (lutRgb.z - rgb.z) * lutMix, 0.0f, 1.0f);
        }
    }

    return rgb;
}

} // namespace cutpro::core
