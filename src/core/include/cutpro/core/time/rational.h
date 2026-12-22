#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/int128_math.h>

#include <compare>
#include <cstdint>

namespace cutpro::core {

struct Rational {
    std::int64_t num = 0;
    std::int64_t den = 1;

    constexpr Rational() noexcept = default;
    Rational(std::int64_t numerator, std::int64_t denominator = 1) noexcept;

    [[nodiscard]] static Result<Rational> make(std::int64_t numerator,
                                               std::int64_t denominator = 1) noexcept;

    [[nodiscard]] static Result<Rational> fromDouble(double value,
                                                     std::int64_t maxDenominator = 1000000) noexcept;

    [[nodiscard]] constexpr bool isValid() const noexcept { return den > 0; }
    [[nodiscard]] constexpr bool isZero() const noexcept { return num == 0; }
    [[nodiscard]] constexpr double toDouble() const noexcept {
        return static_cast<double>(num) / static_cast<double>(den);
    }

    [[nodiscard]] Result<Rational> checkedAdd(const Rational& rhs) const noexcept;
    [[nodiscard]] Result<Rational> checkedSub(const Rational& rhs) const noexcept;
    [[nodiscard]] Result<Rational> checkedMul(const Rational& rhs) const noexcept;
    [[nodiscard]] Result<Rational> checkedDiv(const Rational& rhs) const noexcept;
    [[nodiscard]] Result<Rational> inverted() const noexcept;

    [[nodiscard]] Result<std::int64_t> rescaleToTicks(
        std::int64_t targetDenominator,
        RoundingMode mode = RoundingMode::Nearest) const noexcept;

    [[nodiscard]] Rational operator-() const noexcept;
    [[nodiscard]] Rational operator+(const Rational& rhs) const noexcept;
    [[nodiscard]] Rational operator-(const Rational& rhs) const noexcept;
    [[nodiscard]] Rational operator*(const Rational& rhs) const noexcept;
    [[nodiscard]] Rational operator/(const Rational& rhs) const noexcept;

    [[nodiscard]] friend constexpr bool operator==(const Rational& lhs,
                                                   const Rational& rhs) noexcept {
        return lhs.num == rhs.num && lhs.den == rhs.den;
    }

    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(const Rational& lhs,
                                                                    const Rational& rhs) noexcept {
        return detail::compareSignedProducts(lhs.num, rhs.den, rhs.num, lhs.den);
    }
};

// Broadcast & audio canonical rates
inline const Rational kRate23_976{24000, 1001};
inline const Rational kRate24{24, 1};
inline const Rational kRate25{25, 1};
inline const Rational kRate29_97{30000, 1001};
inline const Rational kRate30{30, 1};
inline const Rational kRate50{50, 1};
inline const Rational kRate59_94{60000, 1001};
inline const Rational kRate60{60, 1};
inline const Rational kSampleRate44100{44100, 1};
inline const Rational kSampleRate48000{48000, 1};

} // namespace cutpro::core
