#pragma once

#include <cutpro/core/math/audio_dsp_math.h>
#include <cutpro/core/model/audio_model.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace cutpro::audio {

// Real-time-safe cascaded RBJ Direct Form II Transposed stereo parametric EQ bank.
// - Pre-allocates up to `kMaxBands` (`8`) stereo `double` filter stages inline (zero heap memory).
// - `configure()` and `processBlock()` perform ZERO heap allocations, ZERO locks, and flush
//   denormals / sanitize `NaN`/`Inf` automatically.
class BiquadEQ {
public:
    static constexpr std::size_t kMaxBands = 8;

    BiquadEQ() noexcept = default;

    void reset() noexcept;

    // Updates filter coefficients in-place (recomputes only changed bands; zero heap allocations).
    void configure(std::span<const core::ParametricEqBand> bands,
                   bool eqEnabled,
                   std::uint32_t sampleRate) noexcept;

    // Processes `frameCount` interleaved stereo float32 frames in-place (`frameCount * 2` floats).
    void processBlock(float* interleavedStereo, std::size_t frameCount) noexcept;

    [[nodiscard]] bool hasActiveStages() const noexcept { return activeStageCount_ > 0U; }
    [[nodiscard]] std::size_t activeStageCount() const noexcept { return activeStageCount_; }

private:
    struct Stage {
        core::BiquadCoefficients coeffs{};
        double z1L = 0.0;
        double z2L = 0.0;
        double z1R = 0.0;
        double z2R = 0.0;
    };

    std::array<core::ParametricEqBand, kMaxBands> cachedBands_{};
    std::size_t cachedBandCount_ = 0;
    bool cachedEnabled_ = true;
    std::uint32_t cachedSampleRate_ = 0;

    std::array<Stage, kMaxBands> stages_{};
    std::size_t activeStageCount_ = 0;
};

} // namespace cutpro::audio
