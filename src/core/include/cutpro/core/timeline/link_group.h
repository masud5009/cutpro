#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/sequence.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <optional>
#include <vector>

namespace cutpro::core {

struct ClipLocation {
    TrackId trackId;
    std::size_t trackIndex = 0;
    ClipId clipId;
    std::size_t clipIndex = 0;

    [[nodiscard]] friend bool operator==(const ClipLocation&,
                                         const ClipLocation&) noexcept = default;
};

[[nodiscard]] std::optional<ClipLocation> findClipInSequence(const Sequence& sequence,
                                                             const ClipId& clipId);

[[nodiscard]] std::vector<ClipLocation> findClipsInLinkGroup(const Sequence& sequence,
                                                             const LinkGroupId& groupId);

// Resolves `primaryClipId` and (when `includeLinked` is true and the clip belongs to a LinkGroupId)
// all linked sibling clips in `sequence`, with `primaryClipId` always placed first.
[[nodiscard]] Result<std::vector<ClipLocation>> resolveTargetClips(const Sequence& sequence,
                                                                   const ClipId& primaryClipId,
                                                                   bool includeLinked);

// Assigns `groupId` to all specified `clipIds` (requires >= 2 clips on unlocked tracks).
[[nodiscard]] Result<void> linkClips(Sequence& sequence,
                                     const std::vector<ClipId>& clipIds,
                                     const LinkGroupId& groupId);

// Clears `linkGroupId` on `clipIds` (and cleans up any remaining singleton group).
[[nodiscard]] Result<void> unlinkClips(Sequence& sequence, const std::vector<ClipId>& clipIds);

} // namespace cutpro::core
