#include <cutpro/core/timeline/trim_tools.h>

#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/transition_handle_validator.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace cutpro::core {

namespace {

[[nodiscard]] const Sequence* findSequenceConst(const Project& project,
                                                const SequenceId& seqId) noexcept {
    const auto it = project.sequences.find(seqId);
    return (it != project.sequences.end()) ? &(it->second) : nullptr;
}

[[nodiscard]] Sequence* findSequenceMut(Project& project, const SequenceId& seqId) noexcept {
    const auto it = project.sequences.find(seqId);
    return (it != project.sequences.end()) ? &(it->second) : nullptr;
}

// Returns finite underlying source media/sequence duration if `clip` references bounded content.
[[nodiscard]] std::optional<RationalTime> lookupFiniteSourceDuration(const Project& project,
                                                                     const Clip& clip) {
    if (clip.timeRemap.isFreezeFrame()) {
        return std::nullopt;
    }
    if (const auto* mediaSrc = std::get_if<MediaClipSource>(&clip.source)) {
        if (const auto it = project.assets.find(mediaSrc->assetId); it != project.assets.end()) {
            const MediaAsset& asset = it->second;
            if (asset.kind == MediaKind::Image) {
                return std::nullopt; // Still images have unbounded duration
            }
            if (asset.duration.isValid() && !asset.duration.isZero() &&
                !asset.duration.isNegative()) {
                return asset.duration;
            }
        }
        return std::nullopt;
    }
    if (const auto* seqSrc = std::get_if<SequenceClipSource>(&clip.source)) {
        if (const auto it = project.sequences.find(seqSrc->sequenceId);
            it != project.sequences.end()) {
            const Sequence& nested = it->second;
            RationalTime maxEnd{0, nested.frameRate};
            for (const Track& t : nested.tracks) {
                for (const Clip& c : t.clips) {
                    const RationalTime e = c.timelineRange().end().rescaledTo(nested.frameRate);
                    if (e > maxEnd) {
                        maxEnd = e;
                    }
                }
            }
            if (maxEnd.value() > 0) {
                return maxEnd;
            }
        }
    }
    return std::nullopt;
}

struct SourceHeadTailHandles {
    bool finite = false;
    RationalTime headTimeline{0, kRate30}; // `sourceIn / rate`
    RationalTime tailTimeline{0, kRate30}; // `(sourceDur - (sourceIn + sourceSpan)) / rate`
};

[[nodiscard]] SourceHeadTailHandles computeRawSourceHeadTailTimeline(const Project& project,
                                                                     const Rational& seqRate,
                                                                     const Clip& clip) {
    SourceHeadTailHandles out;
    out.headTimeline = RationalTime{0, seqRate};
    out.tailTimeline = RationalTime{0, seqRate};

    const auto srcDurOpt = lookupFiniteSourceDuration(project, clip);
    if (!srcDurOpt.has_value()) {
        return out;
    }

    out.finite = true;
    const RationalTime assetDur = *srcDurOpt;
    const double avgRate = std::max(1e-4, clip.timeRemap.averageNormalizedSpeed());
    const Rational invRate =
        Rational::fromDouble(avgRate, 1000000).valueOr(Rational{1, 1}).inverted().valueOr(Rational{1, 1});

    const RationalTime currentSourceSpan = clip.timeRemap.effectiveSourceSpan(clip.duration);
    const RationalTime availHeadSrc = clip.sourceIn;
    const RationalTime availTailSrc = assetDur - (clip.sourceIn + currentSourceSpan);

    out.headTimeline = availHeadSrc.isNegative()
                           ? RationalTime{0, seqRate}
                           : availHeadSrc.scaledBy(invRate, RoundingMode::Floor)
                                 .valueOr(RationalTime{0, seqRate})
                                 .rescaledTo(seqRate, RoundingMode::Floor);
    out.tailTimeline = availTailSrc.isNegative()
                           ? RationalTime{0, seqRate}
                           : availTailSrc.scaledBy(invRate, RoundingMode::Floor)
                                 .valueOr(RationalTime{0, seqRate})
                                 .rescaledTo(seqRate, RoundingMode::Floor);
    return out;
}

enum class BoundReason : std::uint8_t {
    None = 0,
    LeftMedia = 1,
    RightMedia = 2,
    MinDuration = 3,
    NeighborCollision = 4,
    SyncLockCollision = 5,
};

struct TrackedRange {
    std::optional<RationalTime> minVal;
    std::optional<RationalTime> maxVal;
    BoundReason minReason = BoundReason::None;
    BoundReason maxReason = BoundReason::None;

    void constrainMin(const RationalTime& bound, BoundReason reason) {
        if (!minVal.has_value() || bound > *minVal ||
            (bound == *minVal && minReason == BoundReason::None)) {
            minVal = bound;
            minReason = reason;
        }
    }

