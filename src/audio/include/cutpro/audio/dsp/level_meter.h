#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace cutpro::audio {

struct BusMeterSnapshot {
    float peakLeftDb = -100.0f;
    float peakRightDb = -100.0f;
    float peakHoldDb = -100.0f;
    float rmsLeftDb = -100.0f;
    float rmsRightDb = -100.0f;
    float momentaryLufs = -100.0f;  // ITU-R BS.1770-4 400 ms sliding K-weighted loudness
    float shortTermLufs = -100.0f;  // ITU-R BS.1770-4 3.0 s sliding K-weighted loudness
    float gainReductionDb = 0.0f;   // Combined Compressor + Limiter gain reduction (positive dB)
    bool clipped = false;           // True if any sample reached >= -0.01 dBFS (`>= 0.9988f`)
};

// Real-time-safe stereo Peak, RMS & ITU-R BS.1770-4 K-Weighted Loudness (`M` 400 ms / `S` 3.0 s LUFS)
// analyzer. Pre-allocates all 100 ms energy ring slots inline; publishes snapshots via lock-free atomics.
// Zero heap allocations, zero locks in `configure()` and `processBlock()`.
class LevelMeter {
public:
    static constexpr std::size_t kShortTermSlots = 30; // 30 x 100 ms = 3.0 s
    static constexpr std::size_t kMomentarySlots = 4;  //  4 x 100 ms = 400 ms
    static constexpr float kSilenceFloorDb = -100.0f;

    LevelMeter() noexcept;

    void reset() noexcept;
    void resetClipAndHold() noexcept;

    void configure(std::uint32_t sampleRate) noexcept;

    void processBlock(const float* interleavedStereo,
                      std::size_t frameCount,
                      float externalGainReductionDb = 0.0f) noexcept;

    [[nodiscard]] BusMeterSnapshot readSnapshot() const noexcept;

private:
    struct KWeightBiquad {
        double b0 = 1.0;
        double b1 = 0.0;
        double b2 = 0.0;
        double a1 = 0.0;
        double a2 = 0.0;
        double z1L = 0.0;
        double z2L = 0.0;
        double z1R = 0.0;
        double z2R = 0.0;

        void resetState() noexcept { z1L = z2L = z1R = z2R = 0.0; }
    };

    std::uint32_t sampleRate_ = 0;
    std::size_t samplesPer100Ms_ = 4800;

    KWeightBiquad stage1PreFilter_{};
    KWeightBiquad stage2RlbHighPass_{};

    // Pre-allocated 100 ms sliding K-weighted stereo mean-square ring (`z_L + z_R`)
    std::array<double, kShortTermSlots> lufsSlotPower_{};
    std::array<double, kMomentarySlots> rmsSlotL_{};
    std::array<double, kMomentarySlots> rmsSlotR_{};
    std::size_t slotWriteIdx_ = 0;
    std::size_t rmsSlotWriteIdx_ = 0;
    std::size_t filledLufsSlots_ = 0;
    std::size_t filledRmsSlots_ = 0;

    double curSlotKPowerSum_ = 0.0;
    double curSlotSqSumL_ = 0.0;
    double curSlotSqSumR_ = 0.0;
    std::size_t curSlotSamples_ = 0;

    float peakHoldLinear_ = 0.0f;
    std::size_t peakHoldCountdownSamples_ = 0;
    std::atomic<bool> resetHoldRequested_{false};

    // Lock-free published meter state
    std::atomic<float> peakLeftDb_{kSilenceFloorDb};
    std::atomic<float> peakRightDb_{kSilenceFloorDb};
    std::atomic<float> peakHoldDb_{kSilenceFloorDb};
    std::atomic<float> rmsLeftDb_{kSilenceFloorDb};
    std::atomic<float> rmsRightDb_{kSilenceFloorDb};
    std::atomic<float> momentaryLufs_{kSilenceFloorDb};
    std::atomic<float> shortTermLufs_{kSilenceFloorDb};
    std::atomic<float> gainReductionDb_{0.0f};
    std::atomic<bool> clipped_{false};
};

} // namespace cutpro::audio
