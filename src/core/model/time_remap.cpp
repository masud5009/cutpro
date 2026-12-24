#include <cutpro/core/model/time_remap.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace cutpro::core {

namespace {

const Rational kMicroRate{1000000, 1};
constexpr std::size_t kQuadratureIntervals = 256U;

// 5-point Gauss-Legendre quadrature nodes & weights on `[-1, +1]` (exact up to degree 9!).
constexpr std::array<double, 5> kGl5Nodes = {
    -0.90617984593866399280,
    -0.53846931010568309104,
    0.0,
    +0.53846931010568309104,
    +0.90617984593866399280,
};

constexpr std::array<double, 5> kGl5Weights = {
    0.23692688505618908751,
    0.47862867049936646804,
    0.56888888888888888889,
    0.47862867049936646804,
    0.23692688505618908751,
};

[[nodiscard]] double evalClampedCurveAtU(const AnimatableProperty<double>& speedCurve,
                                         double u01) noexcept {
    const double u = std::clamp(std::isfinite(u01) ? u01 : 0.0, 0.0, 1.0);
    if (!speedCurve.isAnimated()) {
        return std::clamp(
            std::isfinite(speedCurve.staticValue()) ? speedCurve.staticValue() : 1.0,
            TimeRemap::kMinRampSpeed,
            TimeRemap::kMaxRampSpeed);
    }
    const auto ticks = static_cast<std::int64_t>(std::llround(u * 1000000.0));
    const double raw = speedCurve.evaluate(RationalTime{ticks, kMicroRate});
    return std::clamp(std::isfinite(raw) ? raw : 1.0,
                      TimeRemap::kMinRampSpeed,
                      TimeRemap::kMaxRampSpeed);
}

[[nodiscard]] double integrateCurveGl5(const AnimatableProperty<double>& speedCurve,
                                       double u0,
                                       double u1) noexcept {
    if (u1 <= u0) {
        return 0.0;
    }
    const double half = 0.5 * (u1 - u0);
    const double mid = 0.5 * (u0 + u1);
    double sum = 0.0;
    for (std::size_t k = 0; k < kGl5Nodes.size(); ++k) {
        sum += kGl5Weights[k] * evalClampedCurveAtU(speedCurve, mid + half * kGl5Nodes[k]);
    }
    return half * sum;
}

// Monotone piecewise quadrature lookup table for `I(u) = \int_0^u v(w) dw` on `u in [0, 1]`.
struct SpeedCurveQuadratureLut {
    double staticVal = 1.0;
    std::vector<Keyframe<double>> keyframeSignature;
    std::array<double, kQuadratureIntervals + 1U> cumulativeIntegral{};
    double totalIntegral = 1.0;
    std::uint64_t lastUsedTick = 0;

    [[nodiscard]] double evaluateIntegralAtU(const AnimatableProperty<double>& curve,
                                             double u01) const noexcept {
        const double u = std::clamp(u01, 0.0, 1.0);
        if (u <= 0.0) {
            return 0.0;
        }
        if (u >= 1.0) {
            return totalIntegral;
        }
        const double scaled = u * static_cast<double>(kQuadratureIntervals);
        const auto bin = static_cast<std::size_t>(
            std::min<double>(scaled, static_cast<double>(kQuadratureIntervals - 1U)));
        const double binU0 = static_cast<double>(bin) / static_cast<double>(kQuadratureIntervals);
        return cumulativeIntegral[bin] + integrateCurveGl5(curve, binU0, u);
    }

