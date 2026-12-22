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
    bool ignoreLink = false; // When true, overrides `trimLinkedClips` for J/L-cut split edits
    std::optional<RationalTime> minDuration;
};

struct DeleteClipOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
    bool deleteLinkedClips = true;
};

struct SetClipSpeedOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
    bool affectLinkedClips = true;
    std::optional<bool> preservePitch = std::nullopt;
};

struct SetTimeRemapOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
    bool affectLinkedClips = true;
};

struct SetClipReverseOptions {
    bool affectLinkedClips = true;
};

struct InsertFreezeFrameOptions {
    RipplePolicy ripplePolicy = RipplePolicy::AutoTrackMode;
    bool propagateSyncLock = true;
    bool splitLinkedClips = true;
    std::optional<ClipId> freezeClipId = std::nullopt;
};

struct InsertFreezeFrameOutcome {
    ClipId createdFreezeClipId;
    RationalTime frozenSourceTime{0, Rational{30, 1}};
};

// Validates whether `source` is allowed on a track of `trackType` given `project.assets`.
[[nodiscard]] Result<void> validateClipTrackCompatibility(const Project& project,
                                                          const SequenceId& hostSequenceId,
                                                          TrackType trackType,
                                                          const ClipSource& source);

// Cleans up orphaned transitions (dangling ClipIds, non-adjacent cross-transitions) and clamps
// transition durations so they never exceed the durations of their attached clips.
void sanitizeTrackTransitions(Track& track);

// Shifts clip-local keyframe curves on `clip` when its head (`In` edge) is trimmed by `headDelta`.
void shiftClipKeyframesOnHeadTrim(Clip& clip, const RationalTime& headDelta);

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

// Updates constant playback speed (`[0.1x .. 100.0x]`), recalculating timeline duration from the
// preserved source span (`sourceSpan / newRate`, clamped >= 1 frame) across linked A/V clips,
// respecting `Track::magnetic`, `syncLock`, and `locked`, and sanitizing transitions.
[[nodiscard]] Result<RationalTime> setClipSpeed(Project& project,
                                                const SequenceId& sequenceId,
                                                const ClipId& clipId,
                                                double newRate,
                                                const SetClipSpeedOptions& options = {});

// Applies a full `TimeRemap` state (switching between `Constant` and `SpeedRampCurve` or editing
// speed-ramp Bezier nodes), recomputing synchronized timeline duration from the preserved source
// span across linked A/V clips and respecting `Track::magnetic`, `syncLock`, and `locked`.
[[nodiscard]] Result<RationalTime> setClipTimeRemap(Project& project,
                                                    const SequenceId& sequenceId,
                                                    const ClipId& clipId,
                                                    const TimeRemap& desiredRemap,
                                                    const SetTimeRemapOptions& options = {});

// Toggles/sets reverse playback on `clipId` (and linked A/V clips) while preserving source span.
[[nodiscard]] Result<void> setClipReverse(Project& project,
                                          const SequenceId& sequenceId,
                                          const ClipId& clipId,
                                          bool reverse,
                                          const SetClipReverseOptions& options = {});

// Splits `clipId` (and linked audio if interior) at `playheadTimelineTime`, shifts downstream clips
// right by `holdDuration` (creating a silent gap on linked audio), and inserts a still-hold
// `FreezeFrame` video clip holding the exact `frozenSourceTime`.
[[nodiscard]] Result<InsertFreezeFrameOutcome> insertFreezeFrame(
    Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    const RationalTime& playheadTimelineTime,
    const RationalTime& holdDuration = RationalTime{90, Rational{30, 1}},
    const InsertFreezeFrameOptions& options = {});

} // namespace cutpro::core