    void constrainMax(const RationalTime& bound, BoundReason reason) {
        if (!maxVal.has_value() || bound < *maxVal ||
            (bound == *maxVal && maxReason == BoundReason::None)) {
            maxVal = bound;
            maxReason = reason;
        }
    }
};

void revalidateTrackTransitionsWithHandles(const Project& project,
                                           const Rational& seqRate,
                                           Track& track) {
    sanitizeTrackTransitions(track);
    for (Transition& tr : track.transitions) {
        const auto val =
            TransitionHandleValidator::validate(track, project.assets, tr, seqRate);
        if (val.valid && val.clampedDuration.value() > 0 && val.clampedDuration < tr.duration) {
            tr.duration = val.clampedDuration;
        }
    }
    sanitizeTrackTransitions(track);
}

void applyClipEdgeDeltaInPlace(Clip& c, TrimEdge edge, const RationalTime& delta, bool adjustStart) {
    const Rational clipRate = c.duration.rate();
    const RationalTime dClip = delta.rescaledTo(clipRate);
    const bool isFreeze = c.timeRemap.isFreezeFrame();
    const double safeRate =
        (!isFreeze && c.timeRemap.mode == TimeRemapMode::Constant)
            ? std::max(1e-4, c.timeRemap.rate)
            : 1.0;
    const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});

    if (edge == TrimEdge::In) {
        c.duration = (c.duration - dClip).rescaledTo(clipRate);
        if (adjustStart) {
            c.timelineStart = (c.timelineStart + dClip).rescaledTo(c.timelineStart.rate());
        }
        if (!isFreeze && !c.timeRemap.reverse) {
            const RationalTime srcShift =
                dClip.scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, clipRate});
            c.sourceIn = (c.sourceIn + srcShift).rescaledTo(c.sourceIn.rate());
            if (c.sourceIn.isNegative()) {
                c.sourceIn = RationalTime{0, c.sourceIn.rate()};
            }
        }
        shiftClipKeyframesOnHeadTrim(c, dClip);
    } else {
        c.duration = (c.duration + dClip).rescaledTo(clipRate);
        if (!isFreeze && c.timeRemap.reverse) {
            const RationalTime srcShift =
                (-dClip).scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, clipRate});
            c.sourceIn = (c.sourceIn + srcShift).rescaledTo(c.sourceIn.rate());
            if (c.sourceIn.isNegative()) {
                c.sourceIn = RationalTime{0, c.sourceIn.rate()};
            }
        }
    }

    if (!isFreeze && c.timeRemap.constantSourceSpan.has_value()) {
        c.timeRemap.constantSourceSpan =
            c.duration.scaledBy(rateRat, RoundingMode::Nearest).valueOr(c.duration);
    }
    if (c.timeRemap.referenceDuration.has_value()) {
        c.timeRemap.referenceDuration = c.duration;
    }
    if (c.audioSettings.fadeInDuration > c.duration) {
        c.audioSettings.fadeInDuration = c.duration;
    }
    if (c.audioSettings.fadeOutDuration > c.duration) {
        c.audioSettings.fadeOutDuration = c.duration;
    }
}

void populateClampFlags(TrimBounds& bounds,
                        const TrackedRange& range,
                        const RationalTime& requested,
                        const RationalTime& clamped) noexcept {
    auto applyReason = [&](BoundReason r) {
        switch (r) {
            case BoundReason::LeftMedia:
                bounds.hitLeftMediaLimit = true;
                break;
            case BoundReason::RightMedia:
                bounds.hitRightMediaLimit = true;
                break;
            case BoundReason::MinDuration:
                bounds.hitMinDuration = true;
                break;
            case BoundReason::NeighborCollision:
                bounds.hitNeighborCollision = true;
                break;
            case BoundReason::SyncLockCollision:
                bounds.hitSyncLockCollision = true;
                break;
            case BoundReason::None:
            default:
                break;
        }
    };

    if (range.minVal.has_value() && requested <= *range.minVal &&
        (!requested.isZero() || clamped == *range.minVal)) {
        if (requested < *range.minVal || (requested.isNegative() && clamped == *range.minVal)) {
            applyReason(range.minReason);
        }
    }
    if (range.maxVal.has_value() && requested >= *range.maxVal &&
        (!requested.isZero() || clamped == *range.maxVal)) {
        if (requested > *range.maxVal || (!requested.isNegative() && !requested.isZero() &&
                                          clamped == *range.maxVal)) {
            applyReason(range.maxReason);
        }
    }
}

struct RollCutPair {
    std::size_t trackIndex = 0;
    std::size_t leftClipIndex = 0;
    std::size_t rightClipIndex = 0;
};

[[nodiscard]] Result<std::vector<RollCutPair>> resolveRollPairs(const Sequence& seq,
                                                                const ClipId& leftClipId,
                                                                const ClipId& rightClipId,
                                                                bool ignoreLink) {
    const auto leftLocOpt = findClipInSequence(seq, leftClipId);
    const auto rightLocOpt = findClipInSequence(seq, rightClipId);
    if (!leftLocOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Left roll clip '" + leftClipId.value() + "' not found");
    }
    if (!rightLocOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Right roll clip '" + rightClipId.value() + "' not found");
    }
    if (leftLocOpt->trackIndex != rightLocOpt->trackIndex ||
        leftLocOpt->clipIndex + 1U != rightLocOpt->clipIndex) {
        return Err(ErrorCode::InvalidArgument,
                   "Roll trim requires two adjacent clips on the same track");
    }

    const Track& primaryTrack = seq.tracks[leftLocOpt->trackIndex];
    if (primaryTrack.locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot roll cut on locked track '" + primaryTrack.id.value() + "'");
    }

    const Clip& pLeft = primaryTrack.clips[leftLocOpt->clipIndex];
    const Clip& pRight = primaryTrack.clips[rightLocOpt->clipIndex];
    if (pLeft.timelineRange().end() != pRight.timelineStart) {
        return Err(ErrorCode::InvalidState,
                   "Roll trim requires leftClip.end == rightClip.timelineStart (no gap)");
    }

    std::vector<RollCutPair> pairs;
    pairs.push_back(RollCutPair{
        leftLocOpt->trackIndex, leftLocOpt->clipIndex, rightLocOpt->clipIndex});

    if (!ignoreLink && pLeft.linkGroupId.has_value() && pRight.linkGroupId.has_value()) {
        const auto leftSibs = findClipsInLinkGroup(seq, *pLeft.linkGroupId);
        const auto rightSibs = findClipsInLinkGroup(seq, *pRight.linkGroupId);

        for (const ClipLocation& ls : leftSibs) {
            if (ls.trackIndex == leftLocOpt->trackIndex) {
                continue;
            }
            for (const ClipLocation& rs : rightSibs) {
                if (rs.trackIndex == ls.trackIndex && ls.clipIndex + 1U == rs.clipIndex) {
                    const Track& sibTrack = seq.tracks[ls.trackIndex];
                    if (sibTrack.locked) {
                        return Err(ErrorCode::InvalidState,
                                   "Cannot roll linked A/V cut because track '" +
                                       sibTrack.id.value() + "' is locked (hold Alt to split-roll)");
                    }
                    const Clip& sL = sibTrack.clips[ls.clipIndex];
                    const Clip& sR = sibTrack.clips[rs.clipIndex];
                    if (sL.timelineRange().end() == sR.timelineStart) {
                        pairs.push_back(RollCutPair{ls.trackIndex, ls.clipIndex, rs.clipIndex});
                    }
                }
            }
        }
    }

    return pairs;
}

} // namespace