    // Exact `O(log N)` binary search + safeguarded Newton-Raphson solving `I(u) = targetIntegral`.
    [[nodiscard]] double invertNormalizedFraction(const AnimatableProperty<double>& curve,
                                                  double sigma01) const noexcept {
        const double sigma = std::clamp(sigma01, 0.0, 1.0);
        if (sigma <= 0.0) {
            return 0.0;
        }
        if (sigma >= 1.0) {
            return 1.0;
        }

        const double targetI = sigma * totalIntegral;
        const auto upper = std::lower_bound(
            cumulativeIntegral.begin(), cumulativeIntegral.end(), targetI);
        const std::size_t hiBin = std::clamp<std::size_t>(
            static_cast<std::size_t>(std::distance(cumulativeIntegral.begin(), upper)),
            1U,
            kQuadratureIntervals);
        const std::size_t loBin = hiBin - 1U;

        const double invN = 1.0 / static_cast<double>(kQuadratureIntervals);
        const double binOriginU = static_cast<double>(loBin) * invN;
        double bracketLoU = binOriginU;
        double bracketHiU = static_cast<double>(hiBin) * invN;
        const double iLo = cumulativeIntegral[loBin];
        const double iHi = cumulativeIntegral[hiBin];
        const double binSpanI = std::max(1e-15, iHi - iLo);

        // Initial linear guess inside `[bracketLoU, bracketHiU]`
        double u = bracketLoU + ((targetI - iLo) / binSpanI) * (bracketHiU - bracketLoU);
        u = std::clamp(u, bracketLoU, bracketHiU);

        // 5 safeguarded Newton-Raphson iterations (`v(u) >= 0.1 > 0` everywhere -> quadratic convergence!)
        for (int iter = 0; iter < 5; ++iter) {
            const double curI = iLo + integrateCurveGl5(curve, binOriginU, u);
            const double err = curI - targetI;
            if (std::abs(err) <= 1e-13 * totalIntegral) {
                break;
            }
            if (err < 0.0) {
                bracketLoU = u;
            } else {
                bracketHiU = u;
            }
            const double slope = evalClampedCurveAtU(curve, u);
            const double cand = u - (err / slope);
            if (cand > bracketLoU && cand < bracketHiU) {
                u = cand;
            } else {
                u = 0.5 * (bracketLoU + bracketHiU);
            }
        }
        return std::clamp(u, 0.0, 1.0);
    }
};

// Zero-lock thread-local 4-slot LRU cache so UI, render, audio-prefetch, and export threads
// evaluate `mapToSourceTime` / `mapSourceTimeToClipTime` in ~40 ns with zero cross-thread contention.
[[nodiscard]] const SpeedCurveQuadratureLut& acquireQuadratureLut(
    const AnimatableProperty<double>& curve) {
    thread_local std::array<SpeedCurveQuadratureLut, 4> sThreadCache{};
    thread_local std::uint64_t sAccessCounter = 1;

    for (auto& slot : sThreadCache) {
        if (slot.lastUsedTick != 0 && slot.staticVal == curve.staticValue() &&
            slot.keyframeSignature == curve.keyframes()) {
            slot.lastUsedTick = ++sAccessCounter;
            return slot;
        }
    }

    std::size_t victimIdx = 0;
    for (std::size_t i = 1; i < sThreadCache.size(); ++i) {
        if (sThreadCache[i].lastUsedTick < sThreadCache[victimIdx].lastUsedTick) {
            victimIdx = i;
        }
    }

    SpeedCurveQuadratureLut& slot = sThreadCache[victimIdx];
    slot.staticVal = curve.staticValue();
    slot.keyframeSignature = curve.keyframes();
    slot.cumulativeIntegral[0] = 0.0;
    const double invN = 1.0 / static_cast<double>(kQuadratureIntervals);
    double acc = 0.0;
    for (std::size_t i = 0; i < kQuadratureIntervals; ++i) {
        const double u0 = static_cast<double>(i) * invN;
        const double u1 = static_cast<double>(i + 1U) * invN;
        acc += integrateCurveGl5(curve, u0, u1);
        slot.cumulativeIntegral[i + 1U] = acc;
    }
    slot.totalIntegral = std::max(TimeRemap::kMinRampSpeed, acc);
    slot.lastUsedTick = ++sAccessCounter;
    return slot;
}

[[nodiscard]] RationalTime secondsToExactOrMicroTime(double seconds,
                                                     Rational preferredRate) noexcept {
    const Rational safePref =
        (preferredRate.num > 0 && preferredRate.den > 0) ? preferredRate : kMicroRate;
    const double prefTicksExact = seconds * safePref.toDouble();
    const auto roundedPref = static_cast<std::int64_t>(std::llround(prefTicksExact));
    const RationalTime prefCand{roundedPref, safePref};
    if (std::abs(prefCand.toSecondsDouble() - seconds) <= 5e-8) {
        return prefCand;
    }
    const auto usTicks = static_cast<std::int64_t>(std::llround(seconds * 1000000.0));
    return RationalTime{usTicks, kMicroRate};
}

} // namespace

