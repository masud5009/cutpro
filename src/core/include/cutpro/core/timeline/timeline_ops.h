#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace cutpro::core {

enum class RipplePolicy : std::uint8_t {
    AutoTrackMode = 0, // Uses Track::magnetic (true => ripple, false => free)
    ForceFree = 1,     // Leaves gaps / rejects overlap without shifting downstream
    ForceRipple = 2,   // Shifts downstream clips (and sync-locked unlocked tracks if enabled)
};

enum class TrimEdge : std::uint8_t {
    In = 0,
    Out = 1,
};

struct InsertClipOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
};

struct MoveClipOptions {
    bool moveLinkedClips = true;
    bool overwriteOnOverlap = false;
};

struct SplitClipOptions {
    bool splitLinkedClips = true;
    // Optional deterministic ID override for the primary clip's newly created right-hand clip.
    std::optional<ClipId> primaryRightClipId;
};

struct SplitClipOutcome {
    std::vector<ClipId> createdRightClipIds;
};

struct TrimClipOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
    bool trimLinkedClips = true;
    std::optional<RationalTime> minDuration;
};

struct DeleteClipOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
    bool deleteLinkedClips = true;
};

// Validates whether `source` is allowed on a track of `trackType` given `project.assets`.
[[nodiscard]] Result<void> validateClipTrackCompatibility(const Project& project,
                                                          const SequenceId& hostSequenceId,
                                                          TrackType trackType,
                                                          const ClipSource& source);

// Cleans up orphaned transitions (dangling ClipIds, non-adjacent cross-transitions) and clamps
// transition durations so they never exceed the durations of their attached clips.
void sanitizeTrackTransitions(Track& track);

[[nodiscard]] Result<void> insertClip(Project& project,
                                      const SequenceId& sequenceId,
                                      const TrackId& trackId,
                                      Clip newClip,
                                      const InsertClipOptions& options = {});

[[nodiscard]] Result<void> overwriteClip(Project& project,
                                         const SequenceId& sequenceId,
                                         const TrackId& trackId,
                                         Clip newClip);

[[nodiscard]] Result<void> moveClip(Project& project,
                                    const SequenceId& sequenceId,
                                    const ClipId& clipId,
                                    const TrackId& targetTrackId,
                                    const RationalTime& newTimelineStart,
                                    const MoveClipOptions& options = {});

[[nodiscard]] Result<SplitClipOutcome> splitClip(Project& project,
                                                 const SequenceId& sequenceId,
                                                 const ClipId& clipId,
                                                 const RationalTime& splitTimelineTime,
                                                 const SplitClipOptions& options = {});

[[nodiscard]] Result<RationalTime> trimClip(Project& project,
                                            const SequenceId& sequenceId,
                                            const ClipId& clipId,
                                            TrimEdge edge,
                                            const RationalTime& requestedDelta,
                                            const TrimClipOptions& options = {});

[[nodiscard]] Result<void> deleteClip(Project& project,
                                      const SequenceId& sequenceId,
                                      const ClipId& clipId,
                                      const DeleteClipOptions& options = {});

} // namespace cutpro::core
