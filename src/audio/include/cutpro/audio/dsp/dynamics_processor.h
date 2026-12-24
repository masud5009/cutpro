#pragma once

#include <cutpro/core/model/audio_model.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace cutpro::audio {

// Stereo-linked soft-knee VCA dynamics compressor with decoupled peak rectifier + exact
// exponential attack/release gain-smoothing ballistics and lock-free `gainReductionDb()` readout.
// Zero heap allocations, zero locks in `configure()` and `processBlock()`.
class DynamicsCompressor {
public:
    DynamicsCompressor() noexcept = default;

    void reset() noexcept;

    void configure(const core::CompressorSettings& settings,
                   std::uint32_t sampleRate) noexcept;

    void processBlock(float* interleavedStereo, std::size_t frameCount) noexcept;

    // Positive dB of attenuation currently applied (e.g., `+13.5` when attenuating by `-13.5 dB`).
    [[nodiscard]] float gainReductionDb() const noexcept {
        return gainReductionDb_.load(std::memory_order_relaxed);
    }

    // Pure static gain-computer helper (returns negative or zero dB gain change for `inputLevelDb`).
    [[nodiscard]] static float computeStaticGainChangeDb(float inputLevelDb,
                                                         float thresholdDb,
                                                         float ratio,
                                                         float kneeDb) noexcept;

private:
    core::CompressorSettings settings_{};
    std::uint32_t sampleRate_ = 0;

    float peakRectifierDecay_ = 0.997f;
    float attackCoeff_ = 0.99f;
    float releaseCoeff_ = 0.999f;
    float makeupLinear_ = 1.0f;

    float peakEnvLinear_ = 0.0f;
    float smoothedGainChangeDb_ = 0.0f; // <= 0.0f
    std::atomic<float> gainReductionDb_{0.0f};
};

// Zero-overshoot stereo-linked brickwall peak limiter enforcing `ceilingDb` cleanly.
// Instantaneous transient capture prevents digital clipping (`> ceilingDb`) with smooth
// exponential release recovery and lock-free `gainReductionDb()` readout.
class BrickwallLimiter {
public:
    BrickwallLimiter() noexcept = default;

    void reset() noexcept;

    void configure(const core::LimiterSettings& settings,
                   std::uint32_t sampleRate) noexcept;

    void processBlock(float* interleavedStereo, std::size_t frameCount) noexcept;

    [[nodiscard]] float gainReductionDb() const noexcept {
        return gainReductionDb_.load(std::memory_order_relaxed);
    }

private:
    core::LimiterSettings settings_{};
    std::uint32_t sampleRate_ = 0;

    float ceilingLinear_ = 0.8912509f; // -1.0 dBFS default
    float releaseCoeff_ = 0.9995f;
    float envGain_ = 1.0f;
    std::atomic<float> gainReductionDb_{0.0f};
};

// Lowers a signal while a separate key signal is above a threshold, with a short hold so that
// pauses between words do not make the level jump. Zero heap allocations, zero locks.
class SidechainDucker {
public:
    void reset() noexcept;

    // `keyPower` holds one mean-square value per frame.
    void processBlock(float* interleavedStereo,
                      const float* keyPower,
                      std::size_t frameCount,
                      const core::DuckingSettings& settings,
                      std::uint32_t sampleRate) noexcept;

    [[nodiscard]] float gainReductionDb() const noexcept { return reductionDb_; }

private:
    float keyEnvelope_ = 0.0f;
    float reductionDb_ = 0.0f;
    std::uint32_t holdLeft_ = 0;
};

} // namespace cutpro::audio
