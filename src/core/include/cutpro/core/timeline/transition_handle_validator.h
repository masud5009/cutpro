#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/time/time_range.h>

#include <optional>
#include <string>

namespace cutpro::core {

struct TransitionHandleValidation {
    bool valid = false;
    // Maximum timeline duration bounded purely by adjacent clip lengths (`[0, minClipDur]`).
    RationalTime maxClipBoundDuration{0, Rational{30, 1}};
    // Maximum timeline duration where BOTH clips have real non-repeated source media handles.
    RationalTime maxHandleSafeDuration{0, Rational{30, 1}};
    // Effective clamped duration `min(requestedDuration, maxClipBoundDuration)`.
    RationalTime clampedDuration{0, Rational{30, 1}};
    // Exact active timeline window `[start, start + clampedDuration)` for `clampedDuration`.
    TimeRange activeWindow{};
    // True when `clampedDuration > maxHandleSafeDuration` (graceful boundary-frame hold fallback active).
    bool usedInsufficientHandlesFallback = false;
    std::string reason;
};

struct ActiveTransitionEvaluation {
    const Transition* transition = nullptr;
    TimeRange window{};
    float progress01 = 0.0f; // [0.0 .. 1.0]
    const Clip* outgoingClip = nullptr; // Null for single-clip In transition
    const Clip* incomingClip = nullptr; // Null for single-clip Out transition
};

// Pure deterministic transition validator, timeline window calculator, and handle-aware source mapper.
class TransitionHandleValidator {
public:
    [[nodiscard]] static TransitionHandleValidation validate(
        const Track& track,
        const AssetLibrary& assets,
        const Transition& candidate,
        Rational sequenceFrameRate = kRate30);

    // Computes the timeline `[start, end)` window for a validated `Transition` on `clips`.
    [[nodiscard]] static std::optional<TimeRange> computeTransitionWindow(
        const std::vector<Clip>& sortedClips,
        const Transition& transition,
        const Clip** outOutgoingClip = nullptr,
        const Clip** outIncomingClip = nullptr);

    // Evaluates whether `timelineTime` falls inside any active transition on `sortedClips` / `transitions`.
    [[nodiscard]] static std::optional<ActiveTransitionEvaluation> findActiveTransitionAt(
        const std::vector<Clip>& sortedClips,
        const std::vector<Transition>& transitions,
        const RationalTime& timelineTime);

    // Maps `timelineTime` (including pre-cut negative local offsets and post-cut tail offsets during
    // cross-clip transitions!) to source media PTS, clamping safely to `[0, mediaDuration - eps]`
    // when a clip lacks full media handles so reads never go out of bounds or produce black frames.
    [[nodiscard]] static RationalTime mapTimelineToHandleSafeSourceTime(
        const Clip& clip,
        const RationalTime& timelineTime,
        std::optional<RationalTime> knownMediaDuration = std::nullopt);
};

} // namespace cutpro::core