double TimeRemap::evaluateNormalizedSpeed(double u01) const {
    if (isFreezeFrame()) {
        return 0.0;
    }
    if (mode == TimeRemapMode::Constant) {
        return std::clamp(std::isfinite(rate) ? rate : 1.0, kMinConstantRate, kMaxConstantRate);
    }
    if (speedCurve.isAnimated()) {
        return evalClampedCurveAtU(speedCurve, u01);
    }
    if (speedRampOffsetSeconds.isAnimated()) {
        const double endSec =
            std::max(1e-6, speedRampOffsetSeconds.keyframes().back().time.toSecondsDouble());
        const auto ticks = static_cast<std::int64_t>(
            std::llround(std::clamp(u01, 0.0, 1.0) * endSec * 1000000.0));
        return std::clamp(speedRampOffsetSeconds.evaluateSpeed(RationalTime{ticks, kMicroRate}),
                          kMinRampSpeed,
                          kMaxRampSpeed);
    }
    return std::clamp(
        std::isfinite(speedCurve.staticValue()) ? speedCurve.staticValue() : 1.0,
        kMinRampSpeed,
        kMaxRampSpeed);
}

double TimeRemap::averageNormalizedSpeed() const {
    if (isFreezeFrame()) {
        return 0.0;
    }
    if (mode == TimeRemapMode::Constant) {
        return std::clamp(std::isfinite(rate) ? rate : 1.0, kMinConstantRate, kMaxConstantRate);
    }
    if (speedCurve.isAnimated()) {
        return acquireQuadratureLut(speedCurve).totalIntegral;
    }
    if (speedRampOffsetSeconds.isAnimated()) {
        const double durSec = speedRampOffsetSeconds.keyframes().back().time.toSecondsDouble();
        const double spanSec = speedRampOffsetSeconds.keyframes().back().value -
                               speedRampOffsetSeconds.keyframes().front().value;
        if (durSec > 1e-6 && spanSec > 0.0) {
            return std::clamp(spanSec / durSec, kMinRampSpeed, kMaxRampSpeed);
        }
    }
    return std::clamp(
        std::isfinite(speedCurve.staticValue()) ? speedCurve.staticValue() : 1.0,
        kMinRampSpeed,
        kMaxRampSpeed);
}

RationalTime TimeRemap::computeSynchronizedTimelineDuration(const RationalTime& sourceSpan,
                                                            Rational targetRate) const {
    const Rational outRate =
        (targetRate.num > 0 && targetRate.den > 0)
            ? targetRate
            : (sourceSpan.isValid() ? sourceSpan.rate() : kMicroRate);
    if (isFreezeFrame()) {
        return referenceDuration.value_or(sourceSpan).rescaledTo(outRate, RoundingMode::Nearest);
    }
    const double avgSpd = std::max(1e-4, averageNormalizedSpeed());
    const double spanSec = std::max(0.0, sourceSpan.toSecondsDouble());
    const double newDurSec = spanSec / avgSpd;
    const auto frames = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(newDurSec * outRate.toDouble())));
    return RationalTime{frames, outRate};
}

