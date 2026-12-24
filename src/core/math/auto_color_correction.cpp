#include <cutpro/core/math/auto_color_correction.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

namespace {

// Display levels the measured black and white points are stretched to
constexpr float kTargetBlack = 0.02f;
constexpr float kTargetWhite = 0.95f;
constexpr double kClipFraction = 0.005;
constexpr float kMinTonalRange = 0.03f;

constexpr float kMaxExposure = 2.5f;
constexpr float kMinContrast = 0.8f;
constexpr float kMaxContrast = 1.8f;
constexpr float kMaxTemperature = 0.6f;

// Channel gains of `temperature` in the Basic stage (`color_grade.frag`)
constexpr float kTempRedBlue = 0.18f;
constexpr float kTempLuma = 0.18f * 0.2126f + 0.02f * 0.7152f - 0.18f * 0.0722f;

[[nodiscard]] float zeroIfTiny(float v) noexcept {
    return std::abs(v) < 0.02f ? 0.0f : v;
}

} // namespace

void AutoColorHistogram::addSample(const Vec3& rgb) noexcept {
    if (!std::isfinite(rgb.x) || !std::isfinite(rgb.y) || !std::isfinite(rgb.z)) {
        return;
    }
    const float r = std::clamp(rgb.x, 0.0f, 1.0f);
    const float g = std::clamp(rgb.y, 0.0f, 1.0f);
    const float b = std::clamp(rgb.z, 0.0f, 1.0f);
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;

    ++luma_[std::min(static_cast<std::size_t>(y * 255.0f + 0.5f), kBins - 1U)];
    ++sampleCount_;

    // Shadows are too noisy and clipped highlights too neutral to reveal a colour cast
    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    if (y < 0.05f || maxC > 0.98f) {
        return;
    }
    allMidtones_.blueMinusRed += static_cast<double>(b - r);
    ++allMidtones_.count;
    if ((maxC - minC) < 0.35f * maxC) {
        nearNeutral_.blueMinusRed += static_cast<double>(b - r);
        ++nearNeutral_.count;
    }
}

float AutoColorHistogram::lumaPercentile(double fraction) const noexcept {
    if (sampleCount_ == 0U) {
        return 0.0f;
    }
    const double target = std::clamp(fraction, 0.0, 1.0) * static_cast<double>(sampleCount_);
    double seen = 0.0;
    for (std::size_t i = 0; i < kBins; ++i) {
        seen += static_cast<double>(luma_[i]);
        if (seen > target) {
            return static_cast<float>(i) / 255.0f;
        }
    }
    return 1.0f;
}

float AutoColorHistogram::estimatedBlueRedCast() const noexcept {
    // Grey-world estimate on samples that are plausibly neutral. When hardly any are (a strong
    // cast, or a saturated subject), use every midtone at half strength.
    if (nearNeutral_.count > 0U && nearNeutral_.count >= sampleCount_ / 20U) {
        return static_cast<float>(nearNeutral_.blueMinusRed / nearNeutral_.count);
    }
    if (allMidtones_.count > 0U && allMidtones_.count >= sampleCount_ / 20U) {
        return static_cast<float>(0.5 * allMidtones_.blueMinusRed / allMidtones_.count);
    }
    return 0.0f;
}

AutoColorCorrection computeAutoColorCorrection(const AutoColorHistogram& histogram) noexcept {
    AutoColorCorrection out;
    if (histogram.sampleCount() == 0U) {
        return out;
    }
    out.blackPoint = histogram.lumaPercentile(kClipFraction);
    out.whitePoint = histogram.lumaPercentile(1.0 - kClipFraction);
    out.medianLuma = histogram.lumaPercentile(0.5);
    if (out.whitePoint - out.blackPoint < kMinTonalRange) {
        return out;
    }
    out.usable = true;

    // White balance runs first in the shader, so levels are solved on the balanced luma
    out.temperature = zeroIfTiny(std::clamp(
        histogram.estimatedBlueRedCast() / (2.0f * kTempRedBlue), -kMaxTemperature, kMaxTemperature));
    const float lumaShift = out.temperature * kTempLuma;
    const float black = std::max(0.0f, out.blackPoint + lumaShift);
    const float white = out.whitePoint + lumaShift;
    const float median = std::max(0.0f, out.medianLuma + lumaShift);

    // Never lift true blacks or pull down whites that already reach the ends of the range
    const float targetBlack = std::min(kTargetBlack, black);
    const float targetWhite = std::max(kTargetWhite, std::min(white, 1.0f));

    // Shader: `out = (in * gain - 0.5) * contrast + 0.5`. Two points give gain and contrast.
    const float slope = (targetWhite - targetBlack) / (white - black);
    const float idealContrast = 2.0f * (slope * black + 0.5f - targetBlack);
    const float contrast = std::clamp(idealContrast, kMinContrast, kMaxContrast);
    float gain = slope / contrast;
    if (contrast != idealContrast) {
        // Contrast hit its limit: centre the tonal range instead of matching both ends
        const float mid = 0.5f * (black + white);
        const float targetMid = 0.5f * (targetBlack + targetWhite);
        gain = ((targetMid - 0.5f) / contrast + 0.5f) / mid;
    }
    float exposure = std::log2(std::max(gain, 0.01f));

    // Full-range frames can still be too dark or too bright overall. Small steps only, because
    // moving the midtones with exposure costs highlight or shadow detail.
    const float stretchedMedian =
        std::clamp((median * gain - 0.5f) * contrast + 0.5f, 0.01f, 1.0f);
    if (stretchedMedian < 0.25f) {
        exposure += std::min(0.5f * std::log2(0.25f / stretchedMedian), 0.4f);
    } else if (stretchedMedian > 0.70f) {
        exposure -= std::min(std::log2(stretchedMedian / 0.70f), 0.5f);
    }

    out.exposure = zeroIfTiny(std::clamp(exposure, -kMaxExposure, kMaxExposure));
    out.contrast = 1.0f + zeroIfTiny(contrast - 1.0f);
    return out;
}

void applyAutoColorCorrection(ColorGrade& grade, const AutoColorCorrection& correction) noexcept {
    if (!correction.usable) {
        return;
    }
    grade.basic.exposure = correction.exposure;
    grade.basic.contrast = correction.contrast;
    grade.basic.temperature = correction.temperature;
}

} // namespace cutpro::core
