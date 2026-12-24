#pragma once

#include <algorithm>
#include <cstdint>

namespace cutpro::media {

// How many pictures an H.264 decoder has to keep at once, or 0 when it cannot be told. FFmpeg always
// takes the most that the format allows at any size (16, and a few), which is 270 MB for a 4K video that
// can only refer to 5 pictures (the "DPB" limit of its level, table A-1 of the standard).
[[nodiscard]] constexpr int h264SurfacesNeeded(int level, int refs, int width, int height, int heldElsewhere) noexcept {
    struct Limit {
        int level;
        std::int64_t macroblocks;
    };
    constexpr Limit kLimits[] = {{30, 8100},   {31, 18000},  {32, 20480},  {40, 32768},  {41, 32768},
                                 {42, 34816},  {50, 110400}, {51, 184320}, {52, 184320}};
    if (level < 30 || width <= 0 || height <= 0) {
        return 0;
    }
    for (const Limit& limit : kLimits) {
        if (level <= limit.level) {
            const std::int64_t size = ((static_cast<std::int64_t>(width) + 15) / 16) * ((static_cast<std::int64_t>(height) + 15) / 16);
            const auto allowed = static_cast<int>(std::clamp<std::int64_t>(limit.macroblocks / size, 1, 16));
            const int kept = std::max(allowed, refs); // Some files keep more than their level says
            // Those to refer to, those that wait for their turn to be shown, the one in work and a spare one
            return kept + allowed + 2 + heldElsewhere;
        }
    }
    return 0;
}

} // namespace cutpro::media