RationalTime TimeRemap::effectiveSourceSpan(const RationalTime& clipDuration) const {
    const Rational outRate = clipDuration.isValid() ? clipDuration.rate() : kMicroRate;
    if (isFreezeFrame()) {
        return RationalTime{0, outRate};
    }
    if (constantSourceSpan.has_value() && constantSourceSpan->isValid() &&
        constantSourceSpan->value() > 0) {
        return *constantSourceSpan;
    }
    if (mode == TimeRemapMode::Constant) {
        const double safeRate = std::clamp(rate, kMinConstantRate, kMaxConstantRate);
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});
        return clipDuration.scaledBy(rateRat, RoundingMode::Nearest).valueOr(clipDuration);
    }
    if (speedCurve.isAnimated()) {
        const double spanSec =
            std::max(0.0, clipDuration.toSecondsDouble()) * averageNormalizedSpeed();
        return secondsToExactOrMicroTime(spanSec, outRate);
    }
    if (speedRampOffsetSeconds.isAnimated()) {
        const double maxOff = std::max(0.0, speedRampOffsetSeconds.keyframes().back().value);
        return secondsToExactOrMicroTime(maxOff, outRate);
    }
    const double spanSec =
        std::max(0.0, clipDuration.toSecondsDouble()) * averageNormalizedSpeed();
    return secondsToExactOrMicroTime(spanSec, outRate);
}

double TimeRemap::evaluateInstantaneousSpeed(const RationalTime& clipLocalTime,
                                             std::optional<RationalTime> clipDuration) const {
    if (isFreezeFrame()) {
        return 0.0;
    }
    if (mode == TimeRemapMode::Constant) {
        return std::clamp(std::isfinite(rate) ? rate : 1.0, kMinConstantRate, kMaxConstantRate);
    }

    const std::optional<RationalTime> effDur =
        clipDuration.has_value() ? clipDuration : referenceDuration;

    if (!speedCurve.isAnimated() && speedRampOffsetSeconds.isAnimated()) {
        return std::clamp(speedRampOffsetSeconds.evaluateSpeed(clipLocalTime),
                          kMinRampSpeed,
                          kMaxRampSpeed);
    }

    double u = 0.0;
    double durScale = 1.0;
    if (effDur.has_value() && effDur->isValid() && effDur->toSecondsDouble() > 1e-9) {
        const double durSec = effDur->toSecondsDouble();
        u = std::clamp(clipLocalTime.toSecondsDouble() / durSec, 0.0, 1.0);
        if (constantSourceSpan.has_value() && constantSourceSpan->value() > 0) {
            const double avg = averageNormalizedSpeed();
            if (avg > 1e-9) {
                durScale = constantSourceSpan->toSecondsDouble() / (durSec * avg);
            }
        }
    }
    return std::clamp(evalClampedCurveAtU(speedCurve, u) * durScale,
                      kMinRampSpeed * 0.5,
                      kMaxRampSpeed * 1.5);
}

double TimeRemap::evaluateForwardSourceOffsetSeconds(
    double localSeconds,
    double clipDurationSeconds,
    std::optional<double> explicitSourceSpanSeconds) const {
    if (isFreezeFrame()) {
        return 0.0;
    }
    const double durSec = std::max(1e-9, clipDurationSeconds);
    const double clampedLocal = std::clamp(localSeconds, 0.0, durSec);

    if (mode == TimeRemapMode::Constant) {
        const double safeRate = std::clamp(rate, kMinConstantRate, kMaxConstantRate);
        return clampedLocal * safeRate;
    }

    if (!speedCurve.isAnimated() && speedRampOffsetSeconds.isAnimated()) {
        const auto ticks = static_cast<std::int64_t>(std::llround(clampedLocal * 1000000.0));
        return std::max(0.0, speedRampOffsetSeconds.evaluate(RationalTime{ticks, kMicroRate}));
    }

    const SpeedCurveQuadratureLut& lut = acquireQuadratureLut(speedCurve);
    const double u = std::clamp(clampedLocal / durSec, 0.0, 1.0);
    const double normProgress = lut.evaluateIntegralAtU(speedCurve, u) / lut.totalIntegral;

    double spanSec = 0.0;
    if (explicitSourceSpanSeconds.has_value() && *explicitSourceSpanSeconds > 0.0) {
        spanSec = *explicitSourceSpanSeconds;
    } else if (constantSourceSpan.has_value() && constantSourceSpan->value() > 0) {
        spanSec = constantSourceSpan->toSecondsDouble();
    } else {
        spanSec = durSec * lut.totalIntegral;
    }
    return std::clamp(normProgress * spanSec, 0.0, spanSec);
}

