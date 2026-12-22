#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <cstdint>
#include <optional>
#include <string>

namespace cutpro::core {

// Premiere Pro-style timeline trim & selection tool modes (Phase 4, Step 4.1).
enum class TrimToolMode : std::uint8_t {
    Select = 0, // `V` — standard selection, move, and free/track-mode edge trim
    Ripple = 1, // `B` — ripple trim In/Out shifting downstream & unlocked sync-locked tracks
    Roll = 2,   // `N` — roll shared cut boundary preserving total sequence duration
    Slip = 3,   // `Y` — slip source media window `[sourceIn, sourceOut)` inside fixed clip bounds
    Slide = 4,  // `U` — slide clip left/right compensating adjacent neighbors' Out/In
};

// Remaining media source handles mapped to sequence timeline coordinates (`sourceHandle / speedRate`).
struct HandleLimitInfo {
    bool hasFiniteLeftLimit = false;
    bool hasFiniteRightLimit = false;
    RationalTime leftHandleRemaining{0, kRate30};
    RationalTime rightHandleRemaining{0, kRate30};
    bool atLeftMediaLimit = false;
    bool atRightMediaLimit = false;

    [[nodiscard]] friend bool operator==(const HandleLimitInfo&,
                                         const HandleLimitInfo&) noexcept = default;
};

// Exact constraint solver bounds `[minDelta, maxDelta]`, remaining handles, and limit reasons.
struct TrimBounds {
    RationalTime minDelta{0, kRate30};
    RationalTime maxDelta{0, kRate30};
    RationalTime leftHandleRemaining{0, kRate30};
    RationalTime rightHandleRemaining{0, kRate30};
    bool hasFiniteLeftHandle = false;
    bool hasFiniteRightHandle = false;
    bool hitLeftMediaLimit = false;
    bool hitRightMediaLimit = false;
    bool hitMinDuration = false;
    bool hitNeighborCollision = false;
    bool hitSyncLockCollision = false;

    [[nodiscard]] friend bool operator==(const TrimBounds&, const TrimBounds&) noexcept = default;
};

struct TrimToolResult {
    RationalTime appliedDelta{0, kRate30};
    TrimBounds bounds{};
};

struct RippleTrimOptions {
    bool ignoreLink = false; // `Alt` override for J/L-cut split edits
    bool propagateSyncLock = true;
    std::optional<RationalTime> minDuration;
};

struct RollTrimOptions {
    bool ignoreLink = false; // `Alt` override for J/L-cut split edits
    std::optional<RationalTime> minDuration;
};

struct SlipClipOptions {
    bool ignoreLink = false;
};

struct SlideClipOptions {
    bool ignoreLink = false;
    std::optional<RationalTime> minDuration;
};

// J-Cut / L-Cut split-edit offset classification between linked Video & Audio clips.
enum class SplitEditKind : std::uint8_t {
    None = 0, // Linked Video & Audio edges are frame-aligned
    JCut = 1, // Audio cut precedes Video cut (audio leads into the shot)
    LCut = 2, // Audio cut trails Video cut (audio lingers after the shot)
    Both = 3, // Both In and Out edges have opposing split offsets
};

struct SplitEditOffsetInfo {
    bool hasLinkedAvPair = false;
    ClipId videoClipId;
    ClipId audioClipId;
    // `audioClip.timelineStart - videoClip.timelineStart` (negative => Audio starts earlier = J-Cut)
    RationalTime inEdgeOffset{0, kRate30};
    std::int64_t inOffsetFrames = 0;
    // `audioClip.end() - videoClip.end()` (positive => Audio ends later = L-Cut)
    RationalTime outEdgeOffset{0, kRate30};
    std::int64_t outOffsetFrames = 0;
    SplitEditKind kind = SplitEditKind::None;

