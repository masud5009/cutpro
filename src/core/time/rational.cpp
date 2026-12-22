#include <cutpro/core/time/rational.h>

#include <cmath>
#include <limits>
#include <numeric>

namespace cutpro::core {

namespace {

[[nodiscard]] std::uint64_t gcdU128AndU64(detail::UInt128 a, std::uint64_t b) noexcept {
    if (b == 0) {
        return a.hi == 0 ? a.lo : 1ULL;
    }
    const std::uint64_t rem = detail::divModU128ByU64(a, b).rem;
    return std::gcd(b, rem);
}

[[nodiscard]] Result<Rational> reduceSigned128OverU128(detail::SignedUInt128 num,
                                                       detail::UInt128 den) noexcept {
    if (den == detail::UInt128{0, 0}) {
        return Err(ErrorCode::DivideByZero, "Zero denominator in rational reduction");
    }
    if (num.mag == detail::UInt128{0, 0}) {
        return Rational{0, 1};
    }

    if (den.hi == 0) {
        const std::uint64_t g = gcdU128AndU64(num.mag, den.lo);
        const detail::UInt128 redNum =
            (g > 1ULL) ? detail::divModU128ByU64(num.mag, g).quot : num.mag;
        const std::uint64_t redDen = den.lo / g;

        constexpr auto kMaxInt64 = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        if (redDen > kMaxInt64) {
            return Err(ErrorCode::Overflow, "Reduced rational denominator overflows int64_t");
        }
        const auto signedNum = detail::signedU128ToInt64(num.negative, redNum);
        if (!signedNum) {
            return Err(signedNum.error().code, signedNum.error().message);
        }
        return Rational{signedNum.value(), static_cast<std::int64_t>(redDen)};
    }

    return Err(ErrorCode::Overflow, "128-bit rational denominator overflows int64_t");
}

} // namespace

Rational::Rational(std::int64_t numerator, std::int64_t denominator) noexcept {
    const auto res = make(numerator, denominator);
    if (res) {
        num = res.value().num;
        den = res.value().den;
    } else {
        num = 0;
        den = 1;
    }
}

Result<Rational> Rational::make(std::int64_t numerator, std::int64_t denominator) noexcept {
    if (denominator == 0) {
        return Err(ErrorCode::DivideByZero, "Rational denominator cannot be zero");
    }
    if (numerator == 0) {
        return Rational{};
    }

    const bool negative = (numerator < 0) != (denominator < 0);
    std::uint64_t uNum = detail::absToU64(numerator);
    std::uint64_t uDen = detail::absToU64(denominator);

    const std::uint64_t g = std::gcd(uNum, uDen);
    uNum /= g;
    uDen /= g;

    constexpr auto kMaxInt64 = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (uDen > kMaxInt64) {
        return Err(ErrorCode::Overflow, "Normalized denominator exceeds int64_t::max()");
    }
    const auto signedNum = detail::signedU128ToInt64(negative, detail::UInt128{0, uNum});
    if (!signedNum) {
        return Err(signedNum.error().code, signedNum.error().message);
    }

    Rational out;
    out.num = signedNum.value();
    out.den = static_cast<std::int64_t>(uDen);
    return out;
}

Result<Rational> Rational::fromDouble(double value, std::int64_t maxDenominator) noexcept {
    if (!std::isfinite(value) || maxDenominator <= 0) {
        return Err(ErrorCode::InvalidArgument, "Invalid input to Rational::fromDouble");
    }
    if (value == 0.0) {
        return Rational{0, 1};
    }

    const bool neg = value < 0.0;
    const double absVal = std::abs(value);

    // Continued-fraction convergent search bounded by maxDenominator
    std::int64_t p0 = 0;
    std::int64_t q0 = 1;
    std::int64_t p1 = 1;
    std::int64_t q1 = 0;
    double x = absVal;

    for (int iter = 0; iter < 64; ++iter) {
        const double floorX = std::floor(x);
        if (floorX > static_cast<double>(std::numeric_limits<std::int64_t>::max() / 2)) {
            break;
        }
        const auto a = static_cast<std::int64_t>(floorX);

        const detail::UInt128 nextQ128 = detail::addU128(
            detail::mulU64(static_cast<std::uint64_t>(a), static_cast<std::uint64_t>(q1)),
            detail::UInt128{0, static_cast<std::uint64_t>(q0)});
        if (nextQ128.hi != 0 ||
            nextQ128.lo > static_cast<std::uint64_t>(maxDenominator)) {
            break;
        }

        const detail::UInt128 nextP128 = detail::addU128(
            detail::mulU64(static_cast<std::uint64_t>(a), static_cast<std::uint64_t>(p1)),
            detail::UInt128{0, static_cast<std::uint64_t>(p0)});
        if (nextP128.hi != 0 ||
            nextP128.lo > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            break;
        }

        p0 = p1;
        q0 = q1;
        p1 = static_cast<std::int64_t>(nextP128.lo);
        q1 = static_cast<std::int64_t>(nextQ128.lo);

        const double frac = x - floorX;
        if (frac < 1e-12) {
            break;
        }
        x = 1.0 / frac;
    }

    if (q1 <= 0) {
        return Err(ErrorCode::Overflow, "Rational::fromDouble failed to converge");
    }
    return make(neg ? -p1 : p1, q1);
}

Result<Rational> Rational::checkedAdd(const Rational& rhs) const noexcept {
    if (!isValid() || !rhs.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid Rational operand in checkedAdd");
    }
    const std::uint64_t uDen1 = static_cast<std::uint64_t>(den);
    const std::uint64_t uDen2 = static_cast<std::uint64_t>(rhs.den);
    const std::uint64_t g = std::gcd(uDen1, uDen2);

    const auto d2OverG = static_cast<std::int64_t>(uDen2 / g);
    const auto d1OverG = static_cast<std::int64_t>(uDen1 / g);

    const detail::SignedUInt128 term1 = detail::mulSigned64(num, d2OverG);
    const detail::SignedUInt128 term2 = detail::mulSigned64(rhs.num, d1OverG);
    const detail::SignedUInt128 sumNum = detail::addSigned128(term1, term2);
    const detail::UInt128 commonDen = detail::mulU64(uDen1, uDen2 / g);

    return reduceSigned128OverU128(sumNum, commonDen);
}

Result<Rational> Rational::checkedSub(const Rational& rhs) const noexcept {
    if (rhs.num == std::numeric_limits<std::int64_t>::min()) {
        const std::uint64_t uDen1 = static_cast<std::uint64_t>(den);
        const std::uint64_t uDen2 = static_cast<std::uint64_t>(rhs.den);
        const std::uint64_t g = std::gcd(uDen1, uDen2);
        const detail::SignedUInt128 term1 =
            detail::mulSigned64(num, static_cast<std::int64_t>(uDen2 / g));
        const detail::SignedUInt128 term2{
            false, detail::mulU64(detail::absToU64(rhs.num), uDen1 / g)};
        const detail::SignedUInt128 sumNum = detail::addSigned128(term1, term2);
        const detail::UInt128 commonDen = detail::mulU64(uDen1, uDen2 / g);
        return reduceSigned128OverU128(sumNum, commonDen);
    }
    return checkedAdd(Rational{-rhs.num, rhs.den});
}

Result<Rational> Rational::checkedMul(const Rational& rhs) const noexcept {
    if (!isValid() || !rhs.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid Rational operand in checkedMul");
    }
    if (num == 0 || rhs.num == 0) {
        return Rational{0, 1};
    }

    const bool negative = (num < 0) != (rhs.num < 0);
    std::uint64_t n1 = detail::absToU64(num);
    std::uint64_t d1 = static_cast<std::uint64_t>(den);
    std::uint64_t n2 = detail::absToU64(rhs.num);
    std::uint64_t d2 = static_cast<std::uint64_t>(rhs.den);

    const std::uint64_t g1 = std::gcd(n1, d2);
    n1 /= g1;
    d2 /= g1;

    const std::uint64_t g2 = std::gcd(n2, d1);
    n2 /= g2;
    d1 /= g2;

    const detail::UInt128 prodNum = detail::mulU64(n1, n2);
    const detail::UInt128 prodDen = detail::mulU64(d1, d2);
    return reduceSigned128OverU128(detail::SignedUInt128{negative, prodNum}, prodDen);
}

Result<Rational> Rational::checkedDiv(const Rational& rhs) const noexcept {
    const auto inv = rhs.inverted();
    if (!inv) {
        return inv;
    }
    return checkedMul(inv.value());
}

Result<Rational> Rational::inverted() const noexcept {
    if (num == 0) {
        return Err(ErrorCode::DivideByZero, "Cannot invert zero Rational");
    }
    return make(den, num);
}

Result<std::int64_t> Rational::rescaleToTicks(std::int64_t targetDenominator,
                                              RoundingMode mode) const noexcept {
    if (targetDenominator <= 0) {
        return Err(ErrorCode::InvalidArgument, "targetDenominator must be positive");
    }
    return detail::mulDivRoundSigned(num, targetDenominator, den, mode);
}

Rational Rational::operator-() const noexcept {
    const auto res = Rational{0, 1}.checkedSub(*this);
    return res.valueOr(Rational{0, 1});
}

Rational Rational::operator+(const Rational& rhs) const noexcept {
    return checkedAdd(rhs).valueOr(Rational{0, 1});
}

Rational Rational::operator-(const Rational& rhs) const noexcept {
    return checkedSub(rhs).valueOr(Rational{0, 1});
}

Rational Rational::operator*(const Rational& rhs) const noexcept {
    return checkedMul(rhs).valueOr(Rational{0, 1});
}

Rational Rational::operator/(const Rational& rhs) const noexcept {
    return checkedDiv(rhs).valueOr(Rational{0, 1});
}

} // namespace cutpro::core