HandleLimitInfo computeClipHandleLimits(const Project& project,
                                        const SequenceId& sequenceId,
                                        const Clip& clip) {
    const Sequence* seq = findSequenceConst(project, sequenceId);
    const Rational seqRate = (seq != nullptr) ? seq->frameRate : clip.duration.rate();

    HandleLimitInfo info;
    info.leftHandleRemaining = RationalTime{0, seqRate};
    info.rightHandleRemaining = RationalTime{0, seqRate};

    const SourceHeadTailHandles raw = computeRawSourceHeadTailTimeline(project, seqRate, clip);
    if (!raw.finite) {
        return info;
    }

    info.hasFiniteLeftLimit = true;
    info.hasFiniteRightLimit = true;
    if (!clip.timeRemap.reverse) {
        info.leftHandleRemaining = raw.headTimeline;
        info.rightHandleRemaining = raw.tailTimeline;
    } else {
        info.leftHandleRemaining = raw.tailTimeline;
        info.rightHandleRemaining = raw.headTimeline;
    }
    info.atLeftMediaLimit = info.leftHandleRemaining.value() <= 0;
    info.atRightMediaLimit = info.rightHandleRemaining.value() <= 0;
    return info;
}

// ---- 1. Ripple Trim ----

Result<TrimBounds> computeRippleTrimBounds(const Project& project,
                                           const SequenceId& sequenceId,
                                           const ClipId& clipId,
                                           TrimEdge edge,
                                           const RationalTime& requestedDelta,
                                           const RippleTrimOptions& options) {
    const Sequence* seq = findSequenceConst(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!requestedDelta.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid requestedDelta");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, !options.ignoreLink);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot ripple trim clip on locked track '" + loc.trackId.value() + "'");
        }
    }

    const Rational seqRate = seq->frameRate;
    const RationalTime minDur = options.minDuration.has_value()
                                    ? options.minDuration->rescaledTo(seqRate, RoundingMode::Ceil)
                                    : RationalTime{1, seqRate};
    if (minDur.isZero() || minDur.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "minDuration must be strictly positive");
    }

    TrackedRange range;
    std::unordered_set<std::size_t> targetTrackSet;

    for (const ClipLocation& loc : targets) {
        targetTrackSet.insert(loc.trackIndex);
        const Clip& c = seq->tracks[loc.trackIndex].clips[loc.clipIndex];
        const HandleLimitInfo handles = computeClipHandleLimits(project, sequenceId, c);

        if (edge == TrimEdge::In) {
            range.constrainMax((c.duration - minDur).rescaledTo(seqRate, RoundingMode::Floor),
                               BoundReason::MinDuration);
            if (handles.hasFiniteLeftLimit) {
                range.constrainMin(-handles.leftHandleRemaining, BoundReason::LeftMedia);
            }
        } else {
            range.constrainMin(-(c.duration - minDur).rescaledTo(seqRate, RoundingMode::Floor),
                               BoundReason::MinDuration);
            if (handles.hasFiniteRightLimit) {
                range.constrainMax(handles.rightHandleRemaining, BoundReason::RightMedia);
            }
        }
    }

    if (options.propagateSyncLock) {
        const RationalTime primaryPivot =
            seq->tracks[targets[0].trackIndex].clips[targets[0].clipIndex].timelineRange().end();

        for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
            if (targetTrackSet.contains(tIdx)) {
                continue;
            }
            const Track& other = seq->tracks[tIdx];
            if (!other.syncLock || other.locked) {
                continue;
            }
            for (std::size_t k = 0; k < other.clips.size(); ++k) {
                if (other.clips[k].timelineStart >= primaryPivot) {
                    const RationalTime floorTime =
                        (k > 0) ? other.clips[k - 1].timelineRange().end()
                                : RationalTime{0, seqRate};
                    const RationalTime maxLeftShift =
                        (other.clips[k].timelineStart - floorTime).rescaledTo(seqRate, RoundingMode::Floor);
                    const RationalTime safeMaxLeft =
                        maxLeftShift.isNegative() ? RationalTime{0, seqRate} : maxLeftShift;
                    if (edge == TrimEdge::Out) {
                        range.constrainMin(-safeMaxLeft, BoundReason::SyncLockCollision);
                    } else {
                        range.constrainMax(safeMaxLeft, BoundReason::SyncLockCollision);
                    }
                    break;
                }
            }
        }
    }

    const Clip& primaryClip = seq->tracks[targets[0].trackIndex].clips[targets[0].clipIndex];
    const HandleLimitInfo primaryHandles = computeClipHandleLimits(project, sequenceId, primaryClip);

    const RationalTime bigBound{100000000LL, seqRate};
    TrimBounds bounds;
    bounds.minDelta = range.minVal.value_or(-bigBound).rescaledTo(seqRate, RoundingMode::Ceil);
    bounds.maxDelta = range.maxVal.value_or(bigBound).rescaledTo(seqRate, RoundingMode::Floor);
    if (bounds.minDelta > bounds.maxDelta) {
        bounds.minDelta = RationalTime{0, seqRate};
        bounds.maxDelta = RationalTime{0, seqRate};
    }

    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime clamped = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    bounds.hasFiniteLeftHandle = primaryHandles.hasFiniteLeftLimit;
    bounds.hasFiniteRightHandle = primaryHandles.hasFiniteRightLimit;
    if (edge == TrimEdge::In) {
        bounds.leftHandleRemaining =
            primaryHandles.hasFiniteLeftLimit
                ? std::max(RationalTime{0, seqRate}, primaryHandles.leftHandleRemaining + clamped)
                : RationalTime{0, seqRate};
        bounds.rightHandleRemaining = primaryHandles.rightHandleRemaining;
    } else {
        bounds.leftHandleRemaining = primaryHandles.leftHandleRemaining;
        bounds.rightHandleRemaining =
            primaryHandles.hasFiniteRightLimit
                ? std::max(RationalTime{0, seqRate}, primaryHandles.rightHandleRemaining - clamped)
                : RationalTime{0, seqRate};
    }

    populateClampFlags(bounds, range, normReq, clamped);
    return bounds;
}

