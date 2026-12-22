#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <algorithm>
#include <optional>

namespace cutpro::core {

// Half-open interval [start, start + duration) where duration >= 0
class TimeRange {
public:
    constexpr TimeRange() noexcept = default;

    TimeRange(RationalTime start, RationalTime duration) noexcept
        : start_(start),
          duration_(duration.isNegative() ? RationalTime{0, duration.rate()} : duration) {}

    [[nodiscard]] static Result<TimeRange> make(RationalTime start,
                                                RationalTime duration) noexcept {
        if (!start.isValid() || !duration.isValid()) {
            return Err(ErrorCode::InvalidArgument, "TimeRange requires valid RationalTime values");
        }
        if (duration.isNegative()) {
            return Err(ErrorCode::InvalidArgument, "TimeRange duration cannot be negative");
        }
        return TimeRange{start, duration};
    }

    [[nodiscard]] static Result<TimeRange> fromStartEnd(RationalTime start,
                                                        RationalTime endExclusive) noexcept {
        const auto dur = endExclusive.checkedSub(start);
        if (!dur) {
            return Err(dur.error().code, dur.error().message);
        }
        return make(start, dur.value());
    }

    [[nodiscard]] constexpr RationalTime start() const noexcept { return start_; }
    [[nodiscard]] constexpr RationalTime duration() const noexcept { return duration_; }
    [[nodiscard]] RationalTime end() const noexcept { return start_ + duration_; }
    [[nodiscard]] constexpr bool empty() const noexcept { return duration_.isZero(); }

    [[nodiscard]] bool contains(const RationalTime& time) const noexcept {
        return time >= start_ && time < end();
    }

    [[nodiscard]] bool contains(const TimeRange& other) const noexcept {
        return other.start_ >= start_ && other.end() <= end();
    }

    [[nodiscard]] bool overlaps(const TimeRange& other) const noexcept {
        return start_ < other.end() && other.start_ < end();
    }

    [[nodiscard]] std::optional<TimeRange> intersected(const TimeRange& other) const noexcept {
        const RationalTime maxStart = std::max(start_, other.start_);
        const RationalTime minEnd = std::min(end(), other.end());
        if (minEnd <= maxStart) {
            return std::nullopt;
        }
        return TimeRange{maxStart, minEnd - maxStart};
    }

    [[nodiscard]] RationalTime clamped(const RationalTime& time) const noexcept {
        if (time < start_) {
            return start_;
        }
        const RationalTime endTime = end();
        if (time > endTime) {
            return endTime;
        }
        return time;
    }

    [[nodiscard]] friend bool operator==(const TimeRange& lhs, const TimeRange& rhs) noexcept {
        return lhs.start_ == rhs.start_ && lhs.duration_ == rhs.duration_;
    }

private:
    RationalTime start_{0, Rational{1, 1}};
    RationalTime duration_{0, Rational{1, 1}};
};

} // namespace cutpro::core
