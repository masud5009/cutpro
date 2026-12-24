#pragma once

#include <cutpro/core/model/animatable.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <optional>

namespace cutpro::core {

enum class TimeRemapMode : std::uint8_t {
    Constant = 0,
    SpeedRampCurve = 1,
    FreezeFrame = 2,
};

enum class FrameBlendMode : std::uint8_t {
    Nearest = 0,
    FrameBlend = 1,
    OpticalFlow = 2,
};

struct TimeRemap {
    static constexpr double kMinConstantRate = 0.1;
    static constexpr double kMaxConstantRate = 100.0;
    static constexpr double kMinRampSpeed = 0.1;
    static constexpr double kMaxRampSpeed = 10.0;

    [[nodiscard]] static Rational normalizedCurveRate() noexcept {
        return Rational{1000000, 1};
    }

    TimeRemapMode mode = TimeRemapMode::Constant;
    double rate = 1.0;
    bool reverse = false;
    bool preservePitch = true;
    bool freezeFrame = false;
    FrameBlendMode frameBlend = FrameBlendMode::Nearest;

    // Exact source timestamp held invariant across the clip when `isFreezeFrame()` is true.
    std::optional<RationalTime> frozenSourceTime;

    // Exact un-quantized source span preserved across repeated constant-speed or speed-ramp changes
    // (prevents frame-rounding drift when dragging speed nodes repeatedly).
    std::optional<RationalTime> constantSourceSpan;

    // Optional default clip duration used when calling single-argument mapToSourceTime /
    // mapSourceTimeToClipTime / evaluateInstantaneousSpeed outside of a Clip context.
    std::optional<RationalTime> referenceDuration;

    // Normalized speed-multiplier curve `v(u)` for `u in [0, 1]` (`RationalTime{ticks, {1000000, 1}}`),
    // clamped strictly positive in `[kMinRampSpeed, kMaxRampSpeed]` (`[0.1x .. 10.0x]`) so forward
    // integration `s(t) = S * I(t/T) / I(1)` is strictly monotonically increasing with exact inverse.
    AnimatableProperty<double> speedCurve{1.0};

    // Legacy / direct piecewise Bezier curve mapping clipLocalTime -> source offset (in seconds).
    // Preserved for `schemaVersion = 1` backward compatibility when `speedCurve` is unanimated.
    AnimatableProperty<double> speedRampOffsetSeconds{0.0};

    [[nodiscard]] bool isFreezeFrame() const noexcept {
        return mode == TimeRemapMode::FreezeFrame || freezeFrame || rate <= 0.0;
    }

    [[nodiscard]] bool isSpeedRamp() const noexcept {
        return !isFreezeFrame() && mode == TimeRemapMode::SpeedRampCurve;
    }

    [[nodiscard]] double evaluateNormalizedSpeed(double u01) const;
    [[nodiscard]] double averageNormalizedSpeed() const;

    // Computes synchronized timeline clip duration `T = sourceSpan / averageSpeed` rounded to
    // `targetRate` (clamped >= 1 tick of `targetRate`).
    [[nodiscard]] RationalTime computeSynchronizedTimelineDuration(
        const RationalTime& sourceSpan,
        Rational targetRate = Rational{1000000, 1}) const;

    // Resolves the consumed source media span `S` for `clipDuration`.
    [[nodiscard]] RationalTime effectiveSourceSpan(const RationalTime& clipDuration) const;

    // Evaluates instantaneous playback speed `ds / dt >= 0` at `clipLocalTime`.
    [[nodiscard]] double evaluateInstantaneousSpeed(
        const RationalTime& clipLocalTime,
        std::optional<RationalTime> clipDuration = std::nullopt) const;

    // High-precision forward monotonic progress offset `s(t) in [0, sourceSpanSec]` (before reverse flip),
    // used by continuous variable-rate audio resampling and `mapToSourceTime`.
    [[nodiscard]] double evaluateForwardSourceOffsetSeconds(
        double localSeconds,
        double clipDurationSeconds,
        std::optional<double> explicitSourceSpanSeconds = std::nullopt) const;

    [[nodiscard]] RationalTime mapToSourceTime(const RationalTime& clipLocalTime) const;

    [[nodiscard]] RationalTime mapToSourceTime(
        const RationalTime& clipLocalTime,
        const RationalTime& sourceIn,
        std::optional<RationalTime> clipDuration) const;

    // Microsecond-accurate (`1,000,000 Hz`) sub-frame source timestamp mapping used by Smooth
    // Slow Motion (`FrameBlend` & `OpticalFlow`) so fractional inter-frame phase `alpha in [0, 1]`
    // is never quantized away by sequence FPS rounding.
    [[nodiscard]] RationalTime mapToExactSourceTime(
        const RationalTime& clipLocalTime,
        const RationalTime& sourceIn,
        std::optional<RationalTime> clipDuration) const;

    // Exact `O(log N)` binary-search + Newton-Raphson inverse of `mapToSourceTime`:
    // maps `sourceOffset` (offset from `sourceIn`) back to `clipLocalTime in [0, clipDuration]`.
    [[nodiscard]] RationalTime mapSourceTimeToClipTime(
        const RationalTime& sourceOffset,
        std::optional<RationalTime> clipDuration = std::nullopt) const;

    // Re-parameterizes `speedCurve` onto `[0, 1]` over the sub-interval `[uStart01, uEnd01]`
    // (used when splitting or trimming speed-ramped clips).
    [[nodiscard]] AnimatableProperty<double> sliceNormalizedSpeedCurve(double uStart01,
                                                                       double uEnd01) const;

    [[nodiscard]] friend bool operator==(const TimeRemap&, const TimeRemap&) noexcept = default;
};

} // namespace cutpro::core
