#include <cutpro/core/time/rational_time.h>

#include <limits>
#include <numeric>

namespace cutpro::core {

RationalTime::RationalTime(std::int64_t value, Rational rate) noexcept {
    if (rate.num > 0 && rate.den > 0) {
        value_ = value;
        rate_ = rate;
    } else {
        value_ = 0;
        rate_ = Rational{1, 1};
    }
}

Result<RationalTime> RationalTime::make(std::int64_t value, Rational rate) noexcept {
    if (rate.num <= 0 || rate.den <= 0) {
        return Err(ErrorCode::InvalidArgument, "RationalTime rate must be strictly positive");
    }
    return RationalTime{value, rate};
}

Result<Rational> RationalTime::toSecondsRational() const noexcept {
    if (!isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid RationalTime rate");
    }
    return Rational{value_, 1}.checkedDiv(rate_);
}

double RationalTime::toSecondsDouble() const noexcept {
    if (!isValid()) {
        return 0.0;
    }
    return (static_cast<double>(value_) * static_cast<double>(rate_.den)) /
           static_cast<double>(rate_.num);
}

Result<RationalTime> RationalTime::rescaledToChecked(Rational targetRate,
                                                     RoundingMode mode) const noexcept {
    if (!isValid() || targetRate.num <= 0 || targetRate.den <= 0) {
        return Err(ErrorCode::InvalidArgument, "Target rate must be strictly positive");
    }
    if (rate_ == targetRate) {
        return *this;
    }
    if (value_ == 0) {
        return RationalTime{0, targetRate};
    }

    // newTicks = value_ * (rate_.den * targetRate.num) / (rate_.num * targetRate.den)
    const auto factor = targetRate.checkedDiv(rate_);
    if (!factor) {
        return Err(factor.error().code, factor.error().message);
    }
    const auto ticks = detail::mulDivRoundSigned(value_, factor.value().num, factor.value().den, mode);
    if (!ticks) {
        return Err(ticks.error().code, ticks.error().message);
    }
    return RationalTime{ticks.value(), targetRate};
}

RationalTime RationalTime::rescaledTo(Rational targetRate, RoundingMode mode) const noexcept {
    return rescaledToChecked(targetRate, mode).valueOr(RationalTime{0, targetRate});
}

std::int64_t RationalTime::toFrameIndex(Rational fps, RoundingMode mode) const noexcept {
    return rescaledTo(fps, mode).value();
}

std::int64_t RationalTime::toSampleIndex(std::int64_t sampleRate, RoundingMode mode) const noexcept {
    if (sampleRate <= 0) {
        return 0;
    }
    return rescaledTo(Rational{sampleRate, 1}, mode).value();
}

Result<RationalTime> RationalTime::checkedAdd(const RationalTime& rhs) const noexcept {
    if (!isValid() || !rhs.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid RationalTime operand in checkedAdd");
    }
    if (rate_ == rhs.rate_) {
        const detail::SignedUInt128 sum = detail::addSigned128(
            detail::SignedUInt128{value_ < 0, detail::UInt128{0, detail::absToU64(value_)}},
            detail::SignedUInt128{rhs.value_ < 0, detail::UInt128{0, detail::absToU64(rhs.value_)}});
        const auto v = detail::signedU128ToInt64(sum.negative, sum.mag);
        if (!v) {
            return Err(v.error().code, v.error().message);
        }
        return RationalTime{v.value(), rate_};
    }

    const auto lhsSec = toSecondsRational();
    const auto rhsSec = rhs.toSecondsRational();
    if (!lhsSec || !rhsSec) {
        return Err(ErrorCode::Overflow, "RationalTime conversion to seconds overflowed");
    }
    const auto sumSec = lhsSec.value().checkedAdd(rhsSec.value());
    if (!sumSec) {
        return Err(sumSec.error().code, sumSec.error().message);
    }

    // Preserve lhs rate if exact, otherwise represent in exact reduced seconds rate {sumSec.den, 1}
    const auto ticksInLhsRate = sumSec.value().checkedMul(rate_);
    if (ticksInLhsRate && ticksInLhsRate.value().den == 1) {
        return RationalTime{ticksInLhsRate.value().num, rate_};
    }
    return RationalTime::fromSecondsRational(sumSec.value());
}

Result<RationalTime> RationalTime::checkedSub(const RationalTime& rhs) const noexcept {
    if (rhs.value_ == std::numeric_limits<std::int64_t>::min()) {
        return Err(ErrorCode::Overflow, "Negating int64_t::min() RationalTime overflows");
    }
    return checkedAdd(RationalTime{-rhs.value_, rhs.rate_});
}

Result<RationalTime> RationalTime::scaledBy(Rational factor, RoundingMode mode) const noexcept {
    if (!isValid() || !factor.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid Rational factor in scaledBy");
    }
    const auto newTicks = detail::mulDivRoundSigned(value_, factor.num, factor.den, mode);
    if (!newTicks) {
        return Err(newTicks.error().code, newTicks.error().message);
    }
    return RationalTime{newTicks.value(), rate_};
}

RationalTime RationalTime::operator-() const noexcept {
    if (value_ == std::numeric_limits<std::int64_t>::min()) {
        return RationalTime{0, rate_};
    }
    return RationalTime{-value_, rate_};
}

RationalTime RationalTime::operator+(const RationalTime& rhs) const noexcept {
    return checkedAdd(rhs).valueOr(RationalTime{0, rate_});
}

RationalTime RationalTime::operator-(const RationalTime& rhs) const noexcept {
    return checkedSub(rhs).valueOr(RationalTime{0, rate_});
}

std::strong_ordering operator<=>(const RationalTime& lhs, const RationalTime& rhs) noexcept {
    if (lhs.rate_ == rhs.rate_) {
        return lhs.value_ <=> rhs.value_;
    }
    // Compare (lhs.value_ * lhs.rate_.den) / lhs.rate_.num vs (rhs.value_ * rhs.rate_.den) / rhs.rate_.num
    const auto lhsSec = lhs.toSecondsRational();
    const auto rhsSec = rhs.toSecondsRational();
    if (lhsSec && rhsSec) {
        return lhsSec.value() <=> rhsSec.value();
    }
    const double ld = lhs.toSecondsDouble();
    const double rd = rhs.toSecondsDouble();
    if (ld < rd) {
        return std::strong_ordering::less;
    }
    if (ld > rd) {
        return std::strong_ordering::greater;
    }
    return std::strong_ordering::equal;
}

} // namespace cutpro::core