    [[nodiscard]] bool hasSplitOffset() const noexcept {
        return inOffsetFrames != 0 || outOffsetFrames != 0;
    }
};

// Active interactive trim gesture descriptor used to compute Dual-Up (`OUT | IN`) Trim Monitor state.
struct ActiveTrimSession {
    TrimToolMode toolMode = TrimToolMode::Select;
    TrimEdge edge = TrimEdge::Out;
    ClipId primaryClipId;
    ClipId secondaryClipId; // Optional incoming `rightClipId` for `Roll`
    RationalTime cumulativeAppliedDelta{0, kRate30};
    TrimBounds latestBounds{};
};

struct TrimMonitorPane {
    bool hasFrame = false;
    std::string label; // "OUT", "IN", "SLIP IN", "SLIP OUT", "PREV OUT", "NEXT IN", "START", "END"
    ClipId clipId;
    AssetId assetId;
    std::string clipName;
    RationalTime timelineTime{0, kRate30};
    RationalTime sourceTime{0, kRate30};
    RationalTime handleRemaining{0, kRate30};
    bool hasFiniteHandle = false;
    bool atMediaLimit = false;
};

struct TrimMonitorState {
    bool active = false;
    TrimToolMode toolMode = TrimToolMode::Select;
    std::string toolBadge; // "RIPPLE", "ROLL", "SLIP", "SLIDE", "TRIM"
    TrimMonitorPane leftPane;
    TrimMonitorPane rightPane;
    RationalTime deltaTime{0, kRate30};
    std::int64_t deltaFrames = 0;
    bool hitSyncLockCollision = false;
    bool hitMinDuration = false;
};

// ---- Handle Limits & Constraint Solvers ----

[[nodiscard]] HandleLimitInfo computeClipHandleLimits(const Project& project,
                                                      const SequenceId& sequenceId,
                                                      const Clip& clip);

[[nodiscard]] Result<TrimBounds> computeRippleTrimBounds(
    const Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    TrimEdge edge,
    const RationalTime& requestedDelta = RationalTime{0, kRate30},
    const RippleTrimOptions& options = {});

[[nodiscard]] Result<TrimToolResult> rippleTrimClip(
    Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    TrimEdge edge,
    const RationalTime& requestedDelta,
    const RippleTrimOptions& options = {});

[[nodiscard]] Result<TrimBounds> computeRollTrimBounds(
    const Project& project,
    const SequenceId& sequenceId,
    const ClipId& leftClipId,
    const ClipId& rightClipId,
    const RationalTime& requestedDelta = RationalTime{0, kRate30},
    const RollTrimOptions& options = {});

[[nodiscard]] Result<TrimToolResult> rollTrimCut(
    Project& project,
    const SequenceId& sequenceId,
    const ClipId& leftClipId,
    const ClipId& rightClipId,
    const RationalTime& requestedDelta,
    const RollTrimOptions& options = {});

[[nodiscard]] Result<TrimBounds> computeSlipClipBounds(
    const Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    const RationalTime& requestedDelta = RationalTime{0, kRate30},
    const SlipClipOptions& options = {});

[[nodiscard]] Result<TrimToolResult> slipClip(
    Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    const RationalTime& requestedDelta,
    const SlipClipOptions& options = {});

[[nodiscard]] Result<TrimBounds> computeSlideClipBounds(
    const Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    const RationalTime& requestedDelta = RationalTime{0, kRate30},
    const SlideClipOptions& options = {});

[[nodiscard]] Result<TrimToolResult> slideClip(
    Project& project,
    const SequenceId& sequenceId,
    const ClipId& clipId,
    const RationalTime& requestedDelta,
    const SlideClipOptions& options = {});

// ---- J/L-Cut Split-Edit & Dual-Up Trim Monitor Helpers ----

[[nodiscard]] SplitEditOffsetInfo computeSplitEditOffset(const Sequence& sequence,
                                                         const LinkGroupId& linkGroupId);

[[nodiscard]] TrimMonitorState computeTrimMonitorState(const SequenceSnapshot& snapshot,
                                                       const ActiveTrimSession& session);

} // namespace cutpro::core