RationalTime TimeRemap::mapToSourceTime(const RationalTime& clipLocalTime) const {
    const Rational fallbackRate = clipLocalTime.isValid() ? clipLocalTime.rate() : Rational{1, 1};
    return mapToSourceTime(clipLocalTime, RationalTime{0, fallbackRate}, referenceDuration);
}

RationalTime TimeRemap::mapToExactSourceTime(const RationalTime& clipLocalTime,
                                             const RationalTime& sourceIn,
                                             std::optional<RationalTime> clipDuration) const {
    if (isFreezeFrame()) {
        if (frozenSourceTime.has_value() && frozenSourceTime->isValid()) {
            return frozenSourceTime->rescaledTo(kMicroRate, RoundingMode::Nearest);
        }
        return sourceIn.isValid() ? sourceIn.rescaledTo(kMicroRate, RoundingMode::Nearest)
                                  : RationalTime{0, kMicroRate};
    }

    const std::optional<RationalTime> effDur =
        clipDuration.has_value() ? clipDuration : referenceDuration;
    const double durSec =
        (effDur.has_value() && effDur->isValid() && effDur->toSecondsDouble() > 1e-9)
            ? effDur->toSecondsDouble()
            : 1.0;
    const double localSec = std::clamp(clipLocalTime.toSecondsDouble(), 0.0, durSec);
    const double spanSec =
        effDur.has_value() ? effectiveSourceSpan(*effDur).toSecondsDouble()
                           : (durSec * averageNormalizedSpeed());

    double srcOffsetSec = 0.0;
    if (!reverse) {
        srcOffsetSec = evaluateForwardSourceOffsetSeconds(localSec, durSec, spanSec);
    } else {
        const double revLocal = std::max(0.0, durSec - localSec);
        srcOffsetSec = evaluateForwardSourceOffsetSeconds(revLocal, durSec, spanSec);
    }

    const double totalSrcSec = std::max(0.0, sourceIn.toSecondsDouble() + srcOffsetSec);
    const auto usTicks = static_cast<std::int64_t>(std::llround(totalSrcSec * 1000000.0));
    return RationalTime{std::max<std::int64_t>(0, usTicks), kMicroRate};
}

