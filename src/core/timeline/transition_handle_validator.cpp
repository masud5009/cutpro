#include <cutpro/core/timeline/transition_handle_validator.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

namespace {

[[nodiscard]] const Clip* findClipById(const std::vector<Clip>& clips,
                                       const ClipId& id) noexcept {
    if (id.empty()) {
        return nullptr;
    }
    for (const Clip& c : clips) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}

// Computes available timeline-equivalent head/tail media handles for `clip`.
// Non-media generators (`Text`, `Sticker`, `SolidColor`, `AdjustmentLayer`) have unbounded handles.
struct ClipHandleLimits {
    bool hasFiniteMediaBounds = false;
    RationalTime headTimelineHandle{0, kRate30};
    RationalTime tailTimelineHandle{0, kRate30};
};

[[nodiscard]] ClipHandleLimits computeClipMediaHandles(const Clip& clip,
                                                       const AssetLibrary& assets,
                                                       Rational seqFps) {
    ClipHandleLimits out;
    out.headTimelineHandle = RationalTime{360000, seqFps};
    out.tailTimelineHandle = RationalTime{360000, seqFps};

    // Freeze-frame clips hold a single source frame indefinitely and have unbounded handles!
    if (clip.timeRemap.isFreezeFrame()) {
        return out;
    }

    const auto* mediaSrc = std::get_if<MediaClipSource>(&clip.source);
    if (mediaSrc == nullptr) {
        return out;
    }
    const auto aIt = assets.find(mediaSrc->assetId);
    if (aIt == assets.end() || aIt->second.kind == MediaKind::Image ||
        aIt->second.duration.value() <= 0) {
        return out;
    }

    out.hasFiniteMediaBounds = true;
    const RationalTime assetDur = aIt->second.duration;
    const double headRate = std::max(
        1e-4, clip.timeRemap.evaluateInstantaneousSpeed(RationalTime{0, seqFps}, clip.duration));
    const double tailRate = std::max(
        1e-4, clip.timeRemap.evaluateInstantaneousSpeed(clip.duration, clip.duration));

    const double srcStartSec = std::max(0.0, clip.sourceIn.toSecondsDouble());
    const double srcUsedSpanSec =
        std::max(0.0, clip.timeRemap.effectiveSourceSpan(clip.duration).toSecondsDouble());
    const double srcEndSec = srcStartSec + srcUsedSpanSec;
    const double totalAssetSec = std::max(0.0, assetDur.toSecondsDouble());

    const double rawBeforeSourceInSec =
        std::max(0.0, srcStartSec) / (clip.timeRemap.reverse ? tailRate : headRate);
    const double rawAfterSourceEndSec =
        std::max(0.0, totalAssetSec - srcEndSec) / (clip.timeRemap.reverse ? headRate : tailRate);

    // For forward playback: head handle = before `sourceIn`, tail handle = after `sourceEnd`.
    // For reverse playback: clip start is at `sourceEnd` and clip end is at `sourceIn`!
    const double headSec = clip.timeRemap.reverse ? rawAfterSourceEndSec : rawBeforeSourceInSec;
    const double tailSec = clip.timeRemap.reverse ? rawBeforeSourceInSec : rawAfterSourceEndSec;

    const auto headFrames =
        static_cast<std::int64_t>(std::floor(headSec * seqFps.toDouble() + 1e-6));
    const auto tailFrames =
        static_cast<std::int64_t>(std::floor(tailSec * seqFps.toDouble() + 1e-6));

    out.headTimelineHandle = RationalTime{std::max<std::int64_t>(0, headFrames), seqFps};
    out.tailTimelineHandle = RationalTime{std::max<std::int64_t>(0, tailFrames), seqFps};
    return out;
}

[[nodiscard]] std::pair<RationalTime, RationalTime> splitCrossAlignmentDurations(
    const RationalTime& duration,
    CutAlignment alignment,
    Rational rate) noexcept {
    const RationalTime d = duration.rescaledTo(rate, RoundingMode::Nearest);
    switch (alignment) {
        case CutAlignment::In: // End at cut: [cut - d, cut)
            return {d, RationalTime{0, rate}};
        case CutAlignment::Out: // Start at cut: [cut, cut + d)
            return {RationalTime{0, rate}, d};
        case CutAlignment::Center:
        default: {
            const std::int64_t preTicks = d.value() / 2;
            const std::int64_t postTicks = d.value() - preTicks;
            return {RationalTime{preTicks, rate}, RationalTime{postTicks, rate}};
        }
    }
}

} // namespace

