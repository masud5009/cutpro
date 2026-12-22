#include <cutpro/core/model/time_remap.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

RationalTime TimeRemap::mapToSourceTime(const RationalTime& clipLocalTime) const {
    const Rational fallbackRate = clipLocalTime.isValid() ? clipLocalTime.rate() : Rational{1, 1};
    return mapToSourceTime(clipLocalTime, RationalTime{0, fallbackRate}, referenceDuration);
}

RationalTime TimeRemap::mapToSourceTime(const RationalTime& clipLocalTime,
                                        const RationalTime& sourceIn,
                                        std::optional<RationalTime> clipDuration) const {
    const Rational outRate = clipLocalTime.isValid()
                                 ? clipLocalTime.rate()
                                 : (sourceIn.isValid() ? sourceIn.rate() : Rational{1, 1});
    const RationalTime zeroLocal{0, outRate};

    RationalTime clampedLocal = clipLocalTime < zeroLocal ? zeroLocal : clipLocalTime;
    if (clipDuration.has_value() && clipDuration->isValid() && !clipDuration->isNegative()) {
        if (clampedLocal > *clipDuration) {
            clampedLocal = clipDuration->rescaledTo(outRate, RoundingMode::Floor);
        }
    }

    if (mode == TimeRemapMode::Constant) {
        const double safeRate = std::max(1e-4, rate);
        const Rational rateRational =
            Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});

        RationalTime effectiveLocal = clampedLocal;
        if (reverse && clipDuration.has_value() && clipDuration->isValid()) {
            const RationalTime diff = *clipDuration - clampedLocal;
            effectiveLocal = diff.isNegative() ? zeroLocal : diff.rescaledTo(outRate);
        }

        const RationalTime scaledOffset =
            effectiveLocal.scaledBy(rateRational, RoundingMode::Nearest)
                .valueOr(zeroLocal);
        return (sourceIn + scaledOffset).rescaledTo(outRate, RoundingMode::Nearest);
    }

    // TimeRemapMode::SpeedRampCurve
    double offsetSeconds = std::max(0.0, speedRampOffsetSeconds.evaluate(clampedLocal));
    if (reverse && speedRampOffsetSeconds.isAnimated()) {
        const double maxOffset =
            std::max(0.0, speedRampOffsetSeconds.keyframes().back().value);
        offsetSeconds = std::max(0.0, maxOffset - offsetSeconds);
    }

    const auto offsetTicks =
        static_cast<std::int64_t>(std::llround(offsetSeconds * outRate.toDouble()));
    const RationalTime curveOffset{offsetTicks, outRate};
    return (sourceIn + curveOffset).rescaledTo(outRate, RoundingMode::Nearest);
}

} // namespace cutpro::core