RationalTime TimeRemap::mapToSourceTime(const RationalTime& clipLocalTime,
                                        const RationalTime& sourceIn,
                                        std::optional<RationalTime> clipDuration) const {
    const Rational outRate = clipLocalTime.isValid()
                                 ? clipLocalTime.rate()
                                 : (sourceIn.isValid() ? sourceIn.rate() : Rational{1, 1});
    const RationalTime zeroLocal{0, outRate};

    if (isFreezeFrame()) {
        if (frozenSourceTime.has_value() && frozenSourceTime->isValid()) {
            return frozenSourceTime->rescaledTo(outRate, RoundingMode::Nearest);
        }
        return sourceIn.isValid() ? sourceIn.rescaledTo(outRate, RoundingMode::Nearest) : zeroLocal;
    }

    const std::optional<RationalTime> effDur =
        clipDuration.has_value() ? clipDuration : referenceDuration;

    RationalTime clampedLocal = clipLocalTime < zeroLocal ? zeroLocal : clipLocalTime;
    if (effDur.has_value() && effDur->isValid() && !effDur->isNegative()) {
        if (clampedLocal > *effDur) {
            clampedLocal = *effDur;
        }
    }

    if (mode == TimeRemapMode::Constant) {
        const double safeRate = std::clamp(rate, 1e-4, kMaxConstantRate);
        const Rational rateRational =
            Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});

        RationalTime effectiveLocal = clampedLocal;
        if (reverse && effDur.has_value() && effDur->isValid()) {
            const RationalTime diff = *effDur - clampedLocal;
            effectiveLocal = diff.isNegative() ? zeroLocal : diff.rescaledTo(outRate);
        }

        const RationalTime scaledOffset =
            effectiveLocal.scaledBy(rateRational, RoundingMode::Nearest).valueOr(zeroLocal);
        return (sourceIn + scaledOffset).rescaledTo(outRate, RoundingMode::Nearest);
    }

    // TimeRemapMode::SpeedRampCurve
    if (!speedCurve.isAnimated() && speedRampOffsetSeconds.isAnimated()) {
        double offsetSeconds = std::max(0.0, speedRampOffsetSeconds.evaluate(clampedLocal));
        if (reverse) {
            const double maxOffset =
                std::max(0.0, speedRampOffsetSeconds.keyframes().back().value);
            offsetSeconds = std::max(0.0, maxOffset - offsetSeconds);
        }
        const RationalTime curveOffset = secondsToExactOrMicroTime(offsetSeconds, outRate);
        return sourceIn + curveOffset;
    }

    // Normalized `speedCurve` (`v(u) in [0.1x .. 10.0x]` integrated via 5-pt Gauss-Legendre)
    double durSec = 1.0;
    if (effDur.has_value() && effDur->isValid() && effDur->toSecondsDouble() > 1e-9) {
        durSec = effDur->toSecondsDouble();
    } else if (constantSourceSpan.has_value() && constantSourceSpan->value() > 0) {
        durSec = constantSourceSpan->toSecondsDouble() / averageNormalizedSpeed();
    }

    const SpeedCurveQuadratureLut& lut = acquireQuadratureLut(speedCurve);
    const double spanSec =
        (constantSourceSpan.has_value() && constantSourceSpan->value() > 0)
            ? constantSourceSpan->toSecondsDouble()
            : (durSec * lut.totalIntegral);

    const double localSec = std::clamp(clampedLocal.toSecondsDouble(), 0.0, durSec);
    double offsetSec = evaluateForwardSourceOffsetSeconds(localSec, durSec, spanSec);
    if (reverse) {
        offsetSec = std::clamp(spanSec - offsetSec, 0.0, spanSec);
    }

    const RationalTime offsetRt = secondsToExactOrMicroTime(offsetSec, outRate);
    return sourceIn + offsetRt;
}

