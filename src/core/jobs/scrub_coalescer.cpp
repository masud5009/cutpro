#include <cutpro/core/jobs/scrub_coalescer.h>

#include <utility>

namespace cutpro::core {

std::uint64_t ScrubCoalescer::submit(SequenceId sequenceId, RationalTime targetTime) {
    std::uint64_t newGen = 0;
    {
        std::scoped_lock lock(mutex_);
        if (activeStopSource_.stop_possible()) {
            activeStopSource_.request_stop();
        }
        activeStopSource_ = std::stop_source{};

        newGen = latestGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
        pending_ = ScrubRequest{
            newGen,
            std::move(sequenceId),
            targetTime,
            activeStopSource_.get_token(),
        };
    }
    cv_.notify_all();
    return newGen;
}

std::optional<ScrubRequest> ScrubCoalescer::tryPopLatest() {
    std::scoped_lock lock(mutex_);
    if (!pending_.has_value()) {
        return std::nullopt;
    }
    std::optional<ScrubRequest> claimed = std::move(pending_);
    pending_.reset();
    return claimed;
}

std::optional<ScrubRequest> ScrubCoalescer::waitForLatest(
    std::stop_token workerStopToken, std::optional<std::chrono::milliseconds> timeout) {
    std::unique_lock lock(mutex_);
    const auto ready = [this]() { return pending_.has_value(); };
    if (timeout) {
        cv_.wait_for(lock, workerStopToken, *timeout, ready);
    } else {
        cv_.wait(lock, workerStopToken, ready);
    }
    if (!pending_.has_value() || workerStopToken.stop_requested()) {
        return std::nullopt;
    }
    std::optional<ScrubRequest> claimed = std::move(pending_);
    pending_.reset();
    return claimed;
}

void ScrubCoalescer::cancelAll() {
    {
        std::scoped_lock lock(mutex_);
        if (activeStopSource_.stop_possible()) {
            activeStopSource_.request_stop();
        }
        activeStopSource_ = std::stop_source{std::nostopstate};
        latestGeneration_.fetch_add(1, std::memory_order_acq_rel);
        pending_.reset();
    }
    cv_.notify_all();
}

} // namespace cutpro::core
