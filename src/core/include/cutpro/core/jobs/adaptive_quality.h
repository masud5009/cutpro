#pragma once

#include <cstdint>

namespace cutpro::core {

// Chooses how fine the preview is drawn while it plays: one step coarser when timeline frames are
// lost, one step finer again after it went well for a while. A step that did not hold is tried
// again later and later, so the picture does not keep changing.
class AdaptiveQuality {
public:
    static constexpr int kCoarsest = 2;

    // A new playback. Keeps the level: what was too slow a moment ago still is.
    void restart() noexcept;

    // A frame goes on the screen `advanced` timeline frames after the one before it (1: none was
    // lost). Returns the level: 0 full, 1 half, 2 quarter.
    int onFrame(std::int64_t advanced, double nowSeconds) noexcept;

    // The timeline or the media changed so much that the past says nothing
    void forget() noexcept { *this = AdaptiveQuality{}; }

    [[nodiscard]] int level() const noexcept { return level_; }

private:
    void openWindow(double nowSeconds) noexcept;

    int level_ = 0;
    double windowStart_ = -1.0;
    std::int64_t shown_ = 0;
    std::int64_t passed_ = 0;
    double goodSince_ = -1.0;
    double raisedAt_ = -1.0;
    double patience_ = 4.0; // Seconds without loss before a finer step
};

} // namespace cutpro::core
