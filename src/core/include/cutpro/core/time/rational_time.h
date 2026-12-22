#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/rational.h>

#include <compare>
#include <cstdint>

namespace cutpro::core {

class RationalTime {
public:
    constexpr RationalTime() noexcept = default;
    RationalTime(std::int64_t value, Rational rate) noexcept;

    [[nodiscard]] static Result<RationalTime> make(std::int64_t value, Rational rate) noexcept;

    [[nodiscard]] static RationalTime fromFrames(std::int64_t frameIndex, Rational fps) noexcept {
        return RationalTime{frameIndex, fps};
    }

    [[nodiscard]] static RationalTime fromSamples(std::int64_t sampleIndex,
                                                  std::int64_t sampleRate) noexcept {
        return RationalTime{sampleIndex, Rational{sampleRate, 1}};
    }

    [[nodiscard]] static RationalTime fromSecondsRational(Rational seconds) noexcept {
        return RationalTime{seconds.num, Rational{seconds.den, 1}};
    }

    [[nodiscard]] constexpr std::int64_t value() const noexcept { return value_; }
    [[nodiscard]] constexpr Rational rate() const noexcept { return rate_; }
    [[nodiscard]] constexpr bool isValid() const noexcept { return rate_.num > 0 && rate_.den > 0; }
    [[nodiscard]] constexpr bool isZero() const noexcept { return value_ == 0; }
    [[nodiscard]] constexpr bool isNegative() const noexcept { return value_ < 0; }

    [[nodiscard]] Result<Rational> toSecondsRational() const noexcept;
    [[nodiscard]] double toSecondsDouble() const noexcept;

    [[nodiscard]] Result<RationalTime> rescaledToChecked(
        Rational targetRate,
        RoundingMode mode = RoundingMode::Nearest) const noexcept;

    [[nodiscard]] RationalTime rescaledTo(Rational targetRate,
                                          RoundingMode mode = RoundingMode::Nearest) const noexcept;

    [[nodiscard]] std::int64_t toFrameIndex(Rational fps,
                                            RoundingMode mode = RoundingMode::Floor) const noexcept;

    [[nodiscard]] std::int64_t toSampleIndex(
        std::int64_t sampleRate,
        RoundingMode mode = RoundingMode::Nearest) const noexcept;

    [[nodiscard]] Result<RationalTime> checkedAdd(const RationalTime& rhs) const noexcept;
    [[nodiscard]] Result<RationalTime> checkedSub(const RationalTime& rhs) const noexcept;
    [[nodiscard]] Result<RationalTime> scaledBy(
        Rational factor,
        RoundingMode mode = RoundingMode::Nearest) const noexcept;

    [[nodiscard]] RationalTime operator-() const noexcept;
    [[nodiscard]] RationalTime operator+(const RationalTime& rhs) const noexcept;
    [[nodiscard]] RationalTime operator-(const RationalTime& rhs) const noexcept;

    [[nodiscard]] friend std::strong_ordering operator<=>(const RationalTime& lhs,
                                                          const RationalTime& rhs) noexcept;
    [[nodiscard]] friend bool operator==(const RationalTime& lhs,
                                         const RationalTime& rhs) noexcept {
        return (lhs <=> rhs) == std::strong_ordering::equal;
    }

private:
    std::int64_t value_ = 0;
    Rational rate_{1, 1};
};

} // namespace cutpro::core
