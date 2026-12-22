#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/sequence.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace cutpro::core {

enum class SnapPointKind : std::uint8_t {
    TimelineOrigin = 0,
    Playhead = 1,
    Marker = 2,
    ClipIn = 3,
    ClipOut = 4,
};

struct SnapCandidate {
    RationalTime time{0, Rational{1, 1}};
    SnapPointKind kind = SnapPointKind::TimelineOrigin;
    TrackId trackId;
    ClipId clipId;
    std::string label;

    [[nodiscard]] friend bool operator==(const SnapCandidate&,
                                         const SnapCandidate&) noexcept = default;
};

struct SnapMatch {
    RationalTime snappedTime{0, Rational{1, 1}};
    RationalTime signedDelta{0, Rational{1, 1}}; // snappedTime - queryTarget
    SnapCandidate target;

    [[nodiscard]] friend bool operator==(const SnapMatch&, const SnapMatch&) noexcept = default;
};

struct SnapBuildOptions {
    bool includeOrigin = true;
    std::optional<RationalTime> playheadTime;
    // When empty, includes all visible unlocked/locked tracks in the sequence.
    std::unordered_set<TrackId> includedTrackIds;
    // Excludes clips currently being dragged/trimmed so a clip never snaps to its own edges.
    std::unordered_set<ClipId> excludedClipIds;
    std::vector<SnapCandidate> customMarkers;
};

class SnapIndex {
public:
    SnapIndex() = default;

    [[nodiscard]] static SnapIndex build(const Sequence& sequence,
                                         const SnapBuildOptions& options = {});

    [[nodiscard]] bool empty() const noexcept { return candidates_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return candidates_.size(); }
    [[nodiscard]] const std::vector<SnapCandidate>& candidates() const noexcept {
        return candidates_;
    }

    // O(log N) binary search for the closest snap point within `maxThreshold` (>= 0).
    // Exact distance ties break deterministically toward the earlier timestamp.
    [[nodiscard]] std::optional<SnapMatch> findNearest(const RationalTime& queryTime,
                                                       const RationalTime& maxThreshold) const;

private:
    explicit SnapIndex(std::vector<SnapCandidate> sortedDeduplicatedCandidates);

    std::vector<SnapCandidate> candidates_;
};

} // namespace cutpro::core