Result<TrimToolResult> rippleTrimClip(Project& project,
                                      const SequenceId& sequenceId,
                                      const ClipId& clipId,
                                      TrimEdge edge,
                                      const RationalTime& requestedDelta,
                                      const RippleTrimOptions& options) {
    const auto boundsRes =
        computeRippleTrimBounds(project, sequenceId, clipId, edge, requestedDelta, options);
    if (!boundsRes) {
        return Err(boundsRes.error().code, boundsRes.error().message);
    }

    TrimClipOptions trimOpts;
    trimOpts.ripplePolicy = RipplePolicy::ForceRipple;
    trimOpts.propagateSyncLock = options.propagateSyncLock;
    trimOpts.trimLinkedClips = !options.ignoreLink;
    trimOpts.ignoreLink = options.ignoreLink;
    trimOpts.minDuration = options.minDuration;

    const auto appliedRes =
        trimClip(project, sequenceId, clipId, edge, requestedDelta, trimOpts);
    if (!appliedRes) {
        return Err(appliedRes.error().code, appliedRes.error().message);
    }

    return TrimToolResult{appliedRes.value(), boundsRes.value()};
}

// ---- 2. Roll Trim ----

Result<TrimBounds> computeRollTrimBounds(const Project& project,
                                         const SequenceId& sequenceId,
                                         const ClipId& leftClipId,
                                         const ClipId& rightClipId,
                                         const RationalTime& requestedDelta,
                                         const RollTrimOptions& options) {
    const Sequence* seq = findSequenceConst(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!requestedDelta.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid requestedDelta in RollTrim");
    }

    const auto pairsRes = resolveRollPairs(*seq, leftClipId, rightClipId, options.ignoreLink);
    if (!pairsRes) {
        return Err(pairsRes.error().code, pairsRes.error().message);
    }
    const auto& pairs = pairsRes.value();

    const Rational seqRate = seq->frameRate;
    const RationalTime minDur = options.minDuration.has_value()
                                    ? options.minDuration->rescaledTo(seqRate, RoundingMode::Ceil)
                                    : RationalTime{1, seqRate};
    if (minDur.isZero() || minDur.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "minDuration must be > 0");
    }

    TrackedRange range;
    for (const RollCutPair& p : pairs) {
        const Clip& L = seq->tracks[p.trackIndex].clips[p.leftClipIndex];
        const Clip& R = seq->tracks[p.trackIndex].clips[p.rightClipIndex];

        // Duration bounds: L.duration + delta >= minDur, R.duration - delta >= minDur
        range.constrainMin(-(L.duration - minDur).rescaledTo(seqRate, RoundingMode::Floor),
                           BoundReason::MinDuration);
        range.constrainMax((R.duration - minDur).rescaledTo(seqRate, RoundingMode::Floor),
                           BoundReason::MinDuration);

        // Media handle bounds:
        // - Moving cut RIGHT (`delta > 0`) consumes L's right/tail handle (`RightMedia`).
        // - Moving cut LEFT (`delta < 0`) consumes R's left/head handle (`LeftMedia`).
        const HandleLimitInfo hL = computeClipHandleLimits(project, sequenceId, L);
        const HandleLimitInfo hR = computeClipHandleLimits(project, sequenceId, R);
        if (hL.hasFiniteRightLimit) {
            range.constrainMax(hL.rightHandleRemaining, BoundReason::RightMedia);
        }
        if (hR.hasFiniteLeftLimit) {
            range.constrainMin(-hR.leftHandleRemaining, BoundReason::LeftMedia);
        }
    }

    const Clip& pL = seq->tracks[pairs[0].trackIndex].clips[pairs[0].leftClipIndex];
    const Clip& pR = seq->tracks[pairs[0].trackIndex].clips[pairs[0].rightClipIndex];
    const HandleLimitInfo hPL = computeClipHandleLimits(project, sequenceId, pL);
    const HandleLimitInfo hPR = computeClipHandleLimits(project, sequenceId, pR);

    TrimBounds bounds;
    bounds.minDelta = range.minVal.value_or(RationalTime{0, seqRate}).rescaledTo(seqRate, RoundingMode::Ceil);
    bounds.maxDelta = range.maxVal.value_or(RationalTime{0, seqRate}).rescaledTo(seqRate, RoundingMode::Floor);
    if (bounds.minDelta > bounds.maxDelta) {
        bounds.minDelta = RationalTime{0, seqRate};
        bounds.maxDelta = RationalTime{0, seqRate};
    }

    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime clamped = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    // For Roll: `leftHandleRemaining` = incoming R's remaining head handle;
    //           `rightHandleRemaining` = outgoing L's remaining tail handle!
    bounds.hasFiniteLeftHandle = hPR.hasFiniteLeftLimit;
    bounds.hasFiniteRightHandle = hPL.hasFiniteRightLimit;
    bounds.leftHandleRemaining =
        hPR.hasFiniteLeftLimit
            ? std::max(RationalTime{0, seqRate}, hPR.leftHandleRemaining + clamped)
            : RationalTime{0, seqRate};
    bounds.rightHandleRemaining =
        hPL.hasFiniteRightLimit
            ? std::max(RationalTime{0, seqRate}, hPL.rightHandleRemaining - clamped)
            : RationalTime{0, seqRate};

    populateClampFlags(bounds, range, normReq, clamped);
    return bounds;
}

