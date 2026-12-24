#include <cutpro/audio/dsp/biquad_eq.h>

#include <algorithm>
#include <cmath>

namespace cutpro::audio {

namespace {

inline double flushDenormal(double v) noexcept {
    return (std::abs(v) < 1e-20) ? 0.0 : v;
}

} // namespace

void BiquadEQ::reset() noexcept {
    for (Stage& s : stages_) {
        s.z1L = 0.0;
        s.z2L = 0.0;
        s.z1R = 0.0;
        s.z2R = 0.0;
    }
}

void BiquadEQ::configure(std::span<const core::ParametricEqBand> bands,
                         bool eqEnabled,
                         std::uint32_t sampleRate) noexcept {
    const std::size_t clampedCount = std::min<std::size_t>(bands.size(), kMaxBands);
    bool unchanged = (eqEnabled == cachedEnabled_) && (sampleRate == cachedSampleRate_) &&
                     (clampedCount == cachedBandCount_);
    if (unchanged) {
        for (std::size_t i = 0; i < clampedCount; ++i) {
            if (!(cachedBands_[i] == bands[i])) {
                unchanged = false;
                break;
            }
        }
        if (unchanged) {
            return;
        }
    }

    cachedEnabled_ = eqEnabled;
    cachedSampleRate_ = sampleRate;
    cachedBandCount_ = clampedCount;
    for (std::size_t i = 0; i < clampedCount; ++i) {
        cachedBands_[i] = bands[i];
    }

    if (!eqEnabled || sampleRate < 1000U || clampedCount == 0U) {
        activeStageCount_ = 0;
        return;
    }

    std::size_t writeIdx = 0;
    const auto srDouble = static_cast<double>(sampleRate);
    for (std::size_t i = 0; i < clampedCount; ++i) {
        const core::BiquadCoefficients c =
            core::computeRbjBiquadCoefficients(bands[i], srDouble);
        if (!c.isIdentity) {
            stages_[writeIdx].coeffs = c;
            ++writeIdx;
        }
    }

    // Clear state on any newly deactivated tail stages
    for (std::size_t i = writeIdx; i < activeStageCount_; ++i) {
        stages_[i].z1L = 0.0;
        stages_[i].z2L = 0.0;
        stages_[i].z1R = 0.0;
        stages_[i].z2R = 0.0;
    }
    activeStageCount_ = writeIdx;
}

void BiquadEQ::processBlock(float* interleavedStereo, std::size_t frameCount) noexcept {
    if (interleavedStereo == nullptr || frameCount == 0U || activeStageCount_ == 0U) {
        return;
    }

    for (std::size_t sIdx = 0; sIdx < activeStageCount_; ++sIdx) {
        Stage& st = stages_[sIdx];
        const double b0 = st.coeffs.b0;
        const double b1 = st.coeffs.b1;
        const double b2 = st.coeffs.b2;
        const double a1 = st.coeffs.a1;
        const double a2 = st.coeffs.a2;

        double z1L = st.z1L;
        double z2L = st.z2L;
        double z1R = st.z1R;
        double z2R = st.z2R;

        for (std::size_t i = 0; i < frameCount; ++i) {
            const float rawL = interleavedStereo[i * 2U + 0];
            const float rawR = interleavedStereo[i * 2U + 1];
            const double xL = std::isfinite(rawL) ? static_cast<double>(rawL) : 0.0;
            const double xR = std::isfinite(rawR) ? static_cast<double>(rawR) : 0.0;

            const double yL = b0 * xL + z1L;
            z1L = b1 * xL - a1 * yL + z2L;
            z2L = b2 * xL - a2 * yL;

            const double yR = b0 * xR + z1R;
            z1R = b1 * xR - a1 * yR + z2R;
            z2R = b2 * xR - a2 * yR;

            interleavedStereo[i * 2U + 0] =
                std::isfinite(yL) ? static_cast<float>(yL) : 0.0f;
            interleavedStereo[i * 2U + 1] =
                std::isfinite(yR) ? static_cast<float>(yR) : 0.0f;
        }

        if (!std::isfinite(z1L) || !std::isfinite(z2L) || !std::isfinite(z1R) ||
            !std::isfinite(z2R)) {
            st.z1L = st.z2L = st.z1R = st.z2R = 0.0;
        } else {
            st.z1L = flushDenormal(z1L);
            st.z2L = flushDenormal(z2L);
            st.z1R = flushDenormal(z1R);
            st.z2R = flushDenormal(z2R);
        }
    }
}

} // namespace cutpro::audio