std::optional<TimeRange> TransitionHandleValidator::computeTransitionWindow(
    const std::vector<Clip>& sortedClips,
    const Transition& transition,
    const Clip** outOutgoingClip,
    const Clip** outIncomingClip) {
    if (outOutgoingClip != nullptr) *outOutgoingClip = nullptr;
    if (outIncomingClip != nullptr) *outIncomingClip = nullptr;

    if (!transition.duration.isValid() || transition.duration.value() <= 0) {
        return std::nullopt;
    }

    const Clip* fromClip = findClipById(sortedClips, transition.fromClipId);
    const Clip* toClip = findClipById(sortedClips, transition.toClipId);

    const bool hasFrom = !transition.fromClipId.empty();
    const bool hasTo = !transition.toClipId.empty();

    if (hasFrom && hasTo) {
        if (fromClip == nullptr || toClip == nullptr) {
            return std::nullopt;
        }
        const RationalTime cutTime = fromClip->timelineRange().end();
        if (cutTime != toClip->timelineStart) {
            return std::nullopt;
        }
        const Rational rate = fromClip->duration.rate();
        const RationalTime maxAllowed = std::min(fromClip->duration, toClip->duration);
        const RationalTime effDur =
            (transition.duration > maxAllowed) ? maxAllowed : transition.duration.rescaledTo(rate);
        if (effDur.value() <= 0) {
            return std::nullopt;
        }
        const auto [preDur, postDur] =
            splitCrossAlignmentDurations(effDur, transition.alignment, rate);
        (void)postDur;
        if (outOutgoingClip != nullptr) *outOutgoingClip = fromClip;
        if (outIncomingClip != nullptr) *outIncomingClip = toClip;
        return TimeRange{cutTime.rescaledTo(rate) - preDur, effDur};
    }

    if (!hasFrom && hasTo) {
        // Single-clip In transition at `[toClip.timelineStart, toClip.timelineStart + effDur)`
        if (toClip == nullptr) {
            return std::nullopt;
        }
        const Rational rate = toClip->duration.rate();
        const RationalTime effDur = (transition.duration > toClip->duration)
                                        ? toClip->duration
                                        : transition.duration.rescaledTo(rate);
        if (effDur.value() <= 0) {
            return std::nullopt;
        }
        if (outIncomingClip != nullptr) *outIncomingClip = toClip;
        return TimeRange{toClip->timelineStart.rescaledTo(rate), effDur};
    }

    if (hasFrom && !hasTo) {
        // Single-clip Out transition at `[fromClip.end - effDur, fromClip.end)`
        if (fromClip == nullptr) {
            return std::nullopt;
        }
        const Rational rate = fromClip->duration.rate();
        const RationalTime effDur = (transition.duration > fromClip->duration)
                                        ? fromClip->duration
                                        : transition.duration.rescaledTo(rate);
        if (effDur.value() <= 0) {
            return std::nullopt;
        }
        const RationalTime endPos = fromClip->timelineRange().end().rescaledTo(rate);
        if (outOutgoingClip != nullptr) *outOutgoingClip = fromClip;
        return TimeRange{endPos - effDur, effDur};
    }

    return std::nullopt;
}