Result<TrimToolResult> rollTrimCut(Project& project,
                                   const SequenceId& sequenceId,
                                   const ClipId& leftClipId,
                                   const ClipId& rightClipId,
                                   const RationalTime& requestedDelta,
                                   const RollTrimOptions& options) {
    const auto boundsRes = computeRollTrimBounds(
        project, sequenceId, leftClipId, rightClipId, requestedDelta, options);
    if (!boundsRes) {
        return Err(boundsRes.error().code, boundsRes.error().message);
    }

    Sequence* seq = findSequenceMut(project, sequenceId);
    const Rational seqRate = seq->frameRate;
    const TrimBounds& bounds = boundsRes.value();
    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime effectiveDelta = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    if (effectiveDelta.isZero()) {
        return TrimToolResult{effectiveDelta, bounds};
    }

    const auto pairsRes = resolveRollPairs(*seq, leftClipId, rightClipId, options.ignoreLink);
    if (!pairsRes) {
        return Err(pairsRes.error().code, pairsRes.error().message);
    }

    for (const RollCutPair& p : pairsRes.value()) {
        Track& track = seq->tracks[p.trackIndex];
        Clip& L = track.clips[p.leftClipIndex];
        Clip& R = track.clips[p.rightClipIndex];

        applyClipEdgeDeltaInPlace(L, TrimEdge::Out, effectiveDelta, /*adjustStart=*/false);
        applyClipEdgeDeltaInPlace(R, TrimEdge::In, effectiveDelta, /*adjustStart=*/true);
        revalidateTrackTransitionsWithHandles(project, seqRate, track);
    }

    return TrimToolResult{effectiveDelta, bounds};
}

// ---- 3. Slip Edit ----

Result<TrimBounds> computeSlipClipBounds(const Project& project,
                                         const SequenceId& sequenceId,
                                         const ClipId& clipId,
                                         const RationalTime& requestedDelta,
                                         const SlipClipOptions& options) {
    const Sequence* seq = findSequenceConst(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!requestedDelta.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid requestedDelta in SlipClip");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, !options.ignoreLink);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    const Rational seqRate = seq->frameRate;
    TrackedRange range;

    for (const ClipLocation& loc : targets) {
        const Track& track = seq->tracks[loc.trackIndex];
        if (track.locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot slip clip on locked track '" + track.id.value() + "'");
        }
        const Clip& c = track.clips[loc.clipIndex];
        if (c.timeRemap.isFreezeFrame()) {
            return Err(ErrorCode::InvalidState, "Cannot slip a freeze-frame clip");
        }
        if (!std::holds_alternative<MediaClipSource>(c.source) &&
            !std::holds_alternative<SequenceClipSource>(c.source)) {
            return Err(ErrorCode::InvalidArgument,
                       "Slip edit requires a media or nested-sequence clip");
        }

        const SourceHeadTailHandles raw = computeRawSourceHeadTailTimeline(project, seqRate, c);
        if (raw.finite) {
            range.constrainMin(-raw.headTimeline, BoundReason::LeftMedia);
            range.constrainMax(raw.tailTimeline, BoundReason::RightMedia);
        } else {
            // Unbounded image/source: cannot slip before sourceIn == 0
            range.constrainMin(RationalTime{0, seqRate}, BoundReason::LeftMedia);
        }
    }

    const Clip& primaryClip = seq->tracks[targets[0].trackIndex].clips[targets[0].clipIndex];
    const SourceHeadTailHandles pRaw =
        computeRawSourceHeadTailTimeline(project, seqRate, primaryClip);

    const RationalTime bigBound{100000000LL, seqRate};
    TrimBounds bounds;
    bounds.minDelta = range.minVal.value_or(-bigBound).rescaledTo(seqRate, RoundingMode::Ceil);
    bounds.maxDelta = range.maxVal.value_or(bigBound).rescaledTo(seqRate, RoundingMode::Floor);
    if (bounds.minDelta > bounds.maxDelta) {
        bounds.minDelta = RationalTime{0, seqRate};
        bounds.maxDelta = RationalTime{0, seqRate};
    }

    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime clamped = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    bounds.hasFiniteLeftHandle = pRaw.finite;
    bounds.hasFiniteRightHandle = pRaw.finite;
    if (pRaw.finite) {
        bounds.leftHandleRemaining =
            std::max(RationalTime{0, seqRate}, pRaw.headTimeline + clamped);
        bounds.rightHandleRemaining =
            std::max(RationalTime{0, seqRate}, pRaw.tailTimeline - clamped);
    }

    populateClampFlags(bounds, range, normReq, clamped);
    return bounds;
}

Result<TrimToolResult> slipClip(Project& project,
                                const SequenceId& sequenceId,
                                const ClipId& clipId,
                                const RationalTime& requestedDelta,
                                const SlipClipOptions& options) {
    const auto boundsRes =
        computeSlipClipBounds(project, sequenceId, clipId, requestedDelta, options);
    if (!boundsRes) {
        return Err(boundsRes.error().code, boundsRes.error().message);
    }

    Sequence* seq = findSequenceMut(project, sequenceId);
    const Rational seqRate = seq->frameRate;
    const TrimBounds& bounds = boundsRes.value();
    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime effectiveDelta = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    if (effectiveDelta.isZero()) {
        return TrimToolResult{effectiveDelta, bounds};
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, !options.ignoreLink);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }

    for (const ClipLocation& loc : targetsRes.value()) {
        Track& track = seq->tracks[loc.trackIndex];
        Clip& c = track.clips[loc.clipIndex];

        const double safeRate =
            (c.timeRemap.mode == TimeRemapMode::Constant) ? std::max(1e-4, c.timeRemap.rate) : 1.0;
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});
        const Rational srcRate = c.sourceIn.rate();

        const RationalTime srcDelta =
            effectiveDelta.scaledBy(rateRat, RoundingMode::Nearest)
                .valueOr(effectiveDelta)
                .rescaledTo(srcRate, RoundingMode::Nearest);

        RationalTime nextSourceIn = (c.sourceIn + srcDelta).rescaledTo(srcRate);
        if (nextSourceIn.isNegative()) {
            nextSourceIn = RationalTime{0, srcRate};
        }
        if (const auto srcDurOpt = lookupFiniteSourceDuration(project, c); srcDurOpt.has_value()) {
            const RationalTime span =
                c.duration.scaledBy(rateRat, RoundingMode::Nearest)
                    .valueOr(c.duration)
                    .rescaledTo(srcRate, RoundingMode::Nearest);
            const RationalTime maxIn = (*srcDurOpt - span).rescaledTo(srcRate, RoundingMode::Floor);
            const RationalTime safeMaxIn =
                maxIn.isNegative() ? RationalTime{0, srcRate} : maxIn;
            if (nextSourceIn > safeMaxIn) {
                nextSourceIn = safeMaxIn;
            }
        }
        c.sourceIn = nextSourceIn;
        revalidateTrackTransitionsWithHandles(project, seqRate, track);
    }

    return TrimToolResult{effectiveDelta, bounds};
}

