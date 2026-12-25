#pragma once

#include <cutpro/core/time/rational_time.h>

#include <atomic>
#include <cstdint>

namespace cutpro::audio {

// Lock-free atomic master audio clock driving A/V synchronization.
// Tracks exact integer sample position at `sampleRate()` (`48000 Hz` default) so `currentTime()`
// converts to `RationalTime` with zero floating-point drift even on multi-hour timelines.
class MasterAudioClock {
public:
    explicit MasterAudioClock(std::uint32_t sampleRate = 48000) noexcept;

    [[nodiscard]] std::uint32_t sampleRate() const noexcept { return sampleRate_; }

    void play() noexcept;
    void pause() noexcept;
    void seek(const core::RationalTime& targetTime) noexcept;
    void seekSamples(std::int64_t sampleIndex) noexcept;

    // How fast and which way the time runs while it plays: 1 is normal, 2 twice as fast, -1 backwards.
    // 0 counts as 1. A change drops the sound that was mixed ahead, like a seek.
    void setRate(int rate) noexcept;
    [[nodiscard]] int rate() const noexcept { return rate_.load(std::memory_order_acquire); }

    [[nodiscard]] bool isPlaying() const noexcept {
        return playing_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::int64_t currentSample() const noexcept {
        return samplePosition_.load(std::memory_order_acquire);
    }

    [[nodiscard]] core::RationalTime currentTime() const noexcept;

    [[nodiscard]] std::uint64_t seekGeneration() const noexcept {
        return seekGeneration_.load(std::memory_order_acquire);
    }

    // Real-time callback helper: advances `samplePosition_` by `frames` times the rate iff `playing` is true
    // and `seekGeneration()` still equals `expectedGeneration` (so an in-flight audio callback
    // never shifts a concurrent user seek).
    bool advanceSamplesIfGeneration(std::int64_t frames,
                                    std::uint64_t expectedGeneration) noexcept;

private:
    std::uint32_t sampleRate_ = 48000;
    std::atomic<bool> playing_{false};
    std::atomic<int> rate_{1};
    std::atomic<std::int64_t> samplePosition_{0};
    std::atomic<std::uint64_t> seekGeneration_{1};
};

} // namespace cutpro::audio