TransitionHandleValidation TransitionHandleValidator::validate(
    const Track& track,
    const AssetLibrary& assets,
    const Transition& candidate,
    Rational sequenceFrameRate) {
    TransitionHandleValidation res;
    const Rational fps =
        (sequenceFrameRate.num > 0 && sequenceFrameRate.den > 0) ? sequenceFrameRate : kRate30;
    res.maxClipBoundDuration = RationalTime{0, fps};
    res.maxHandleSafeDuration = RationalTime{0, fps};
    res.clampedDuration = RationalTime{0, fps};

    if (track.type == TrackType::Audio) {
        res.reason = "Visual transitions cannot be placed on Audio tracks";
        return res;
    }
    if (!candidate.duration.isValid() || candidate.duration.value() <= 0) {
        res.reason = "Transition duration must be strictly positive";
        return res;
    }

    const bool hasFrom = !candidate.fromClipId.empty();
    const bool hasTo = !candidate.toClipId.empty();
    if (!hasFrom && !hasTo) {
        res.reason = "Transition must reference at least one clip";
        return res;
    }

    const Clip* fromClip = findClipById(track.clips, candidate.fromClipId);
    const Clip* toClip = findClipById(track.clips, candidate.toClipId);

    if (hasFrom && hasTo) {
        if (fromClip == nullptr || toClip == nullptr) {
            res.reason = "Referenced transition clip not found on track";
            return res;
        }
        if (fromClip->id == toClip->id) {
            res.reason = "Cross-clip transition requires two distinct clips";
            return res;
        }
        if (fromClip->timelineRange().end() != toClip->timelineStart) {
            res.reason = "Cross-clip transition requires clips touching at an exact cut";
            return res;
        }

        const RationalTime fromDur = fromClip->duration.rescaledTo(fps, RoundingMode::Floor);
        const RationalTime toDur = toClip->duration.rescaledTo(fps, RoundingMode::Floor);

        RationalTime clipMax = std::min(fromDur, toDur);
        if (candidate.alignment == CutAlignment::In) {
            clipMax = fromDur;
        } else if (candidate.alignment == CutAlignment::Out) {
            clipMax = toDur;
        }
        // Keep <= min(fromDur, toDur) consistent with `sanitizeTrackTransitions` so adjacent transitions never collide
        clipMax = std::min(clipMax, std::min(fromDur, toDur));
        if (clipMax.value() <= 0) {
            res.reason = "Adjacent clips are too short for a transition";
            return res;
        }

        const ClipHandleLimits outHandles = computeClipMediaHandles(*fromClip, assets, fps);
        const ClipHandleLimits inHandles = computeClipMediaHandles(*toClip, assets, fps);

        RationalTime handleSafeMax = clipMax;
        switch (candidate.alignment) {
            case CutAlignment::In:
                // Pre-cut `[cut - D, cut)`: incoming clip needs `D` of head handle
                handleSafeMax = std::min(clipMax, inHandles.headTimelineHandle);
                break;
            case CutAlignment::Out:
                // Post-cut `[cut, cut + D)`: outgoing clip needs `D` of tail handle
                handleSafeMax = std::min(clipMax, outHandles.tailTimelineHandle);
                break;
            case CutAlignment::Center:
            default: {
                const RationalTime minSideHandle =
                    std::min(outHandles.tailTimelineHandle, inHandles.headTimelineHandle);
                const RationalTime twoSided{minSideHandle.value() * 2, fps};
                handleSafeMax = std::min(clipMax, twoSided);
                break;
            }
        }

        const RationalTime reqDur = candidate.duration.rescaledTo(fps, RoundingMode::Nearest);
        const RationalTime clamped =
            std::max(RationalTime{1, fps}, std::min(reqDur, clipMax));

        Transition adjusted = candidate;
        adjusted.duration = clamped;
        const auto optWin = computeTransitionWindow(track.clips, adjusted);
        if (!optWin.has_value()) {
            res.reason = "Failed to compute cross-clip transition window";
            return res;
        }

        res.valid = true;
        res.maxClipBoundDuration = clipMax;
        res.maxHandleSafeDuration = handleSafeMax;
        res.clampedDuration = clamped;
        res.activeWindow = *optWin;
        res.usedInsufficientHandlesFallback = (clamped > handleSafeMax);
        res.reason = res.usedInsufficientHandlesFallback
                         ? "Limited media handles — holding boundary frames past source limits"
                         : "OK";
        return res;
    }

    // Single-clip In (`!hasFrom && hasTo`) or Single-clip Out (`hasFrom && !hasTo`)
    const Clip* singleClip = hasTo ? toClip : fromClip;
    if (singleClip == nullptr) {
        res.reason = "Target clip not found on track";
        return res;
    }

    const RationalTime clipMax = singleClip->duration.rescaledTo(fps, RoundingMode::Floor);
    if (clipMax.value() <= 0) {
        res.reason = "Clip is too short for a transition";
        return res;
    }

    const RationalTime reqDur = candidate.duration.rescaledTo(fps, RoundingMode::Nearest);
    const RationalTime clamped =
        std::max(RationalTime{1, fps}, std::min(reqDur, clipMax));

    Transition adjusted = candidate;
    adjusted.duration = clamped;
    const auto optWin = computeTransitionWindow(track.clips, adjusted);
    if (!optWin.has_value()) {
        res.reason = "Failed to compute single-clip transition window";
        return res;
    }

    res.valid = true;
    res.maxClipBoundDuration = clipMax;
    res.maxHandleSafeDuration = clipMax;
    res.clampedDuration = clamped;
    res.activeWindow = *optWin;
    res.usedInsufficientHandlesFallback = false;
    res.reason = "OK";
    return res;
}