// ---- 4. Slide Edit ----

Result<TrimBounds> computeSlideClipBounds(const Project& project,
                                          const SequenceId& sequenceId,
                                          const ClipId& clipId,
                                          const RationalTime& requestedDelta,
                                          const SlideClipOptions& options) {
    const Sequence* seq = findSequenceConst(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!requestedDelta.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid requestedDelta in SlideClip");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, !options.ignoreLink);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    const Rational seqRate = seq->frameRate;
    const RationalTime minDur = options.minDuration.has_value()
                                    ? options.minDuration->rescaledTo(seqRate, RoundingMode::Ceil)
                                    : RationalTime{1, seqRate};
    if (minDur.isZero() || minDur.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "minDuration must be > 0");
    }

    TrackedRange range;
    HandleLimitInfo primaryPrevTail{};
    HandleLimitInfo primaryNextHead{};

    for (std::size_t idx = 0; idx < targets.size(); ++idx) {
        const ClipLocation& loc = targets[idx];
        const Track& track = seq->tracks[loc.trackIndex];
        if (track.locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot slide clip on locked track '" + track.id.value() + "'");
        }
        const Clip& c = track.clips[loc.clipIndex];

        const bool hasPrev = (loc.clipIndex > 0);
        const bool touchesPrev =
            hasPrev && (track.clips[loc.clipIndex - 1].timelineRange().end() == c.timelineStart);

        const bool hasNext = (loc.clipIndex + 1U < track.clips.size());
        const bool touchesNext =
            hasNext && (c.timelineRange().end() == track.clips[loc.clipIndex + 1U].timelineStart);

        if (touchesPrev) {
            const Clip& prev = track.clips[loc.clipIndex - 1];
            const HandleLimitInfo hPrev = computeClipHandleLimits(project, sequenceId, prev);
            range.constrainMin(-(prev.duration - minDur).rescaledTo(seqRate, RoundingMode::Floor),
                               BoundReason::MinDuration);
            if (hPrev.hasFiniteRightLimit) {
                range.constrainMax(hPrev.rightHandleRemaining, BoundReason::RightMedia);
            }
            if (idx == 0) {
                primaryPrevTail = hPrev;
            }
        } else {
            const RationalTime leftFloor =
                hasPrev ? track.clips[loc.clipIndex - 1].timelineRange().end()
                        : RationalTime{0, seqRate};
            range.constrainMin((leftFloor - c.timelineStart).rescaledTo(seqRate, RoundingMode::Ceil),
                               BoundReason::NeighborCollision);
        }

        if (touchesNext) {
            const Clip& next = track.clips[loc.clipIndex + 1U];
            const HandleLimitInfo hNext = computeClipHandleLimits(project, sequenceId, next);
            range.constrainMax((next.duration - minDur).rescaledTo(seqRate, RoundingMode::Floor),
                               BoundReason::MinDuration);
            if (hNext.hasFiniteLeftLimit) {
                range.constrainMin(-hNext.leftHandleRemaining, BoundReason::LeftMedia);
            }
            if (idx == 0) {
                primaryNextHead = hNext;
            }
        } else if (hasNext) {
            const RationalTime rightCeil = track.clips[loc.clipIndex + 1U].timelineStart;
            range.constrainMax(
                (rightCeil - c.timelineRange().end()).rescaledTo(seqRate, RoundingMode::Floor),
                BoundReason::NeighborCollision);
        } else {
            // Preserve total sequence duration when no right neighbor exists
            range.constrainMax(RationalTime{0, seqRate}, BoundReason::NeighborCollision);
        }
    }

    TrimBounds bounds;
    bounds.minDelta = range.minVal.value_or(RationalTime{0, seqRate}).rescaledTo(seqRate, RoundingMode::Ceil);
    bounds.maxDelta = range.maxVal.value_or(RationalTime{0, seqRate}).rescaledTo(seqRate, RoundingMode::Floor);
    if (bounds.minDelta > bounds.maxDelta) {
        bounds.minDelta = RationalTime{0, seqRate};
        bounds.maxDelta = RationalTime{0, seqRate};
    }

    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime clamped = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    bounds.hasFiniteLeftHandle = primaryNextHead.hasFiniteLeftLimit;
    bounds.hasFiniteRightHandle = primaryPrevTail.hasFiniteRightLimit;
    bounds.leftHandleRemaining =
        primaryNextHead.hasFiniteLeftLimit
            ? std::max(RationalTime{0, seqRate}, primaryNextHead.leftHandleRemaining + clamped)
            : RationalTime{0, seqRate};
    bounds.rightHandleRemaining =
        primaryPrevTail.hasFiniteRightLimit
            ? std::max(RationalTime{0, seqRate}, primaryPrevTail.rightHandleRemaining - clamped)
            : RationalTime{0, seqRate};

    populateClampFlags(bounds, range, normReq, clamped);
    return bounds;
}