RationalTime TimeRemap::mapSourceTimeToClipTime(const RationalTime& sourceOffset,
                                                std::optional<RationalTime> clipDuration) const {
    const Rational prefRate = sourceOffset.isValid() ? sourceOffset.rate() : kMicroRate;
    if (isFreezeFrame()) {
        return RationalTime{0, prefRate};
    }

    const std::optional<RationalTime> effDur =
        clipDuration.has_value() ? clipDuration : referenceDuration;

    if (mode == TimeRemapMode::Constant) {
        const double safeRate = std::clamp(rate, kMinConstantRate, kMaxConstantRate);
        const double durSec = (effDur.has_value() && effDur->isValid())
                                  ? std::max(0.0, effDur->toSecondsDouble())
                                  : 0.0;
        const double spanSec =
            (constantSourceSpan.has_value() && constantSourceSpan->value() > 0)
                ? constantSourceSpan->toSecondsDouble()
                : (durSec * safeRate);
        double offSec = std::max(0.0, sourceOffset.toSecondsDouble());
        if (reverse && spanSec > 0.0) {
            offSec = std::clamp(spanSec - offSec, 0.0, spanSec);
        }
        double localSec = offSec / safeRate;
        if (durSec > 0.0) {
            localSec = std::clamp(localSec, 0.0, durSec);
        }
        return secondsToExactOrMicroTime(localSec, prefRate);
    }

    // Legacy `speedRampOffsetSeconds` monotonic binary-search inversion
    if (!speedCurve.isAnimated() && speedRampOffsetSeconds.isAnimated()) {
        const auto& kfs = speedRampOffsetSeconds.keyframes();
        const double maxLocalSec = std::max(0.0, kfs.back().time.toSecondsDouble());
        const double maxOffsetSec = std::max(0.0, kfs.back().value);
        if (maxLocalSec <= 1e-12 || maxOffsetSec <= 1e-12) {
            return RationalTime{0, prefRate};
        }

        double targetOff = std::clamp(sourceOffset.toSecondsDouble(), 0.0, maxOffsetSec);
        if (reverse) {
            targetOff = std::clamp(maxOffsetSec - targetOff, 0.0, maxOffsetSec);
        }

        double lo = 0.0;
        double hi = maxLocalSec;
        for (int iter = 0; iter < 52; ++iter) {
            const double mid = 0.5 * (lo + hi);
            const auto ticks = static_cast<std::int64_t>(std::llround(mid * 1000000.0));
            const double val = speedRampOffsetSeconds.evaluate(RationalTime{ticks, kMicroRate});
            if (val < targetOff) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        return secondsToExactOrMicroTime(0.5 * (lo + hi), prefRate);
    }

    // Normalized `speedCurve` `O(log N)` binary-search + Newton-Raphson inversion!
    const SpeedCurveQuadratureLut& lut = acquireQuadratureLut(speedCurve);
    double durSec = 1.0;
    if (effDur.has_value() && effDur->isValid() && effDur->toSecondsDouble() > 1e-9) {
        durSec = effDur->toSecondsDouble();
    } else if (constantSourceSpan.has_value() && constantSourceSpan->value() > 0) {
        durSec = constantSourceSpan->toSecondsDouble() / lut.totalIntegral;
    }

    const double spanSec =
        (constantSourceSpan.has_value() && constantSourceSpan->value() > 0)
            ? constantSourceSpan->toSecondsDouble()
            : (durSec * lut.totalIntegral);

    if (spanSec <= 1e-12 || durSec <= 1e-12) {
        return RationalTime{0, prefRate};
    }

    double effOffSec = std::clamp(sourceOffset.toSecondsDouble(), 0.0, spanSec);
    if (reverse) {
        effOffSec = std::clamp(spanSec - effOffSec, 0.0, spanSec);
    }

    const double sigma = std::clamp(effOffSec / spanSec, 0.0, 1.0);
    const double u = lut.invertNormalizedFraction(speedCurve, sigma);
    return secondsToExactOrMicroTime(u * durSec, prefRate);
}

AnimatableProperty<double> TimeRemap::sliceNormalizedSpeedCurve(double uStart01,
                                                                double uEnd01) const {
    const double u0 = std::clamp(uStart01, 0.0, 1.0);
    const double u1 = std::clamp(uEnd01, u0 + 1e-5, 1.0);
    const double span = u1 - u0;

    if (!speedCurve.isAnimated()) {
        return speedCurve;
    }

    AnimatableProperty<double> sliced{evalClampedCurveAtU(speedCurve, u0)};
    std::vector<Keyframe<double>> outKfs;

    // Boundary start keyframe at `u' = 0.0`
    outKfs.push_back(Keyframe<double>{
        RationalTime{0, kMicroRate},
        evalClampedCurveAtU(speedCurve, u0),
        InterpolationMode::Bezier,
        TangentMode::Smooth,
    });

    for (const auto& kf : speedCurve.keyframes()) {
        const double ku = kf.time.toSecondsDouble();
        if (ku > u0 + 1e-4 && ku < u1 - 1e-4) {
            const double normU = (ku - u0) / span;
            const auto ticks = static_cast<std::int64_t>(std::llround(normU * 1000000.0));
            Keyframe<double> mapped = kf;
            mapped.time = RationalTime{ticks, kMicroRate};
            mapped.inTangent.x = static_cast<float>(kf.inTangent.x / span);
            mapped.outTangent.x = static_cast<float>(kf.outTangent.x / span);
            outKfs.push_back(std::move(mapped));
        }
    }

    // Boundary end keyframe at `u' = 1.0`
    outKfs.push_back(Keyframe<double>{
        RationalTime{1000000, kMicroRate},
        evalClampedCurveAtU(speedCurve, u1),
        InterpolationMode::Bezier,
        TangentMode::Smooth,
    });

    sliced.setKeyframes(std::move(outKfs));
    sliced.recomputeSmoothTangents();
    return sliced;
}

} // namespace cutpro::core
