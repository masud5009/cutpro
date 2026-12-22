#pragma once

#include <cutpro/core/model/animatable.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <optional>

namespace cutpro::core {

enum class TimeRemapMode : std::uint8_t {
    Constant = 0,
    SpeedRampCurve = 1,
};

enum class FrameBlendMode : std::uint8_t {
    Nearest = 0,
    FrameBlend = 1,
};

struct TimeRemap {
    TimeRemapMode mode = TimeRemapMode::Constant;
    double rate = 1.0;
    bool reverse = false;
    bool preservePitch = true;
    FrameBlendMode frameBlend = FrameBlendMode::Nearest;

    // Optional default clip duration used when calling single-argument mapToSourceTime(localTime)
    // in reverse constant mode outside of a Clip context.
    std::optional<RationalTime> referenceDuration;

    // Piecewise Bezier curve mapping clipLocalTime -> source offset (in seconds from sourceIn).
    // Slope d(offset)/d(localTime) equals instantaneous playback speed.
    AnimatableProperty<double> speedRampOffsetSeconds{0.0};

    [[nodiscard]] RationalTime mapToSourceTime(const RationalTime& clipLocalTime) const;

    [[nodiscard]] RationalTime mapToSourceTime(
        const RationalTime& clipLocalTime,
        const RationalTime& sourceIn,
        std::optional<RationalTime> clipDuration) const;

    [[nodiscard]] friend bool operator==(const TimeRemap&, const TimeRemap&) noexcept = default;
};

} // namespace cutpro::core