Result<TrimToolResult> slideClip(Project& project,
                                 const SequenceId& sequenceId,
                                 const ClipId& clipId,
                                 const RationalTime& requestedDelta,
                                 const SlideClipOptions& options) {
    const auto boundsRes =
        computeSlideClipBounds(project, sequenceId, clipId, requestedDelta, options);
    if (!boundsRes) {
        return Err(boundsRes.error().code, boundsRes.error().message);
    }

    Sequence* seq = findSequenceMut(project, sequenceId);
    const Rational seqRate = seq->frameRate;
    const TrimBounds& bounds = boundsRes.value();
    const RationalTime normReq = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    const RationalTime effectiveDelta = std::clamp(normReq, bounds.minDelta, bounds.maxDelta);

    if (effectiveDelta.isZero()) {
        return TrimToolResult{effectiveDelta, bounds};
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, !options.ignoreLink);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }

    for (const ClipLocation& loc : targetsRes.value()) {
        Track& track = seq->tracks[loc.trackIndex];
        Clip& c = track.clips[loc.clipIndex];

        const bool touchesPrev =
            (loc.clipIndex > 0) &&
            (track.clips[loc.clipIndex - 1].timelineRange().end() == c.timelineStart);
        const bool touchesNext =
            (loc.clipIndex + 1U < track.clips.size()) &&
            (c.timelineRange().end() == track.clips[loc.clipIndex + 1U].timelineStart);

        if (touchesPrev) {
            applyClipEdgeDeltaInPlace(
                track.clips[loc.clipIndex - 1], TrimEdge::Out, effectiveDelta, false);
        }

        // Active clip's `sourceIn` and `duration` remain 100% invariant!
        c.timelineStart = (c.timelineStart + effectiveDelta).rescaledTo(c.timelineStart.rate());

        if (touchesNext) {
            applyClipEdgeDeltaInPlace(
                track.clips[loc.clipIndex + 1U], TrimEdge::In, effectiveDelta, true);
        }

        revalidateTrackTransitionsWithHandles(project, seqRate, track);
    }

    return TrimToolResult{effectiveDelta, bounds};
}

// ---- 5. J/L-Cut Split-Edit Offset Helper ----

SplitEditOffsetInfo computeSplitEditOffset(const Sequence& sequence,
                                           const LinkGroupId& linkGroupId) {
    SplitEditOffsetInfo info;
    info.inEdgeOffset = RationalTime{0, sequence.frameRate};
    info.outEdgeOffset = RationalTime{0, sequence.frameRate};
    if (linkGroupId.empty()) {
        return info;
    }

    const Clip* videoClip = nullptr;
    const Clip* audioClip = nullptr;
    for (const Track& t : sequence.tracks) {
        for (const Clip& c : t.clips) {
            if (!c.linkGroupId.has_value() || *c.linkGroupId != linkGroupId) {
                continue;
            }
            if (t.type == TrackType::Audio) {
                if (audioClip == nullptr) audioClip = &c;
            } else {
                if (videoClip == nullptr) videoClip = &c;
            }
        }
    }

    if (videoClip == nullptr || audioClip == nullptr) {
        return info;
    }

    const Rational fps = sequence.frameRate;
    info.hasLinkedAvPair = true;
    info.videoClipId = videoClip->id;
    info.audioClipId = audioClip->id;
    info.inEdgeOffset =
        (audioClip->timelineStart - videoClip->timelineStart).rescaledTo(fps, RoundingMode::Nearest);
    info.outEdgeOffset =
        (audioClip->timelineRange().end() - videoClip->timelineRange().end())
            .rescaledTo(fps, RoundingMode::Nearest);
    info.inOffsetFrames = info.inEdgeOffset.toFrameIndex(fps, RoundingMode::Nearest);
    info.outOffsetFrames = info.outEdgeOffset.toFrameIndex(fps, RoundingMode::Nearest);

    const bool hasJ = (info.inOffsetFrames < 0) || (info.outOffsetFrames < 0);
    const bool hasL = (info.inOffsetFrames > 0) || (info.outOffsetFrames > 0);
    if (hasJ && hasL) {
        info.kind = SplitEditKind::Both;
    } else if (hasJ) {
        info.kind = SplitEditKind::JCut;
    } else if (hasL) {
        info.kind = SplitEditKind::LCut;
    } else {
        info.kind = SplitEditKind::None;
    }
    return info;
}

// ---- 6. Pure Dual-Up Trim Monitor Helper ----

