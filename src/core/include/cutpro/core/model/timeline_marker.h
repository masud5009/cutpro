#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace cutpro::core {

enum class MarkerColor : std::uint8_t { Blue = 0, Green, Yellow, Orange, Red, Purple };
inline constexpr std::size_t kMarkerColorCount = 6;

// A named point on a sequence's timeline.
struct TimelineMarker {
    static constexpr std::size_t kMaxPerSequence = 1000;

    MarkerId id;
    RationalTime time{0, kRate30};
    std::string name;
    std::string note;
    MarkerColor color = MarkerColor::Blue;

    [[nodiscard]] friend bool operator==(const TimelineMarker&, const TimelineMarker&) noexcept = default;
};

} // namespace cutpro::core
