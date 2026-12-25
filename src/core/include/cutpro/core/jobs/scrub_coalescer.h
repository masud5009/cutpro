#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>

namespace cutpro::core {

struct ScrubRequest {
    std::uint64_t generation = 0;
    SequenceId sequenceId;
    RationalTime targetTime{0, Rational{1, 1}};
    std::stop_token stopToken;
};

// Coalesces rapid playhead scrub requests so background decode workers immediately skip
// superseded intermediate timestamps and cancel in-flight stale decodes via `std::stop_token`.
class ScrubCoalescer {
public:
    ScrubCoalescer() = default;

    // Submits a new target playhead position, cancelling any previous active scrub token
    // and overwriting any unstarted pending scrub request. Returns the new monotonic generation.
    std::uint64_t submit(SequenceId sequenceId, RationalTime targetTime);

    // Non-blocking claim of the latest unstarted scrub request (returns std::nullopt if none pending).
    [[nodiscard]] std::optional<ScrubRequest> tryPopLatest();

    // Blocks until an unstarted scrub request is available or returns nullopt on stop or timeout.
    [[nodiscard]] std::optional<ScrubRequest> waitForLatest(
        std::stop_token workerStopToken,
        std::optional<std::chrono::milliseconds> timeout = std::nullopt);

    // True iff `generation` is still the newest submitted scrub request and has not been cancelled.
    [[nodiscard]] bool isCurrent(std::uint64_t generation) const noexcept {
        return generation != 0 &&
               generation == latestGeneration_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t latestGeneration() const noexcept {
        return latestGeneration_.load(std::memory_order_acquire);
    }

    // Cancels any pending or active scrub request.
    void cancelAll();

private:
    mutable std::mutex mutex_;
    std::condition_variable_any cv_;
    std::atomic<std::uint64_t> latestGeneration_{0};
    std::stop_source activeStopSource_{std::nostopstate};
    std::optional<ScrubRequest> pending_;
};

} // namespace cutpro::core
