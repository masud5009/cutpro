#pragma once

#include <cutpro/core/result.h>

#include <compare>
#include <cstdint>
#include <limits>

namespace cutpro::core {

enum class RoundingMode : std::uint8_t {
    Floor = 0,
    Nearest = 1,
    Ceil = 2,
};

namespace detail {

struct UInt128 {
    std::uint64_t hi = 0;
    std::uint64_t lo = 0;

    [[nodiscard]] constexpr friend std::strong_ordering operator<=>(const UInt128& a,
                                                                    const UInt128& b) noexcept {
        if (auto cmp = a.hi <=> b.hi; cmp != 0) {
            return cmp;
        }
        return a.lo <=> b.lo;
    }

    [[nodiscard]] constexpr friend bool operator==(const UInt128& a,
                                                   const UInt128& b) noexcept = default;
};

struct SignedUInt128 {
    bool negative = false;
    UInt128 mag{};
};

struct DivModU128 {
    UInt128 quot{};
    std::uint64_t rem = 0;
};

[[nodiscard]] constexpr std::uint64_t absToU64(std::int64_t x) noexcept {
    return x >= 0 ? static_cast<std::uint64_t>(x) : (0ULL - static_cast<std::uint64_t>(x));
}

[[nodiscard]] constexpr UInt128 addU128(UInt128 a, UInt128 b) noexcept {
    const std::uint64_t lo = a.lo + b.lo;
    const std::uint64_t carry = (lo < a.lo) ? 1ULL : 0ULL;
    return UInt128{a.hi + b.hi + carry, lo};
}

[[nodiscard]] constexpr UInt128 subU128(UInt128 a, UInt128 b) noexcept {
    const std::uint64_t borrow = (a.lo < b.lo) ? 1ULL : 0ULL;
    return UInt128{a.hi - b.hi - borrow, a.lo - b.lo};
}

[[nodiscard]] constexpr UInt128 mulU64(std::uint64_t a, std::uint64_t b) noexcept {
    const std::uint64_t aLo = a & 0xFFFFFFFFULL;
    const std::uint64_t aHi = a >> 32U;
    const std::uint64_t bLo = b & 0xFFFFFFFFULL;
    const std::uint64_t bHi = b >> 32U;

    const std::uint64_t p0 = aLo * bLo;
    const std::uint64_t p1 = aLo * bHi;
    const std::uint64_t p2 = aHi * bLo;
    const std::uint64_t p3 = aHi * bHi;

    const std::uint64_t mid1 = (p0 >> 32U) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
    const std::uint64_t hi = p3 + (p1 >> 32U) + (p2 >> 32U) + (mid1 >> 32U);
    const std::uint64_t lo = (p0 & 0xFFFFFFFFULL) | (mid1 << 32U);
    return UInt128{hi, lo};
}

[[nodiscard]] constexpr SignedUInt128 mulSigned64(std::int64_t a, std::int64_t b) noexcept {
    if (a == 0 || b == 0) {
        return SignedUInt128{false, UInt128{0, 0}};
    }
    const bool neg = (a < 0) != (b < 0);
    return SignedUInt128{neg, mulU64(absToU64(a), absToU64(b))};
}

[[nodiscard]] constexpr SignedUInt128 addSigned128(SignedUInt128 a, SignedUInt128 b) noexcept {
    if (a.mag == UInt128{0, 0}) {
        return b;
    }
    if (b.mag == UInt128{0, 0}) {
        return a;
    }
    if (a.negative == b.negative) {
        return SignedUInt128{a.negative, addU128(a.mag, b.mag)};
    }
    if (a.mag == b.mag) {
        return SignedUInt128{false, UInt128{0, 0}};
    }
    if (a.mag > b.mag) {
        return SignedUInt128{a.negative, subU128(a.mag, b.mag)};
    }
    return SignedUInt128{b.negative, subU128(b.mag, a.mag)};
}

[[nodiscard]] constexpr std::strong_ordering compareSignedProducts(std::int64_t a,
                                                                   std::int64_t b,
                                                                   std::int64_t c,
                                                                   std::int64_t d) noexcept {
    const SignedUInt128 lhs = mulSigned64(a, b);
    const SignedUInt128 rhs = mulSigned64(c, d);

    if (lhs.negative != rhs.negative) {
        return lhs.negative ? std::strong_ordering::less : std::strong_ordering::greater;
    }
    if (lhs.negative) {
        return rhs.mag <=> lhs.mag;
    }
    return lhs.mag <=> rhs.mag;
}

[[nodiscard]] constexpr DivModU128 divModU128ByU64(UInt128 dividend,
                                                   std::uint64_t divisor) noexcept {
    if (dividend.hi == 0) {
        return DivModU128{UInt128{0, dividend.lo / divisor}, dividend.lo % divisor};
    }

    UInt128 quot{0, 0};
    std::uint64_t rem = 0;

    for (int bit = 127; bit >= 0; --bit) {
        const std::uint64_t inBit =
            (bit >= 64) ? ((dividend.hi >> static_cast<unsigned>(bit - 64)) & 1ULL)
                        : ((dividend.lo >> static_cast<unsigned>(bit)) & 1ULL);
        const bool remMsb = (rem >> 63U) != 0ULL;
        rem = (rem << 1U) | inBit;

        if (remMsb || rem >= divisor) {
            rem -= divisor;
            if (bit >= 64) {
                quot.hi |= (1ULL << static_cast<unsigned>(bit - 64));
            } else {
                quot.lo |= (1ULL << static_cast<unsigned>(bit));
            }
        }
    }
    return DivModU128{quot, rem};
}

[[nodiscard]] inline Result<std::int64_t> signedU128ToInt64(bool negative,
                                                            UInt128 mag) noexcept {
    if (mag == UInt128{0, 0}) {
        return std::int64_t{0};
    }
    if (!negative) {
        constexpr auto kMaxPos = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
        if (mag.hi != 0 || mag.lo > kMaxPos) {
            return Err(ErrorCode::Overflow, "128-bit positive value exceeds int64_t range");
        }
        return static_cast<std::int64_t>(mag.lo);
    }

    constexpr std::uint64_t kMaxNegMag = 0x8000000000000000ULL;
    if (mag.hi != 0 || mag.lo > kMaxNegMag) {
        return Err(ErrorCode::Overflow, "128-bit negative value exceeds int64_t range");
    }
    if (mag.lo == kMaxNegMag) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return -static_cast<std::int64_t>(mag.lo);
}

[[nodiscard]] inline Result<std::int64_t> mulDivRoundSigned(std::int64_t value,
                                                            std::int64_t mul,
                                                            std::int64_t div,
                                                            RoundingMode mode) noexcept {
    if (div == 0) {
        return Err(ErrorCode::DivideByZero, "Division by zero in mulDivRoundSigned");
    }
    if (value == 0 || mul == 0) {
        return std::int64_t{0};
    }

    const bool negative = ((value < 0) != (mul < 0)) != (div < 0);
    const std::uint64_t uVal = absToU64(value);
    const std::uint64_t uMul = absToU64(mul);
    const std::uint64_t uDiv = absToU64(div);

    const UInt128 prod = mulU64(uVal, uMul);
    const DivModU128 dm = divModU128ByU64(prod, uDiv);

    bool incrementMag = false;
    if (dm.rem != 0) {
        switch (mode) {
            case RoundingMode::Floor:
                incrementMag = negative;
                break;
            case RoundingMode::Ceil:
                incrementMag = !negative;
                break;
            case RoundingMode::Nearest:
                incrementMag = (dm.rem >= (uDiv - dm.rem));
                break;
        }
    }

    UInt128 roundedMag = dm.quot;
    if (incrementMag) {
        roundedMag = addU128(roundedMag, UInt128{0, 1});
    }
    return signedU128ToInt64(negative, roundedMag);
}

} // namespace detail

} // namespace cutpro::core
