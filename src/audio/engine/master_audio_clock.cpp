#include <cutpro/audio/engine/master_audio_clock.h>

#include <algorithm>

namespace cutpro::audio {

MasterAudioClock::MasterAudioClock(std::uint32_t sampleRate) noexcept
    : sampleRate_(std::max<std::uint32_t>(1, sampleRate)) {}

void MasterAudioClock::play() noexcept {
    playing_.store(true, std::memory_order_release);
}

void MasterAudioClock::pause() noexcept {
    playing_.store(false, std::memory_order_release);
}

void MasterAudioClock::seek(const core::RationalTime& targetTime) noexcept {
    if (!targetTime.isValid() || targetTime.isNegative()) {
        seekSamples(0);
        return;
    }
    const std::int64_t sampleIdx =
        targetTime.toSampleIndex(static_cast<std::int64_t>(sampleRate_), core::RoundingMode::Nearest);
    seekSamples(std::max<std::int64_t>(0, sampleIdx));
}

void MasterAudioClock::seekSamples(std::int64_t sampleIndex) noexcept {
    const std::int64_t clamped = std::max<std::int64_t>(0, sampleIndex);
    // Bump generation around sample update so readers/callbacks detect the discontinuity cleanly
    seekGeneration_.fetch_add(1, std::memory_order_acq_rel);
    samplePosition_.store(clamped, std::memory_order_release);
    seekGeneration_.fetch_add(1, std::memory_order_acq_rel);
}

void MasterAudioClock::setRate(int rate) noexcept {
    const int next = rate == 0 ? 1 : rate;
    if (rate_.load(std::memory_order_acquire) == next) {
        return;
    }
    seekGeneration_.fetch_add(1, std::memory_order_acq_rel);
    rate_.store(next, std::memory_order_release);
    seekGeneration_.fetch_add(1, std::memory_order_acq_rel);
}

core::RationalTime MasterAudioClock::currentTime() const noexcept {
    const std::int64_t samples = samplePosition_.load(std::memory_order_acquire);
    return core::RationalTime::fromSamples(samples, static_cast<std::int64_t>(sampleRate_));
}

bool MasterAudioClock::advanceSamplesIfGeneration(std::int64_t frames,
                                                  std::uint64_t expectedGeneration) noexcept {
    if (frames <= 0 || !playing_.load(std::memory_order_acquire)) {
        return false;
    }
    if (seekGeneration_.load(std::memory_order_acquire) != expectedGeneration) {
        return false;
    }

    const std::int64_t step = frames * rate_.load(std::memory_order_acquire);
    std::int64_t cur = samplePosition_.load(std::memory_order_relaxed);
    while (seekGeneration_.load(std::memory_order_acquire) == expectedGeneration) {
        if (samplePosition_.compare_exchange_weak(
                cur, std::max<std::int64_t>(0, cur + step), std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

} // namespace cutpro::audio
