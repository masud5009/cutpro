#pragma once

#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <cstdint>
#include <vector>

namespace cutpro::core {

// When small copies of video files are made without being asked
enum class ProxyMode : std::uint8_t {
    Off = 0,
    HeavyOnly = 1,
    All = 2, // Everything above the size of the copies
};

// Whether a file is hard to play as it is. `smallComputer`: 8 GB of memory or less.
[[nodiscard]] bool isHeavyVideo(const VideoStreamInfo& video, bool smallComputer) noexcept;

// Whether a small copy of the asset is wanted
[[nodiscard]] bool wantsProxy(const MediaAsset& asset, ProxyMode mode, bool smallComputer) noexcept;

// Whole frames of a sequence, `[first, first + count)`
struct FrameSpan {
    std::int64_t first = 0;
    std::int64_t count = 0;

    [[nodiscard]] std::int64_t end() const noexcept { return first + count; }
    [[nodiscard]] friend bool operator==(const FrameSpan&, const FrameSpan&) noexcept = default;
};

// The parts of the timeline that are likely too slow to play, in order and not touching each other.
// An estimate from what the clips show; nothing is measured.
[[nodiscard]] std::vector<FrameSpan> heavySpans(const SequenceSnapshot& sequence, bool useProxies);

} // namespace cutpro::core
