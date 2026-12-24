#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/color_grade.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace cutpro::core {

// Compact statistics of one ungraded frame: 256-bin luma histogram plus Red/Blue averages used
// to estimate the colour cast. Fixed size, no allocations.
class AutoColorHistogram {
public:
    static constexpr std::size_t kBins = 256U;

    // Adds one gamma-encoded RGB sample (`0..1`); non-finite samples are ignored.
    void addSample(const Vec3& rgb) noexcept;

    [[nodiscard]] std::uint32_t sampleCount() const noexcept { return sampleCount_; }
    // Luma (`0..1`) below which `fraction` of all samples lie.
    [[nodiscard]] float lumaPercentile(double fraction) const noexcept;
    // Average `blue - red` of the plausibly neutral samples (positive = scene looks too cold).
    [[nodiscard]] float estimatedBlueRedCast() const noexcept;

private:
    struct CastAccumulator {
        double blueMinusRed = 0.0;
        std::uint32_t count = 0;
    };

    std::array<std::uint32_t, kBins> luma_{};
    std::uint32_t sampleCount_ = 0;
    CastAccumulator nearNeutral_{};
    CastAccumulator allMidtones_{};
};

// Absolute values for `BasicColorControls` (not deltas): analysing the same source frame twice
// always gives the same grade.
struct AutoColorCorrection {
    bool usable = false; // false for black, blown-out, or flat frames without tonal detail
    float exposure = 0.0f;
    float contrast = 1.0f;
    float temperature = 0.0f;

    // Measured source levels (`0..1` luma)
    float blackPoint = 0.0f;
    float whitePoint = 1.0f;
    float medianLuma = 0.5f;

    [[nodiscard]] friend bool operator==(const AutoColorCorrection&,
                                         const AutoColorCorrection&) noexcept = default;
};

// Solves the exposure and contrast that stretch the measured black/white points, nudges very dark
// or very bright midtones, and picks the temperature that neutralises the average colour cast.
[[nodiscard]] AutoColorCorrection computeAutoColorCorrection(
    const AutoColorHistogram& histogram) noexcept;

// Writes exposure, contrast, and temperature into `grade` and leaves every other control alone.
// Does nothing when `correction.usable` is false.
void applyAutoColorCorrection(ColorGrade& grade, const AutoColorCorrection& correction) noexcept;

} // namespace cutpro::core
