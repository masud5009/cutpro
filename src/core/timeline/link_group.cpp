#include <cutpro/core/timeline/link_group.h>

#include <unordered_set>

namespace cutpro::core {

std::optional<ClipLocation> findClipInSequence(const Sequence& sequence, const ClipId& clipId) {
    if (clipId.empty()) {
        return std::nullopt;
    }
    for (std::size_t tIdx = 0; tIdx < sequence.tracks.size(); ++tIdx) {
        const Track& track = sequence.tracks[tIdx];
        for (std::size_t cIdx = 0; cIdx < track.clips.size(); ++cIdx) {
            if (track.clips[cIdx].id == clipId) {
                return ClipLocation{track.id, tIdx, clipId, cIdx};
            }
        }
    }
    return std::nullopt;
}

std::vector<ClipLocation> findClipsInLinkGroup(const Sequence& sequence,
                                               const LinkGroupId& groupId) {
    std::vector<ClipLocation> result;
    if (groupId.empty()) {
        return result;
    }
    for (std::size_t tIdx = 0; tIdx < sequence.tracks.size(); ++tIdx) {
        const Track& track = sequence.tracks[tIdx];
        for (std::size_t cIdx = 0; cIdx < track.clips.size(); ++cIdx) {
            const Clip& clip = track.clips[cIdx];
            if (clip.linkGroupId.has_value() && *clip.linkGroupId == groupId) {
                result.push_back(ClipLocation{track.id, tIdx, clip.id, cIdx});
            }
        }
    }
    return result;
}

Result<std::vector<ClipLocation>> resolveTargetClips(const Sequence& sequence,
                                                     const ClipId& primaryClipId,
                                                     bool includeLinked) {
    const auto primaryLoc = findClipInSequence(sequence, primaryClipId);
    if (!primaryLoc.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + primaryClipId.value() + "' not found in sequence");
    }

    std::vector<ClipLocation> out;
    out.push_back(*primaryLoc);

    const Clip& primaryClip = sequence.tracks[primaryLoc->trackIndex].clips[primaryLoc->clipIndex];
    if (includeLinked && primaryClip.linkGroupId.has_value() && !primaryClip.linkGroupId->empty()) {
        const auto siblings = findClipsInLinkGroup(sequence, *primaryClip.linkGroupId);
        for (const ClipLocation& loc : siblings) {
            if (loc.clipId != primaryClipId) {
                out.push_back(loc);
            }
        }
    }
    return out;
}

Result<void> linkClips(Sequence& sequence,
                       const std::vector<ClipId>& clipIds,
                       const LinkGroupId& groupId) {
    if (groupId.empty()) {
        return Err(ErrorCode::InvalidArgument, "LinkGroupId cannot be empty");
    }
    if (clipIds.size() < 2) {
        return Err(ErrorCode::InvalidArgument, "Linking requires at least 2 clips");
    }

    std::vector<ClipLocation> locs;
    locs.reserve(clipIds.size());
    std::unordered_set<ClipId> seen;
    for (const ClipId& cid : clipIds) {
        if (!seen.insert(cid).second) {
            continue;
        }
        const auto loc = findClipInSequence(sequence, cid);
        if (!loc.has_value()) {
            return Err(ErrorCode::NotFound, "Clip '" + cid.value() + "' not found for linking");
        }
        if (sequence.tracks[loc->trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot link clip on locked track '" + loc->trackId.value() + "'");
        }
        locs.push_back(*loc);
    }

    if (locs.size() < 2) {
        return Err(ErrorCode::InvalidArgument, "Linking requires at least 2 distinct clips");
    }

    for (const ClipLocation& loc : locs) {
        sequence.tracks[loc.trackIndex].clips[loc.clipIndex].linkGroupId = groupId;
    }
    return Result<void>::ok();
}

Result<void> unlinkClips(Sequence& sequence, const std::vector<ClipId>& clipIds) {
    std::vector<ClipLocation> locs;
    std::unordered_set<LinkGroupId> touchedGroups;

    for (const ClipId& cid : clipIds) {
        const auto loc = findClipInSequence(sequence, cid);
        if (!loc.has_value()) {
            return Err(ErrorCode::NotFound, "Clip '" + cid.value() + "' not found for unlinking");
        }
        if (sequence.tracks[loc->trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot unlink clip on locked track '" + loc->trackId.value() + "'");
        }
        locs.push_back(*loc);
        const auto& grp = sequence.tracks[loc->trackIndex].clips[loc->clipIndex].linkGroupId;
        if (grp.has_value()) {
            touchedGroups.insert(*grp);
        }
    }

    for (const ClipLocation& loc : locs) {
        sequence.tracks[loc.trackIndex].clips[loc.clipIndex].linkGroupId.reset();
    }

    // Clean up any singleton group left behind
    for (const LinkGroupId& gid : touchedGroups) {
        const auto remaining = findClipsInLinkGroup(sequence, gid);
        if (remaining.size() == 1) {
            sequence.tracks[remaining[0].trackIndex].clips[remaining[0].clipIndex].linkGroupId.reset();
        }
    }
    return Result<void>::ok();
}

} // namespace cutpro::core
