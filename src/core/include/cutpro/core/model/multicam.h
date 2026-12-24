#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cutpro::core {

// One camera, or a separate sound recorder, of a multi-camera recording.
struct MulticamAngle {
    AssetId assetId;
    std::string name;
    // When this recording starts on the clock that all angles share. Never negative.
    RationalTime syncStart{0, Rational{48000, 1}};

    [[nodiscard]] friend bool operator==(const MulticamAngle&, const MulticamAngle&) noexcept = default;
};

// Recordings of the same event, lined up in time. Clips refer to it with `MulticamClipRef` and are
// ordinary media clips otherwise, so every edit, effect and export works on them as usual.
struct MulticamGroup {
    static constexpr std::size_t kMaxAngles = 9; // One number key each

    MulticamId id;
    std::string name;
    std::vector<MulticamAngle> angles;

    [[nodiscard]] friend bool operator==(const MulticamGroup&, const MulticamGroup&) noexcept = default;
};

// The clip plays angle `angle` of group `groupId`.
struct MulticamClipRef {
    MulticamId groupId;
    std::uint32_t angle = 0;

    [[nodiscard]] friend bool operator==(const MulticamClipRef&, const MulticamClipRef&) noexcept = default;
};

} // namespace cutpro::core