std::optional<ActiveTransitionEvaluation> TransitionHandleValidator::findActiveTransitionAt(
    const std::vector<Clip>& sortedClips,
    const std::vector<Transition>& transitions,
    const RationalTime& timelineTime) {
    for (const Transition& tr : transitions) {
        const Clip* outClip = nullptr;
        const Clip* inClip = nullptr;
        const auto optWin = computeTransitionWindow(sortedClips, tr, &outClip, &inClip);
        if (!optWin.has_value() || !optWin->contains(timelineTime)) {
            continue;
        }
        const double durSec = optWin->duration().toSecondsDouble();
        if (durSec <= 1e-6) {
            continue;
        }
        const double elapsedSec = (timelineTime - optWin->start()).toSecondsDouble();
        const auto prog = static_cast<float>(std::clamp(elapsedSec / durSec, 0.0, 1.0));
        return ActiveTransitionEvaluation{&tr, *optWin, prog, outClip, inClip};
    }
    return std::nullopt;
}

RationalTime TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
    const Clip& clip,
    const RationalTime& timelineTime,
    std::optional<RationalTime> knownMediaDuration) {
    const RationalTime exactLocal = timelineTime - clip.timelineStart;
    const Rational outRate =
        exactLocal.isValid()
            ? exactLocal.rate()
            : (clip.sourceIn.isValid() ? clip.sourceIn.rate() : timelineTime.rate());
    const RationalTime localOffset = exactLocal.rescaledTo(outRate);

    RationalTime rawSource{0, outRate};
    if (clip.timeRemap.isFreezeFrame()) {
        rawSource = clip.mapToSourceTime(localOffset);
    } else if (clip.timeRemap.mode == TimeRemapMode::Constant) {
        const double safeRate = std::max(1e-4, clip.timeRemap.rate);
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});
        const RationalTime effLocal =
            clip.timeRemap.reverse ? (clip.duration.rescaledTo(outRate) - localOffset) : localOffset;
        const RationalTime scaledDelta =
            effLocal.scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, outRate});
        rawSource = clip.sourceIn.rescaledTo(outRate) + scaledDelta;
    } else {
        if (localOffset.isNegative()) {
            const double startSpd = std::max(
                0.1,
                clip.timeRemap.evaluateInstantaneousSpeed(RationalTime{0, outRate}, clip.duration));
            const double extraSec = localOffset.toSecondsDouble() * startSpd *
                                    (clip.timeRemap.reverse ? -1.0 : 1.0);
            const auto extraTicks =
                static_cast<std::int64_t>(std::llround(extraSec * outRate.toDouble()));
            rawSource = clip.mapToSourceTime(RationalTime{0, outRate}) +
                        RationalTime{extraTicks, outRate};
        } else if (localOffset > clip.duration) {
            const double endSpd = std::max(
                0.1, clip.timeRemap.evaluateInstantaneousSpeed(clip.duration, clip.duration));
            const double extraSec = (localOffset - clip.duration).toSecondsDouble() * endSpd *
                                    (clip.timeRemap.reverse ? -1.0 : 1.0);
            const auto extraTicks =
                static_cast<std::int64_t>(std::llround(extraSec * outRate.toDouble()));
            rawSource = clip.mapToSourceTime(clip.duration) + RationalTime{extraTicks, outRate};
        } else {
            rawSource = clip.mapToSourceTime(localOffset);
        }
    }

    if (rawSource.isNegative()) {
        rawSource = RationalTime{0, outRate};
    }

    if (knownMediaDuration.has_value() && knownMediaDuration->value() > 0) {
        // Clamp slightly inside `[0, assetDur - 1ms]` so EOF boundary seeks always hit last valid frame
        const Rational msRate{1000, 1};
        const RationalTime maxValid =
            std::max(RationalTime{0, msRate},
                     knownMediaDuration->rescaledTo(msRate, RoundingMode::Floor) -
                         RationalTime{1, msRate});
        if (rawSource > maxValid) {
            rawSource = maxValid.rescaledTo(outRate, RoundingMode::Floor);
        }
    }

    return rawSource;
}

} // namespace cutpro::core
