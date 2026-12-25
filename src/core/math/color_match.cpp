#include <cutpro/core/math/color_match.h>

#include <cutpro/core/model/color_grade_ops.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

constexpr std::size_t kHistBins = 256U;
constexpr float kAlphaValidMin = 0.85f;
constexpr float kBarLumaMax = 0.026f;
constexpr float kBarChromaMax = 0.026f;
constexpr float kClipLowY = 0.018f;
constexpr float kClipHighY = 0.978f;
constexpr float kClipMaxChannel = 0.982f;
constexpr float kMinTonalSpread = 0.015f;
constexpr float kDeadband = 1.5e-4f;

[[nodiscard]] float luma709(const Vec3& c) noexcept {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

[[nodiscard]] Vec3 clamp01(const Vec3& c) noexcept {
    return Vec3{
        std::clamp(c.x, 0.0f, 1.0f),
        std::clamp(c.y, 0.0f, 1.0f),
        std::clamp(c.z, 0.0f, 1.0f),
    };
}

[[nodiscard]] float cleanZero(float v, float eps = kDeadband) noexcept {
    return std::abs(v) <= eps ? 0.0f : v;
}

[[nodiscard]] Vec3 rgbToHsvLocal(const Vec3& rgb) noexcept {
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

[[nodiscard]] float shortestHueDelta(float targetH, float currentH) noexcept {
    float d = targetH - currentH;
    d -= std::round(d);
    return d;
}

// Fixed-bin histogram over `[minVal, maxVal]` for deterministic quantiles and 10%-trimmed means.
class BoundedHistogram {
public:
    BoundedHistogram(float minVal, float maxVal) noexcept
        : minVal_(minVal), maxVal_(maxVal), invSpan_(1.0f / std::max(1e-6f, maxVal - minVal)) {}

    void add(float v) noexcept {
        if (!std::isfinite(v)) {
            return;
        }
        const float u = std::clamp((v - minVal_) * invSpan_, 0.0f, 1.0f);
        const auto idx =
            std::min<std::size_t>(static_cast<std::size_t>(u * static_cast<float>(kHistBins - 1U) + 0.5f),
                                  kHistBins - 1U);
        ++bins_[idx];
        ++count_;
    }

    [[nodiscard]] std::uint32_t count() const noexcept { return count_; }

    [[nodiscard]] float quantile(double q) const noexcept {
        if (count_ == 0U) {
            return 0.5f * (minVal_ + maxVal_);
        }
        const double target = std::clamp(q, 0.0, 1.0) * static_cast<double>(count_);
        std::uint64_t acc = 0;
        for (std::size_t i = 0; i < kHistBins; ++i) {
            const std::uint64_t nextAcc = acc + bins_[i];
            if (static_cast<double>(nextAcc) >= target && bins_[i] > 0U) {
                const double fracInBin =
                    (target - static_cast<double>(acc)) / static_cast<double>(bins_[i]);
                const double norm = (static_cast<double>(i) + std::clamp(fracInBin, 0.0, 1.0) - 0.5) /
                                    static_cast<double>(kHistBins - 1U);
                return minVal_ + static_cast<float>(std::clamp(norm, 0.0, 1.0)) * (maxVal_ - minVal_);
            }
            acc = nextAcc;
        }
        return maxVal_;
    }

    [[nodiscard]] float trimmedMean(double trimFraction = 0.10) const noexcept {
        if (count_ == 0U) {
            return 0.0f;
        }
        const double loSkip = std::clamp(trimFraction, 0.0, 0.45) * static_cast<double>(count_);
        const double hiKeep = static_cast<double>(count_) - loSkip;
        double sum = 0.0;
        double weightSum = 0.0;
        double seen = 0.0;
        const double step = (static_cast<double>(maxVal_) - static_cast<double>(minVal_)) /
                            static_cast<double>(kHistBins - 1U);
        for (std::size_t i = 0; i < kHistBins; ++i) {
            if (bins_[i] == 0U) {
                continue;
            }
            const double binStart = seen;
            const double binEnd = seen + static_cast<double>(bins_[i]);
            seen = binEnd;

            const double keepStart = std::max(binStart, loSkip);
            const double keepEnd = std::min(binEnd, hiKeep);
            if (keepEnd > keepStart) {
                const double w = keepEnd - keepStart;
                const double center = static_cast<double>(minVal_) + static_cast<double>(i) * step;
                sum += w * center;
                weightSum += w;
            }
        }
        return weightSum > 0.0 ? static_cast<float>(sum / weightSum) : quantile(0.5);
    }

private:
    float minVal_ = 0.0f;
    float maxVal_ = 1.0f;
    float invSpan_ = 1.0f;
    std::array<std::uint32_t, kHistBins> bins_{};
    std::uint32_t count_ = 0;
};

struct ChromaHistPair {
    BoundedHistogram rb{-1.0f, 1.0f};
    BoundedHistogram gm{-1.0f, 1.0f};

    void add(const Vec3& c) noexcept {
        rb.add(c.x - c.z);
        gm.add(c.y - 0.5f * (c.x + c.z));
    }

    [[nodiscard]] ColorMatchZoneChroma finish() const noexcept {
        if (rb.count() == 0U) {
            return {};
        }
        return ColorMatchZoneChroma{
            rb.trimmedMean(0.10),
            gm.trimmedMean(0.10),
            rb.count(),
        };
    }
};

// Solves `(dTemp, dTint)` for desired opponent-chroma shift `(dRB, dGM)` matching `color_grade.frag`:
// `d(R - B) = 0.36 * dTemp - 0.06 * dTint`
// `d(G - 0.5*(R+B)) = 0.02 * dTemp - 0.15 * dTint`
[[nodiscard]] Vec2 solveTempTintDelta(float dRB, float dGM) noexcept {
    constexpr float kDet = 0.0528f;
    const float dTemp = (0.15f * dRB - 0.06f * dGM) / kDet;
    const float dTint = (0.02f * dRB - 0.36f * dGM) / kDet;
    return Vec2{dTemp, dTint};
}

// Converts opponent chroma residual `(dRB, dGM)` into ColorWheel disc coordinates `(dx, dy)`
// for `wheelDiscToRgbOffset(dx, dy, 0.0f, maxStrength)`.
[[nodiscard]] Vec4 opponentDeltaToWheelVec4(float dRB,
                                            float dGM,
                                            float scaleFactor,
                                            float maxStrength = 0.5f) noexcept {
    const float s = std::max(0.01f, maxStrength) * std::max(0.1f, scaleFactor);
    const float dyMinusDx = dRB / (1.5f * s);
    const float dyPlusDx = -dGM / (0.75f * s);
    const float dy = 0.5f * (dyMinusDx + dyPlusDx);
    const float dx = 0.5f * (dyPlusDx - dyMinusDx);
    return wheelDiscToRgbOffset(
        std::clamp(dx, -0.75f, 0.75f), std::clamp(dy, -0.75f, 0.75f), 0.0f, maxStrength);
}

[[nodiscard]] bool isBarBlackPixel(const Vec3& c) noexcept {
    const float r = std::clamp(c.x, 0.0f, 1.0f);
    const float g = std::clamp(c.y, 0.0f, 1.0f);
    const float b = std::clamp(c.z, 0.0f, 1.0f);
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const float ch = std::max({r, g, b}) - std::min({r, g, b});
    return y <= kBarLumaMax && ch <= kBarChromaMax;
}

[[nodiscard]] std::vector<Vec3> evaluateSampleBatch(std::span<const Vec3> samples,
                                                    const ColorGrade& grade,
                                                    const CubeLut* optionalLut,
                                                    const RationalTime& localTime) {
    std::vector<Vec3> out(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        out[i] = evaluateColorGradeCpu(samples[i], grade, optionalLut, localTime);
    }
    return out;
}

// Builds a strictly monotonic 5-knot `CurveSpline` from 3 interior `(x, deltaY)` adjustments +
// endpoint levels, returning `CurveSpline::identity()` when all deviations are negligible.
[[nodiscard]] CurveSpline buildMonotonicMasterCurve(float y0,
                                                    float x1,
                                                    float delta1,
                                                    float x2,
                                                    float delta2,
                                                    float x3,
                                                    float delta3,
                                                    float y4) {
    y0 = std::clamp(y0, 0.0f, 0.12f);
    y4 = std::clamp(y4, 0.88f, 1.0f);

    const float maxDelta = std::max({std::abs(y0 - 0.0f),
                                     std::abs(delta1),
                                     std::abs(delta2),
                                     std::abs(delta3),
                                     std::abs(y4 - 1.0f)});
    if (maxDelta < 0.006f) {
        return CurveSpline::identity();
    }

    Vec2 p1{std::clamp(x1, 0.16f, 0.30f), 0.0f};
    Vec2 p2{std::clamp(x2, std::max(0.42f, p1.x + 0.15f), 0.58f), 0.0f};
    Vec2 p3{std::clamp(x3, std::max(0.68f, p2.x + 0.15f), 0.84f), 0.0f};

    p1.y = p1.x + delta1;
    p2.y = p2.x + delta2;
    p3.y = p3.x + delta3;

    constexpr float kMinSlope = 0.35f;
    constexpr float kMaxSlope = 2.35f;

    auto clampKnotY = [&](float prevX, float prevY, float curX, float desiredY, float remSpanMin) {
        const float dx = curX - prevX;
        const float lo = prevY + kMinSlope * dx;
        const float hi = std::min(y4 - remSpanMin, prevY + kMaxSlope * dx);
        return std::clamp(desiredY, lo, std::max(lo, hi));
    };

    p1.y = clampKnotY(0.0f, y0, p1.x, p1.y, kMinSlope * (1.0f - p1.x));
    p2.y = clampKnotY(p1.x, p1.y, p2.x, p2.y, kMinSlope * (1.0f - p2.x));
    p3.y = clampKnotY(p2.x, p2.y, p3.x, p3.y, kMinSlope * (1.0f - p3.x));

    const float actualDev = std::max({std::abs(y0 - 0.0f),
                                      std::abs(p1.y - p1.x),
                                      std::abs(p2.y - p2.x),
                                      std::abs(p3.y - p3.x),
                                      std::abs(y4 - 1.0f)});
    if (actualDev < 0.006f) {
        return CurveSpline::identity();
    }

    return CurveSpline({Vec2{0.0f, y0}, p1, p2, p3, Vec2{1.0f, y4}});
}

// Builds a periodic-seamless secondary hue curve (`0.5` neutral) peaking at `centerHue` (`0..1`)
// with half-width `radius` (`~0.10`, i.e. +/-36 degrees).
[[nodiscard]] CurveSpline buildLocalizedHueCurve(float centerHue,
                                                 float peakValue,
                                                 float radius,
                                                 float minVal = 0.05f,
                                                 float maxVal = 0.96f) {
    peakValue = std::clamp(peakValue, minVal, maxVal);
    if (std::abs(peakValue - 0.5f) < 0.004f) {
        return CurveSpline::flat(0.5f);
    }

    const float h = centerHue - std::floor(centerHue);
    const float r = std::clamp(radius, 0.05f, 0.18f);

    auto raisedCosineAt = [&](float x) noexcept -> float {
        const float d = std::abs(shortestHueDelta(x, h));
        if (d >= r) {
            return 0.5f;
        }
        const float w = 0.5f * (1.0f + std::cos(std::numbers::pi_v<float> * (d / r)));
        return 0.5f + (peakValue - 0.5f) * w;
    };

    const float yEdge = raisedCosineAt(0.0f);
    std::vector<Vec2> knots;
    knots.reserve(7);
    knots.push_back(Vec2{0.0f, yEdge});

    if (h >= r + 0.02f && h <= 1.0f - r - 0.02f) {
        knots.push_back(Vec2{h - r, 0.5f});
        knots.push_back(Vec2{h, peakValue});
        knots.push_back(Vec2{h + r, 0.5f});
    } else if (h < r + 0.02f) {
        if (h >= 0.02f) {
            knots.push_back(Vec2{h, peakValue});
        }
        knots.push_back(Vec2{std::min(0.45f, h + r), 0.5f});
        knots.push_back(Vec2{0.55f, 0.5f});
        const float rightStart = 1.0f - (r - h);
        if (rightStart > 0.60f && rightStart < 0.98f) {
            knots.push_back(Vec2{rightStart, 0.5f});
        }
    } else {
        const float leftEnd = (h + r) - 1.0f;
        if (leftEnd > 0.02f && leftEnd < 0.40f) {
            knots.push_back(Vec2{leftEnd, 0.5f});
        }
        knots.push_back(Vec2{0.45f, 0.5f});
        knots.push_back(Vec2{std::max(0.55f, h - r), 0.5f});
        if (h <= 0.98f) {
            knots.push_back(Vec2{h, peakValue});
        }
    }

    knots.push_back(Vec2{1.0f, yEdge});
    return CurveSpline(std::move(knots));
}

[[nodiscard]] bool isSplineIdentityDiagonal(const CurveSpline& s) noexcept {
    const auto& pts = s.points();
    return pts.size() == 2U && std::abs(pts[0].x) <= kDeadband &&
           std::abs(pts[0].y) <= kDeadband && std::abs(pts[1].x - 1.0f) <= kDeadband &&
           std::abs(pts[1].y - 1.0f) <= kDeadband;
}

[[nodiscard]] CurveSpline blendPrimaryCurve(const CurveSpline& solved, float strength) {
    if (strength <= kDeadband || isSplineIdentityDiagonal(solved)) {
        return CurveSpline::identity();
    }
    if (strength >= 1.0f - kDeadband) {
        return solved;
    }
    std::vector<Vec2> pts = solved.points();
    float maxDev = 0.0f;
    for (Vec2& pt : pts) {
        pt.y = pt.x + strength * (pt.y - pt.x);
        maxDev = std::max(maxDev, std::abs(pt.y - pt.x));
    }
    return maxDev <= kDeadband ? CurveSpline::identity() : CurveSpline(std::move(pts));
}

[[nodiscard]] CurveSpline blendSecondaryCurve(const CurveSpline& solved, float strength) {
    if (strength <= kDeadband || solved == CurveSpline::flat(0.5f)) {
        return CurveSpline::flat(0.5f);
    }
    if (strength >= 1.0f - kDeadband) {
        return solved;
    }
    std::vector<Vec2> pts = solved.points();
    float maxDev = 0.0f;
    for (Vec2& pt : pts) {
        pt.y = 0.5f + strength * (pt.y - 0.5f);
        maxDev = std::max(maxDev, std::abs(pt.y - 0.5f));
    }
    return maxDev <= kDeadband ? CurveSpline::flat(0.5f) : CurveSpline(std::move(pts));
}

} // namespace

ActiveContentRect detectActiveContentRect(const ColorMatchFrame& frame) noexcept {
    if (!frame.valid()) {
        return {};
    }

    const std::uint32_t w = frame.width;
    const std::uint32_t h = frame.height;
    const bool hasAlpha = !frame.alpha.empty();

    auto isOpaqueAt = [&](std::uint32_t x, std::uint32_t y) noexcept -> bool {
        if (!hasAlpha) {
            return true;
        }
        return frame.alpha[static_cast<std::size_t>(y) * w + x] >= kAlphaValidMin;
    };

    auto isRowBlackBar = [&](std::uint32_t y) noexcept -> bool {
        std::uint32_t opaqueCount = 0;
        std::uint32_t blackCount = 0;
        for (std::uint32_t x = 0; x < w; ++x) {
            if (!isOpaqueAt(x, y)) {
                continue;
            }
            ++opaqueCount;
            if (isBarBlackPixel(frame.rgb[static_cast<std::size_t>(y) * w + x])) {
                ++blackCount;
            }
        }
        return opaqueCount > 0U && blackCount * 100U >= opaqueCount * 96U;
    };

    const std::uint32_t maxTrimY = h * 38U / 100U;
    std::uint32_t top = 0;
    while (top < maxTrimY && isRowBlackBar(top)) {
        ++top;
    }
    std::uint32_t bottom = h;
    while (bottom > top + 4U && (h - bottom) < maxTrimY && isRowBlackBar(bottom - 1U)) {
        --bottom;
    }

    auto isColBlackBar = [&](std::uint32_t x) noexcept -> bool {
        std::uint32_t opaqueCount = 0;
        std::uint32_t blackCount = 0;
        for (std::uint32_t y = top; y < bottom; ++y) {
            if (!isOpaqueAt(x, y)) {
                continue;
            }
            ++opaqueCount;
            if (isBarBlackPixel(frame.rgb[static_cast<std::size_t>(y) * w + x])) {
                ++blackCount;
            }
        }
        return opaqueCount > 0U && blackCount * 100U >= opaqueCount * 96U;
    };

    const std::uint32_t maxTrimX = w * 40U / 100U;
    std::uint32_t left = 0;
    while (left < maxTrimX && isColBlackBar(left)) {
        ++left;
    }
    std::uint32_t right = w;
    while (right > left + 4U && (w - right) < maxTrimX && isColBlackBar(right - 1U)) {
        --right;
    }

    if (right <= left || bottom <= top) {
        return ActiveContentRect{0U, 0U, w, h, false};
    }

    const bool stripped = (left > 0U) || (top > 0U) || (right < w) || (bottom < h);
    return ActiveContentRect{left, top, right - left, bottom - top, stripped};
}

ColorMatchStats computeColorMatchStats(std::span<const Vec3> activeSamples) noexcept {
    ColorMatchStats out;
    if (activeSamples.empty()) {
        return out;
    }

    BoundedHistogram allLuma(0.0f, 1.0f);
    BoundedHistogram unclippedLuma(0.0f, 1.0f);
    ChromaHistPair globalChroma;
    ChromaHistPair shadowChroma;
    ChromaHistPair midtoneChroma;
    ChromaHistPair highlightChroma;

    double skinSumR = 0.0;
    double skinSumG = 0.0;
    double skinSumB = 0.0;
    double skinWeightSum = 0.0;

    // Pass 1: Luma quantiles, 3-zone trimmed opponent chroma means, and skin cluster
    for (const Vec3& raw : activeSamples) {
        if (!std::isfinite(raw.x) || !std::isfinite(raw.y) || !std::isfinite(raw.z)) {
            continue;
        }
        const Vec3 c = clamp01(raw);
        const float y = luma709(c);
        const float maxC = std::max({c.x, c.y, c.z});

        allLuma.add(y);

        const bool clipped = (y <= kClipLowY) || (y >= kClipHighY) || (maxC >= kClipMaxChannel);
        if (!clipped) {
            unclippedLuma.add(y);
        }

        if (y > 0.025f && y < 0.965f && maxC < 0.978f) {
            globalChroma.add(c);
            if (y < 0.34f) {
                shadowChroma.add(c);
            }
            if (y >= 0.24f && y <= 0.74f) {
                midtoneChroma.add(c);
            }
            if (y > 0.58f) {
                highlightChroma.add(c);
            }

            // Detect natural human skin tones across light-to-deep complexions (`~8 deg .. 46 deg`)
            const Vec3 hsv = rgbToHsvLocal(c);
            if (hsv.x >= 0.020f && hsv.x <= 0.130f && hsv.y >= 0.12f && hsv.y <= 0.68f &&
                hsv.z >= 0.10f && hsv.z <= 0.95f && c.x > c.y && c.y >= c.z * 0.85f) {
                const float hDist = std::abs(hsv.x - 0.065f) / 0.065f;
                const float w = std::max(0.0f, 1.0f - hDist * hDist);
                skinSumR += static_cast<double>(w * c.x);
                skinSumG += static_cast<double>(w * c.y);
                skinSumB += static_cast<double>(w * c.z);
                skinWeightSum += static_cast<double>(w);
            }
        }
    }

    out.sampleCount = allLuma.count();
    out.unclippedCount = unclippedLuma.count();
    if (out.sampleCount < 16U) {
        return out;
    }

    // Use all active (non-bar, opaque) pixels for luma quantiles: quantiles (`q10..q90`, `q25..q75`)
    // are naturally robust to 10-20% clipped highlight/shadow tails without survival-biasing
    // bright/warm clips where a single RGB channel (`maxC`) saturates near `1.0`.
    const BoundedHistogram& toneHist = allLuma;

    out.q05 = toneHist.quantile(0.05);
    out.q10 = toneHist.quantile(0.10);
    out.q20 = toneHist.quantile(0.20);
    out.q25 = toneHist.quantile(0.25);
    out.q50 = toneHist.quantile(0.50);
    out.q75 = toneHist.quantile(0.75);
    out.q80 = toneHist.quantile(0.80);
    out.q90 = toneHist.quantile(0.90);
    out.q95 = toneHist.quantile(0.95);

    if ((out.q95 - out.q05) < kMinTonalSpread && out.q95 <= kBarLumaMax) {
        return out; // Pure black / blank frame
    }

    out.usable = true;
    out.globalChroma = globalChroma.finish();
    out.shadowChroma = shadowChroma.finish();
    out.midtoneChroma = midtoneChroma.finish();
    out.highlightChroma = highlightChroma.finish();

    // Pass 2: Centered chroma dispersion around `(globalChroma.redMinusBlue, greenMinusMidRB)`!
    // Subtracting the scene's overall cast makes saturation measurement completely independent of
    // white-balance / colour-cast shifts!
    const float meanRB = out.globalChroma.redMinusBlue;
    const float meanGM = out.globalChroma.greenMinusMidRB;

    BoundedHistogram centeredChromaSpread(0.0f, 1.5f);
    BoundedHistogram lowSatSpread(0.0f, 1.5f);
    BoundedHistogram highSatSpread(0.0f, 1.5f);

    for (const Vec3& raw : activeSamples) {
        if (!std::isfinite(raw.x) || !std::isfinite(raw.y) || !std::isfinite(raw.z)) {
            continue;
        }
        const Vec3 c = clamp01(raw);
        const float y = luma709(c);
        const float maxC = std::max({c.x, c.y, c.z});
        if (y <= 0.025f || y >= 0.965f || maxC >= 0.978f) {
            continue;
        }
        const float rb = (c.x - c.z) - meanRB;
        const float gm = (c.y - 0.5f * (c.x + c.z)) - meanGM;
        const float disp = std::hypot(rb, gm);
        centeredChromaSpread.add(disp);
        if (disp < 0.16f) {
            lowSatSpread.add(disp);
        } else {
            highSatSpread.add(disp);
        }
    }

    out.chromaSpread = centeredChromaSpread.trimmedMean(0.10);
    out.lowSatChromaSpread =
        lowSatSpread.count() >= 8U ? lowSatSpread.trimmedMean(0.10) : out.chromaSpread;
    out.highSatChromaSpread =
        highSatSpread.count() >= 8U ? highSatSpread.trimmedMean(0.10) : out.chromaSpread;

    if (skinWeightSum > 1.0 && out.unclippedCount > 0U) {
        out.skinShare = std::clamp(
            static_cast<float>(skinWeightSum / static_cast<double>(out.unclippedCount)), 0.0f, 1.0f);
        out.meanSkinRgb = Vec3{
            static_cast<float>(skinSumR / skinWeightSum),
            static_cast<float>(skinSumG / skinWeightSum),
            static_cast<float>(skinSumB / skinWeightSum),
        };
    }

    return out;
}

ColorMatchSampleSet buildColorMatchSampleSet(std::span<const ColorMatchFrame> frames) {
    ColorMatchSampleSet result;
    if (frames.empty()) {
        return result;
    }

    struct PerFrameValid {
        std::vector<Vec3> pixels;
        bool strippedBars = false;
        bool nonBlank = false;
    };

    std::vector<PerFrameValid> extracted;
    extracted.reserve(frames.size());
    std::size_t anyNonBlankCount = 0;

    for (const ColorMatchFrame& f : frames) {
        if (!f.valid()) {
            continue;
        }
        const ActiveContentRect rect = detectActiveContentRect(f);
        if (rect.width == 0U || rect.height == 0U) {
            continue;
        }

        PerFrameValid pf;
        pf.strippedBars = rect.strippedBars;
        pf.pixels.reserve(static_cast<std::size_t>(rect.width) * rect.height);

        const bool hasAlpha = !f.alpha.empty();
        std::uint32_t nonBlackCount = 0;
        for (std::uint32_t y = rect.y; y < rect.y + rect.height; ++y) {
            const std::size_t rowOff = static_cast<std::size_t>(y) * f.width;
            for (std::uint32_t x = rect.x; x < rect.x + rect.width; ++x) {
                const std::size_t idx = rowOff + x;
                if (hasAlpha && f.alpha[idx] < kAlphaValidMin) {
                    continue;
                }
                const Vec3 px = clamp01(f.rgb[idx]);
                pf.pixels.push_back(px);
                if (!isBarBlackPixel(px)) {
                    ++nonBlackCount;
                }
            }
        }

        if (pf.pixels.size() >= 16U) {
            pf.nonBlank = (nonBlackCount * 20U >= pf.pixels.size());
            if (pf.nonBlank) {
                ++anyNonBlankCount;
            }
            extracted.push_back(std::move(pf));
        }
    }

    if (extracted.empty()) {
        return result;
    }

    std::vector<Vec3> combined;
    for (const PerFrameValid& pf : extracted) {
        if (anyNonBlankCount > 0U && !pf.nonBlank) {
            continue;
        }
        result.hadBlackBars = result.hadBlackBars || pf.strippedBars;
        ++result.framesUsed;
        result.totalValidPixels += static_cast<std::uint32_t>(pf.pixels.size());
        combined.insert(combined.end(), pf.pixels.begin(), pf.pixels.end());
    }

    if (combined.size() < 16U) {
        return result;
    }

    if (combined.size() <= ColorMatchSampleSet::kMaxRetainedSamples) {
        result.samples = std::move(combined);
    } else {
        result.samples.resize(ColorMatchSampleSet::kMaxRetainedSamples);
        for (std::size_t i = 0; i < ColorMatchSampleSet::kMaxRetainedSamples; ++i) {
            const std::size_t srcIdx =
                (i * 2U + 1U) * combined.size() / (2U * ColorMatchSampleSet::kMaxRetainedSamples);
            result.samples[i] = combined[std::min(srcIdx, combined.size() - 1U)];
        }
    }

    // Compute `stats` on the exact retained sample vector so `solveColorMatchGrade(set, set)` has
    // zero subsampling discrepancy between `reference.stats` and evaluated `target.samples`!
    result.stats = computeColorMatchStats(result.samples);
    result.usable = result.stats.usable;
    return result;
}

ColorMatchFrame evaluateGradeOnColorMatchFrame(const ColorMatchFrame& frame,
                                               const ColorGrade& grade,
                                               const CubeLut* optionalLut,
                                               const RationalTime& localTime) {
    if (!frame.valid()) {
        return {};
    }
    ColorMatchFrame out = frame;
    if (isColorGradeIdentity(grade, localTime)) {
        return out;
    }
    for (Vec3& px : out.rgb) {
        px = evaluateColorGradeCpu(px, grade, optionalLut, localTime);
    }
    return out;
}

bool willColorMatchOverwriteExistingGrade(const ColorGrade& existingGrade,
                                          bool keepExistingExtras) noexcept {
    if (!isBasicColorIdentity(existingGrade.basic) ||
        !isColorWheelsIdentity(existingGrade.wheels) ||
        !isColorCurvesIdentity(existingGrade.curves)) {
        return true;
    }
    if (!keepExistingExtras) {
        return !existingGrade.lut.lutPath.empty() ||
               !isHslSecondaryIdentity(existingGrade.hslSecondary) ||
               !isSharpenIdentity(existingGrade.sharpen);
    }
    return false;
}

ColorMatchResult solveColorMatchGrade(const ColorMatchSampleSet& reference,
                                      const ColorMatchSampleSet& targetUngraded,
                                      const ColorGrade& existingTargetGrade,
                                      const ColorMatchOptions& options,
                                      const CubeLut* existingTargetLut,
                                      const RationalTime& localTime) {
    ColorMatchResult res;
    if (!reference.usable || !targetUngraded.usable || targetUngraded.samples.empty()) {
        return res;
    }

    const float strength = std::clamp(options.strength, 0.0f, 1.0f);
    ColorGrade baseGrade;
    baseGrade.enabled = true;
    if (options.keepExistingExtras) {
        baseGrade.lut = existingTargetGrade.lut;
        baseGrade.hslSecondary = existingTargetGrade.hslSecondary;
        baseGrade.sharpen = existingTargetGrade.sharpen;
    }
    const CubeLut* activeLut =
        (options.keepExistingExtras && baseGrade.lut.enabled) ? existingTargetLut : nullptr;

    if (strength <= kDeadband) {
        res.usable = true;
        res.grade = baseGrade;
        return res;
    }

    const ColorMatchStats& ref = reference.stats;
    ColorGrade solved = baseGrade;

    ColorMatchStats cur = computeColorMatchStats(
        evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
    if (!cur.usable) {
        return res;
    }

    // 1. Solve Brightness (`exposure`), Contrast (`contrast`), and Tone Zones FIRST so chroma
    //    statistics operate at matched luminance scale!
    {
        const float refIqr = std::max(0.02f, ref.q75 - ref.q25);
        const float curIqr = std::max(0.02f, cur.q75 - cur.q25);
        const float refIdr = std::max(0.04f, ref.q90 - ref.q10);
        const float curIdr = std::max(0.04f, cur.q90 - cur.q10);

        const float rawContrast = 0.60f * (refIqr / curIqr) + 0.40f * (refIdr / curIdr);
        const float contrast =
            (std::abs(rawContrast - 1.0f) < 0.006f) ? 1.0f : std::clamp(rawContrast, 0.45f, 2.20f);
        solved.basic.contrast = contrast;

        const float preContrastTargetMid =
            std::clamp((ref.q50 - 0.5f) / std::max(0.15f, contrast) + 0.5f, 0.015f, 0.985f);
        const float safeCurMid = std::max(0.015f, cur.q50);
        const float rawExp = std::log2(std::max(0.0625f, preContrastTargetMid / safeCurMid));
        solved.basic.exposure =
            (std::abs(rawExp) < 0.004f) ? 0.0f : std::clamp(rawExp, -3.5f, 3.5f);
    }

    cur = computeColorMatchStats(
        evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
    {
        const float midErr = ref.q50 - cur.q50;
        if (std::abs(midErr) > 0.004f && cur.q50 > 0.02f) {
            const float corrGain =
                std::clamp((cur.q50 + midErr / std::max(0.25f, solved.basic.contrast)) / cur.q50,
                           0.5f,
                           2.0f);
            solved.basic.exposure =
                std::clamp(solved.basic.exposure + 0.85f * std::log2(corrGain), -3.5f, 3.5f);
        }

        cur = computeColorMatchStats(
            evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));

        const float shadowErr = ref.q20 - cur.q20;
        const float highlightErr = ref.q80 - cur.q80;
        const float blackErr = ref.q05 - cur.q05;
        const float whiteErr = ref.q95 - cur.q95;

        if (std::abs(shadowErr) > 0.008f) {
            solved.basic.shadows = std::clamp(shadowErr * 2.0f, -0.75f, 0.75f);
        }
        if (std::abs(highlightErr) > 0.008f) {
            solved.basic.highlights = std::clamp(highlightErr * 2.0f, -0.75f, 0.75f);
        }
        if (std::abs(blackErr - shadowErr) > 0.010f) {
            solved.basic.blacks = std::clamp((blackErr - 0.6f * shadowErr) * 1.6f, -0.60f, 0.60f);
        }
        if (std::abs(whiteErr - highlightErr) > 0.010f) {
            solved.basic.whites =
                std::clamp((whiteErr - 0.6f * highlightErr) * 1.6f, -0.60f, 0.60f);
        }
    }

    // 2. Fit clean monotonic 5-knot `curves.masterRgb` for residual non-linear tonal S-curve / matte lift
    cur = computeColorMatchStats(
        evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
    {
        const float y0 = (ref.q05 > 0.035f && ref.q05 > cur.q05 + 0.012f)
                             ? std::min(0.10f, 0.65f * (ref.q05 - cur.q05))
                             : 0.0f;
        const float y4 = (ref.q95 < 0.965f && ref.q95 < cur.q95 - 0.012f)
                             ? std::max(0.90f, 1.0f - 0.65f * (cur.q95 - ref.q95))
                             : 1.0f;
        solved.curves.masterRgb = buildMonotonicMasterCurve(y0,
                                                            cur.q20,
                                                            0.70f * (ref.q20 - cur.q20),
                                                            cur.q50,
                                                            0.70f * (ref.q50 - cur.q50),
                                                            cur.q80,
                                                            0.70f * (ref.q80 - cur.q80),
                                                            y4);
    }

    // 3. Solve Saturation (`basic.saturation`, `basic.vibrance`) from centered chroma dispersion
    //    (invariant to white-balance cast, so saturation and white balance do not fight each other!)
    cur = computeColorMatchStats(
        evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
    {
        if (ref.chromaSpread < 0.0035f) {
            solved.basic.saturation = 0.0f;
        } else if (cur.chromaSpread > 0.006f) {
            const float rawSat = ref.chromaSpread / std::max(0.018f, cur.chromaSpread);
            solved.basic.saturation =
                (std::abs(rawSat - 1.0f) < 0.006f) ? 1.0f : std::clamp(rawSat, 0.15f, 2.25f);
        }
    }

    // 4. Solve Global White Balance (`temperature`, `tint`) in closed loop now that brightness,
    //    contrast, curves, AND saturation all match `ref`!
    for (int wbIter = 0; wbIter < 2; ++wbIter) {
        cur = computeColorMatchStats(
            evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
        if (ref.globalChroma.sampleCount < 8U || cur.globalChroma.sampleCount < 8U) {
            break;
        }
        const float dRB = ref.globalChroma.redMinusBlue - cur.globalChroma.redMinusBlue;
        const float dGM = ref.globalChroma.greenMinusMidRB - cur.globalChroma.greenMinusMidRB;
        if (std::hypot(dRB, dGM) < 0.003f) {
            break;
        }
        // Account for downstream exposure * contrast * saturation gain on Stage-1 WB offsets
        const float downstreamScale = std::max(
            0.25f,
            std::exp2(solved.basic.exposure) * std::max(0.35f, solved.basic.contrast) *
                std::max(0.25f, solved.basic.saturation));
        const Vec2 dWb = solveTempTintDelta(dRB / downstreamScale, dGM / downstreamScale);
        const float stepGain = (wbIter == 0) ? 0.92f : 0.75f;
        solved.basic.temperature =
            std::clamp(solved.basic.temperature + stepGain * dWb.x, -1.0f, 1.0f);
        solved.basic.tint = std::clamp(solved.basic.tint + stepGain * dWb.y, -1.0f, 1.0f);
    }

    // 5. Solve 3-Way Color Wheels (`lift`, `gamma`, `gain`) ONLY for genuine split-toning residuals
    //    between shadows, midtones, and highlights!
    cur = computeColorMatchStats(
        evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
    {
        const float satScale = std::max(0.35f, solved.basic.saturation);
        bool anyWheel = false;

        if (ref.shadowChroma.sampleCount >= 12U && cur.shadowChroma.sampleCount >= 12U) {
            const float dRB =
                (ref.shadowChroma.redMinusBlue - cur.shadowChroma.redMinusBlue) / satScale;
            const float dGM =
                (ref.shadowChroma.greenMinusMidRB - cur.shadowChroma.greenMinusMidRB) / satScale;
            if (std::hypot(dRB, dGM) > 0.014f) {
                solved.wheels.lift = opponentDeltaToWheelVec4(dRB * 0.55f, dGM * 0.55f, 0.45f);
                anyWheel = true;
            }
        }
        if (ref.highlightChroma.sampleCount >= 12U && cur.highlightChroma.sampleCount >= 12U) {
            const float dRB =
                (ref.highlightChroma.redMinusBlue - cur.highlightChroma.redMinusBlue) / satScale;
            const float dGM =
                (ref.highlightChroma.greenMinusMidRB - cur.highlightChroma.greenMinusMidRB) /
                satScale;
            if (std::hypot(dRB, dGM) > 0.014f) {
                solved.wheels.gain = opponentDeltaToWheelVec4(dRB * 0.55f, dGM * 0.55f, 0.72f);
                anyWheel = true;
            }
        }
        if (ref.midtoneChroma.sampleCount >= 12U && cur.midtoneChroma.sampleCount >= 12U) {
            const float dRB =
                (ref.midtoneChroma.redMinusBlue - cur.midtoneChroma.redMinusBlue) / satScale;
            const float dGM =
                (ref.midtoneChroma.greenMinusMidRB - cur.midtoneChroma.greenMinusMidRB) / satScale;
            if (std::hypot(dRB, dGM) > 0.014f) {
                solved.wheels.gamma = opponentDeltaToWheelVec4(dRB * 0.45f, dGM * 0.45f, 0.52f);
                anyWheel = true;
            }
        }
        if (anyWheel) {
            solved.wheels.lumaMix = 0.0f;
        }
    }

    // Final closed-loop exposure & saturation polish after WB and wheels
    cur = computeColorMatchStats(
        evaluateSampleBatch(targetUngraded.samples, solved, activeLut, localTime));
    {
        const float midErr = ref.q50 - cur.q50;
        if (std::abs(midErr) > 0.004f && cur.q50 > 0.02f) {
            const float corrGain =
                std::clamp((cur.q50 + midErr / std::max(0.25f, solved.basic.contrast)) / cur.q50,
                           0.75f,
                           1.35f);
            solved.basic.exposure =
                std::clamp(solved.basic.exposure + 0.75f * std::log2(corrGain), -3.5f, 3.5f);
        }
        if (ref.chromaSpread >= 0.004f && cur.chromaSpread > 0.006f) {
            const float satRatio =
                std::clamp(ref.chromaSpread / cur.chromaSpread, 0.75f, 1.35f);
            if (std::abs(satRatio - 1.0f) > 0.015f) {
                solved.basic.saturation =
                    std::clamp(solved.basic.saturation * (1.0f + 0.75f * (satRatio - 1.0f)),
                               0.15f,
                               2.25f);
            }
        }
    }

    // 6. Optional "Protect skin tones": moderates extreme additive Stage-1 WB so warm skin
    //    chroma never collapses to grey, and places localized editable `hueVsHue` and `hueVsSat`
    //    recovery curves on the skin-tone hue band (`~20-28 deg`).
    if (options.protectSkinTones) {
        const float detectedMix = std::clamp(targetUngraded.stats.skinShare * 4.0f, 0.0f, 0.85f);
        const Vec3 canonicalSkin{0.70f, 0.52f, 0.43f};
        const Vec3 probeSkin{
            canonicalSkin.x + detectedMix * (targetUngraded.stats.meanSkinRgb.x - canonicalSkin.x),
            canonicalSkin.y + detectedMix * (targetUngraded.stats.meanSkinRgb.y - canonicalSkin.y),
            canonicalSkin.z + detectedMix * (targetUngraded.stats.meanSkinRgb.z - canonicalSkin.z),
        };

        if (solved.basic.temperature < -0.22f) {
            solved.basic.temperature = -0.22f + 0.35f * (solved.basic.temperature + 0.22f);
        } else if (solved.basic.temperature > 0.30f) {
            solved.basic.temperature = 0.30f + 0.40f * (solved.basic.temperature - 0.30f);
        }
        if (std::abs(solved.basic.tint) > 0.22f) {
            const float sign = solved.basic.tint > 0.0f ? 1.0f : -1.0f;
            solved.basic.tint =
                sign * (0.22f + 0.40f * (std::abs(solved.basic.tint) - 0.22f));
        }

        ColorGrade preSecGrade = solved;
        preSecGrade.basic.saturation = 1.0f;
        preSecGrade.basic.vibrance = 0.0f;
        preSecGrade.hslSecondary = {};
        preSecGrade.lut.enabled = false;

        const Vec3 origHsv = rgbToHsvLocal(probeSkin);
        const Vec3 preSecRgb = evaluateColorGradeCpu(probeSkin, preSecGrade);
        const Vec3 preSecHsv = rgbToHsvLocal(preSecRgb);

        if (preSecHsv.y > 0.02f) {
            const float hueErr =
                std::clamp(shortestHueDelta(origHsv.x, preSecHsv.x), -0.22f, 0.22f);
            solved.curves.hueVsHue =
                buildLocalizedHueCurve(preSecHsv.x, 0.5f + 0.92f * hueErr, 0.12f, 0.20f, 0.80f);

            const Vec3 afterHueSkin =
                evaluateColorGradeCpu(probeSkin, solved, activeLut, localTime);
            const Vec3 afterHueHsv = rgbToHsvLocal(afterHueSkin);
            if (afterHueHsv.y > 0.01f && origHsv.y > 0.05f) {
                const float desiredSatRatio =
                    std::clamp(origHsv.y / std::max(0.04f, afterHueHsv.y), 0.35f, 1.95f);
                const float protectedRatio = 1.0f + 0.90f * (desiredSatRatio - 1.0f);
                solved.curves.hueVsSat = buildLocalizedHueCurve(
                    preSecHsv.x, 0.5f * protectedRatio, 0.12f, 0.15f, 0.98f);
            }
        }
    }

    // 7. Apply Strength (`0..100%`) interpolation and zero out sub-threshold numerical noise
    ColorGrade blended = baseGrade;
    blended.basic.exposure = cleanZero(strength * solved.basic.exposure);
    blended.basic.contrast = 1.0f + cleanZero(strength * (solved.basic.contrast - 1.0f));
    blended.basic.highlights = cleanZero(strength * solved.basic.highlights);
    blended.basic.shadows = cleanZero(strength * solved.basic.shadows);
    blended.basic.whites = cleanZero(strength * solved.basic.whites);
    blended.basic.blacks = cleanZero(strength * solved.basic.blacks);
    blended.basic.temperature = cleanZero(strength * solved.basic.temperature);
    blended.basic.tint = cleanZero(strength * solved.basic.tint);
    blended.basic.vibrance = cleanZero(strength * solved.basic.vibrance);
    blended.basic.saturation = 1.0f + cleanZero(strength * (solved.basic.saturation - 1.0f));

    auto scaleWheel = [strength](const Vec4& w) noexcept -> Vec4 {
        return Vec4{
            cleanZero(strength * w.x),
            cleanZero(strength * w.y),
            cleanZero(strength * w.z),
            cleanZero(strength * w.w),
        };
    };
    blended.wheels.lift = scaleWheel(solved.wheels.lift);
    blended.wheels.gamma = scaleWheel(solved.wheels.gamma);
    blended.wheels.gain = scaleWheel(solved.wheels.gain);
    blended.wheels.offset = scaleWheel(solved.wheels.offset);
    blended.wheels.lumaMix = isColorWheelsIdentity(blended.wheels) ? 1.0f : solved.wheels.lumaMix;

    blended.curves.masterRgb = blendPrimaryCurve(solved.curves.masterRgb, strength);
    blended.curves.red = blendPrimaryCurve(solved.curves.red, strength);
    blended.curves.green = blendPrimaryCurve(solved.curves.green, strength);
    blended.curves.blue = blendPrimaryCurve(solved.curves.blue, strength);
    blended.curves.hueVsHue = blendSecondaryCurve(solved.curves.hueVsHue, strength);
    blended.curves.hueVsSat = blendSecondaryCurve(solved.curves.hueVsSat, strength);
    blended.curves.hueVsLuma = blendSecondaryCurve(solved.curves.hueVsLuma, strength);
    blended.curves.lumaVsSat = blendSecondaryCurve(solved.curves.lumaVsSat, strength);

    res.usable = true;
    res.grade = std::move(blended);
    return res;
}

} // namespace cutpro::core
