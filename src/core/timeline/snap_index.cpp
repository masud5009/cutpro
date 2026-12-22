#include <cutpro/core/timeline/snap_index.h>

#include <algorithm>
#include <utility>

namespace cutpro::core {

SnapIndex::SnapIndex(std::vector<SnapCandidate> sortedDeduplicatedCandidates)
    : candidates_(std::move(sortedDeduplicatedCandidates)) {}

SnapIndex SnapIndex::build(const Sequence& sequence, const SnapBuildOptions& options) {
    std::vector<SnapCandidate> raw;
    const Rational seqRate = sequence.frameRate;

    if (options.includeOrigin) {
        raw.push_back(SnapCandidate{
            RationalTime{0, seqRate},
            SnapPointKind::TimelineOrigin,
            TrackId{},
            ClipId{},
            "Origin",
        });
    }

    if (options.playheadTime.has_value() && options.playheadTime->isValid() &&
        !options.playheadTime->isNegative()) {
        raw.push_back(SnapCandidate{
            options.playheadTime->rescaledTo(seqRate),
            SnapPointKind::Playhead,
            TrackId{},
            ClipId{},
            "Playhead",
        });
    }

    for (SnapCandidate marker : options.customMarkers) {
        if (marker.time.isValid() && !marker.time.isNegative()) {
            marker.time = marker.time.rescaledTo(seqRate);
            marker.kind = SnapPointKind::Marker;
            raw.push_back(std::move(marker));
        }
    }

    for (const Track& track : sequence.tracks) {
        if (!options.includedTrackIds.empty() && !options.includedTrackIds.contains(track.id)) {
            continue;
        }
        if (!track.visible && track.type != TrackType::Audio) {
            continue;
        }

        for (const Clip& clip : track.clips) {
            if (!clip.enabled || options.excludedClipIds.contains(clip.id)) {
                continue;
            }
            raw.push_back(SnapCandidate{
                clip.timelineStart.rescaledTo(seqRate),
                SnapPointKind::ClipIn,
                track.id,
                clip.id,
                clip.name,
            });
            raw.push_back(SnapCandidate{
                clip.timelineRange().end().rescaledTo(seqRate),
                SnapPointKind::ClipOut,
                track.id,
                clip.id,
                clip.name,
            });
        }
    }

    std::stable_sort(raw.begin(),
                     raw.end(),
                     [](const SnapCandidate& a, const SnapCandidate& b) noexcept {
                         if (a.time != b.time) {
                             return a.time < b.time;
                         }
                         return static_cast<int>(a.kind) < static_cast<int>(b.kind);
                     });

    std::vector<SnapCandidate> dedup;
    dedup.reserve(raw.size());
    for (SnapCandidate& cand : raw) {
        if (!dedup.empty() && dedup.back().time == cand.time) {
            // Keep higher-priority candidate (lower SnapPointKind enum value, e.g. Playhead > Marker > ClipIn)
            continue;
        }
        dedup.push_back(std::move(cand));
    }

    return SnapIndex(std::move(dedup));
}

std::optional<SnapMatch> SnapIndex::findNearest(const RationalTime& queryTime,
                                                const RationalTime& maxThreshold) const {
    if (candidates_.empty() || !queryTime.isValid() || !maxThreshold.isValid() ||
        maxThreshold.isNegative()) {
        return std::nullopt;
    }

    const auto lower = std::lower_bound(
        candidates_.begin(),
        candidates_.end(),
        queryTime,
        [](const SnapCandidate& cand, const RationalTime& target) noexcept {
            return cand.time < target;
        });

    const SnapCandidate* bestCand = nullptr;
    RationalTime bestAbsDist{0, queryTime.rate()};

    if (lower != candidates_.begin()) {
        const SnapCandidate& leftCand = *(lower - 1);
        const RationalTime distLeft = queryTime - leftCand.time;
        if (distLeft <= maxThreshold) {
            bestCand = &leftCand;
            bestAbsDist = distLeft;
        }
    }

    if (lower != candidates_.end()) {
        const SnapCandidate& rightCand = *lower;
        const RationalTime distRight = rightCand.time - queryTime;
        if (distRight <= maxThreshold) {
            if (bestCand == nullptr || distRight < bestAbsDist) {
                bestCand = &rightCand;
                bestAbsDist = distRight;
            }
        }
    }

    if (bestCand == nullptr) {
        return std::nullopt;
    }

    const Rational outRate = queryTime.rate();
    const RationalTime snapped = bestCand->time.rescaledTo(outRate);
    return SnapMatch{
        snapped,
        (snapped - queryTime).rescaledTo(outRate),
        *bestCand,
    };
}

} // namespace cutpro::core