TrimMonitorState computeTrimMonitorState(const SequenceSnapshot& snapshot,
                                         const ActiveTrimSession& session) {
    TrimMonitorState out;
    if (session.primaryClipId.empty()) {
        return out;
    }

    const Rational fps = snapshot.frameRate();
    const RationalTime oneFrame{1, fps};

    const TrackSnapshot* targetTrack = nullptr;
    std::size_t primaryIdx = 0;
    for (const TrackSnapshot& t : snapshot.tracks()) {
        const auto& clips = t.clips();
        for (std::size_t i = 0; i < clips.size(); ++i) {
            if (clips[i].id == session.primaryClipId) {
                targetTrack = &t;
                primaryIdx = i;
                break;
            }
        }
        if (targetTrack != nullptr) {
            break;
        }
    }
    if (targetTrack == nullptr) {
        return out;
    }

    // If the user is trimming an Audio clip that has a linked Video clip, prefer the linked Video
    // clip's track for visual `OUT | IN` frame display when available, otherwise use `targetTrack`.
    const auto& trackClips = targetTrack->clips();
    const Clip& primaryClip = trackClips[primaryIdx];

    auto populatePaneFromClipEdge = [&](TrimMonitorPane& pane,
                                        const std::string& label,
                                        const Clip* clipPtr,
                                        bool sampleTailFrame,
                                        const RationalTime& handleRem,
                                        bool hasFinite,
                                        bool atLimit) {
        pane.label = label;
        pane.handleRemaining = handleRem;
        pane.hasFiniteHandle = hasFinite;
        pane.atMediaLimit = atLimit;
        if (clipPtr == nullptr) {
            pane.hasFrame = false;
            return;
        }
        pane.hasFrame = true;
        pane.clipId = clipPtr->id;
        pane.clipName = clipPtr->name;
        if (const auto* ms = std::get_if<MediaClipSource>(&clipPtr->source)) {
            pane.assetId = ms->assetId;
        }
        const RationalTime endMinus1 =
            (clipPtr->duration > oneFrame)
                ? (clipPtr->timelineRange().end() - oneFrame).rescaledTo(fps, RoundingMode::Floor)
                : clipPtr->timelineStart.rescaledTo(fps, RoundingMode::Floor);
        pane.timelineTime = sampleTailFrame
                                ? endMinus1
                                : clipPtr->timelineStart.rescaledTo(fps, RoundingMode::Floor);
        const RationalTime localT =
            sampleTailFrame ? std::max(RationalTime{0, fps}, clipPtr->duration - oneFrame)
                            : RationalTime{0, fps};
        pane.sourceTime = clipPtr->mapToSourceTime(localT);
    };

    out.active = true;
    out.toolMode = session.toolMode;
    out.deltaTime = session.cumulativeAppliedDelta.rescaledTo(fps, RoundingMode::Nearest);
    out.deltaFrames = out.deltaTime.toFrameIndex(fps, RoundingMode::Nearest);
    out.hitSyncLockCollision = session.latestBounds.hitSyncLockCollision;
    out.hitMinDuration = session.latestBounds.hitMinDuration;

    const TrimBounds& b = session.latestBounds;

    switch (session.toolMode) {
        case TrimToolMode::Slip: {
            out.toolBadge = "SLIP";
            populatePaneFromClipEdge(out.leftPane,
                                     "SLIP IN",
                                     &primaryClip,
                                     /*sampleTailFrame=*/false,
                                     b.leftHandleRemaining,
                                     b.hasFiniteLeftHandle,
                                     b.hitLeftMediaLimit ||
                                         (b.hasFiniteLeftHandle && b.leftHandleRemaining.value() <= 0));
            populatePaneFromClipEdge(out.rightPane,
                                     "SLIP OUT",
                                     &primaryClip,
                                     /*sampleTailFrame=*/true,
                                     b.rightHandleRemaining,
                                     b.hasFiniteRightHandle,
                                     b.hitRightMediaLimit ||
                                         (b.hasFiniteRightHandle && b.rightHandleRemaining.value() <= 0));
            break;
        }

        case TrimToolMode::Slide: {
            out.toolBadge = "SLIDE";
            const Clip* prevClip = (primaryIdx > 0) ? &trackClips[primaryIdx - 1] : nullptr;
            const Clip* nextClip =
                (primaryIdx + 1U < trackClips.size()) ? &trackClips[primaryIdx + 1U] : nullptr;

            populatePaneFromClipEdge(out.leftPane,
                                     prevClip ? "PREV OUT" : "START",
                                     prevClip,
                                     /*sampleTailFrame=*/true,
                                     b.rightHandleRemaining,
                                     b.hasFiniteRightHandle,
                                     b.hitRightMediaLimit ||
                                         (b.hasFiniteRightHandle && b.rightHandleRemaining.value() <= 0));
            populatePaneFromClipEdge(out.rightPane,
                                     nextClip ? "NEXT IN" : "END",
                                     nextClip,
                                     /*sampleTailFrame=*/false,
                                     b.leftHandleRemaining,
                                     b.hasFiniteLeftHandle,
                                     b.hitLeftMediaLimit ||
                                         (b.hasFiniteLeftHandle && b.leftHandleRemaining.value() <= 0));
            break;
        }

        case TrimToolMode::Roll: {
            out.toolBadge = "ROLL";
            const Clip* leftClip = &primaryClip;
            const Clip* rightClip = nullptr;
            if (!session.secondaryClipId.empty()) {
                for (const Clip& c : trackClips) {
                    if (c.id == session.secondaryClipId) {
                        rightClip = &c;
                        break;
                    }
                }
            } else if (primaryIdx + 1U < trackClips.size()) {
                rightClip = &trackClips[primaryIdx + 1U];
            }

            populatePaneFromClipEdge(out.leftPane,
                                     "OUT",
                                     leftClip,
                                     /*sampleTailFrame=*/true,
                                     b.rightHandleRemaining,
                                     b.hasFiniteRightHandle,
                                     b.hitRightMediaLimit ||
                                         (b.hasFiniteRightHandle && b.rightHandleRemaining.value() <= 0));
            populatePaneFromClipEdge(out.rightPane,
                                     "IN",
                                     rightClip,
                                     /*sampleTailFrame=*/false,
                                     b.leftHandleRemaining,
                                     b.hasFiniteLeftHandle,
                                     b.hitLeftMediaLimit ||
                                         (b.hasFiniteLeftHandle && b.leftHandleRemaining.value() <= 0));
            break;
        }

        case TrimToolMode::Ripple:
        case TrimToolMode::Select:
        default: {
            out.toolBadge = (session.toolMode == TrimToolMode::Ripple) ? "RIPPLE" : "TRIM";
            if (session.edge == TrimEdge::Out) {
                const Clip* nextClip =
                    (primaryIdx + 1U < trackClips.size()) ? &trackClips[primaryIdx + 1U] : nullptr;
                populatePaneFromClipEdge(
                    out.leftPane,
                    "OUT",
                    &primaryClip,
                    /*sampleTailFrame=*/true,
                    b.rightHandleRemaining,
                    b.hasFiniteRightHandle,
                    b.hitRightMediaLimit ||
                        (b.hasFiniteRightHandle && b.rightHandleRemaining.value() <= 0));
                populatePaneFromClipEdge(
                    out.rightPane, nextClip ? "IN" : "END", nextClip, false, {}, false, false);
            } else {
                const Clip* prevClip = (primaryIdx > 0) ? &trackClips[primaryIdx - 1] : nullptr;
                populatePaneFromClipEdge(
                    out.leftPane, prevClip ? "OUT" : "START", prevClip, true, {}, false, false);
                populatePaneFromClipEdge(
                    out.rightPane,
                    "IN",
                    &primaryClip,
                    /*sampleTailFrame=*/false,
                    b.leftHandleRemaining,
                    b.hasFiniteLeftHandle,
                    b.hitLeftMediaLimit ||
                        (b.hasFiniteLeftHandle && b.leftHandleRemaining.value() <= 0));
            }
            break;
        }
    }

    return out;
}

} // namespace cutpro::core
