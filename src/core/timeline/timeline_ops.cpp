#include <cutpro/core/timeline/timeline_ops.h>

#include <cutpro/core/timeline/link_group.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace cutpro::core {

namespace {

[[nodiscard]] bool shouldUseRipple(const Track& track, RipplePolicy policy) noexcept {
    switch (policy) {
        case RipplePolicy::ForceFree:
            return false;
        case RipplePolicy::ForceRipple:
            return true;
        case RipplePolicy::AutoTrackMode:
            return track.magnetic;
    }
    return false;
}

[[nodiscard]] Sequence* findSequenceMut(Project& project, const SequenceId& seqId) {
    const auto it = project.sequences.find(seqId);
    return it != project.sequences.end() ? &(it->second) : nullptr;
}

[[nodiscard]] std::optional<std::size_t> findTrackIndex(const Sequence& seq,
                                                        const TrackId& trackId) noexcept {
    for (std::size_t i = 0; i < seq.tracks.size(); ++i) {
        if (seq.tracks[i].id == trackId) {
            return i;
        }
    }
    return std::nullopt;
}

void sortTrackClips(Track& track) {
    std::stable_sort(track.clips.begin(),
                     track.clips.end(),
                     [](const Clip& a, const Clip& b) noexcept {
                         return a.timelineStart < b.timelineStart;
                     });
}

[[nodiscard]] bool clipIdExistsInSequence(const Sequence& seq, const ClipId& id) noexcept {
    return findClipInSequence(seq, id).has_value();
}

[[nodiscard]] ClipId generateUniqueSplitClipId(const Sequence& seq,
                                               const ClipId& baseId,
                                               const std::unordered_set<ClipId>& reserved) {
    for (std::uint32_t counter = 1;; ++counter) {
        const ClipId candidate{baseId.value() + "_split_" + std::to_string(counter)};
        if (!clipIdExistsInSequence(seq, candidate) && !reserved.contains(candidate)) {
            return candidate;
        }
    }
}

[[nodiscard]] LinkGroupId generateUniqueLinkGroupId(const Sequence& seq,
                                                    const LinkGroupId& baseGroup) {
    for (std::uint32_t counter = 1;; ++counter) {
        const LinkGroupId candidate{baseGroup.value() + "_split_" + std::to_string(counter)};
        if (findClipsInLinkGroup(seq, candidate).empty()) {
            return candidate;
        }
    }
}

// ---- Keyframe splitting & shifting helpers ----

template <typename T>
void trimAnimatableLeftPart(AnimatableProperty<T>& prop, const RationalTime& localCutTime) {
    if (!prop.isAnimated()) {
        return;
    }
    const T cutValue = prop.evaluate(localCutTime);
    const bool hadTrailingFrames = prop.keyframes().back().time > localCutTime;

    std::vector<Keyframe<T>> kept;
    bool exactHit = false;
    for (const Keyframe<T>& kf : prop.keyframes()) {
        if (kf.time <= localCutTime) {
            if (kf.time == localCutTime) {
                exactHit = true;
            }
            kept.push_back(kf);
        }
    }

    if (hadTrailingFrames && !exactHit && !kept.empty() &&
        kept.back().interpolation != InterpolationMode::Hold) {
        kept.push_back(Keyframe<T>{
            localCutTime,
            cutValue,
            InterpolationMode::Linear,
            TangentMode::Broken,
        });
    }
    prop.setKeyframes(std::move(kept));
}

template <typename T>
void shiftAnimatableHeadByDelta(AnimatableProperty<T>& prop, const RationalTime& headDelta) {
    if (!prop.isAnimated() || headDelta.isZero()) {
        return;
    }

    const Rational rate = headDelta.rate();
    const RationalTime zeroTime{0, rate};

    if (!headDelta.isNegative()) {
        // Head trimmed inward by +headDelta: sample at headDelta and shift remaining frames left
        const T startValue = prop.evaluate(headDelta);
        InterpolationMode startInterp = InterpolationMode::Linear;
        for (const Keyframe<T>& kf : prop.keyframes()) {
            if (kf.time <= headDelta) {
                startInterp = (kf.interpolation == InterpolationMode::Hold)
                                  ? InterpolationMode::Hold
                                  : InterpolationMode::Linear;
            }
        }

        const bool hadEarlierFrames = prop.keyframes().front().time < headDelta;
        std::vector<Keyframe<T>> shifted;
        bool hasZeroFrame = false;
        for (Keyframe<T> kf : prop.keyframes()) {
            if (kf.time >= headDelta) {
                kf.time = (kf.time - headDelta).rescaledTo(kf.time.rate());
                if (kf.time == zeroTime) {
                    hasZeroFrame = true;
                }
                shifted.push_back(std::move(kf));
            }
        }

        if (hadEarlierFrames && !hasZeroFrame) {
            shifted.insert(shifted.begin(),
                           Keyframe<T>{zeroTime, startValue, startInterp, TangentMode::Broken});
        }
        prop.setKeyframes(std::move(shifted));
    } else {
        // Head extended earlier by |headDelta|: shift existing keyframes right so they stay on same media frames
        const RationalTime rightShift = -headDelta;
        std::vector<Keyframe<T>> shifted;
        shifted.reserve(prop.keyframes().size());
        for (Keyframe<T> kf : prop.keyframes()) {
            kf.time = (kf.time + rightShift).rescaledTo(kf.time.rate());
            shifted.push_back(std::move(kf));
        }
        prop.setKeyframes(std::move(shifted));
    }
}

void applyTransformLeftCut(Transform2D& tr, const RationalTime& cutTime) {
    trimAnimatableLeftPart(tr.position, cutTime);
    trimAnimatableLeftPart(tr.scale, cutTime);
    trimAnimatableLeftPart(tr.rotationDegrees, cutTime);
    trimAnimatableLeftPart(tr.anchor, cutTime);
    trimAnimatableLeftPart(tr.crop.left, cutTime);
    trimAnimatableLeftPart(tr.crop.top, cutTime);
    trimAnimatableLeftPart(tr.crop.right, cutTime);
    trimAnimatableLeftPart(tr.crop.bottom, cutTime);
}

void applyTransformHeadShift(Transform2D& tr, const RationalTime& headDelta) {
    shiftAnimatableHeadByDelta(tr.position, headDelta);
    shiftAnimatableHeadByDelta(tr.scale, headDelta);
    shiftAnimatableHeadByDelta(tr.rotationDegrees, headDelta);
    shiftAnimatableHeadByDelta(tr.anchor, headDelta);
    shiftAnimatableHeadByDelta(tr.crop.left, headDelta);
    shiftAnimatableHeadByDelta(tr.crop.top, headDelta);
    shiftAnimatableHeadByDelta(tr.crop.right, headDelta);
    shiftAnimatableHeadByDelta(tr.crop.bottom, headDelta);
}

void applyMaskLeftCut(Mask& m, const RationalTime& cutTime) {
    trimAnimatableLeftPart(m.rect, cutTime);
    trimAnimatableLeftPart(m.path, cutTime);
    trimAnimatableLeftPart(m.feather, cutTime);
    trimAnimatableLeftPart(m.opacity, cutTime);
    trimAnimatableLeftPart(m.expansion, cutTime);
    if (m.trackerBinding.has_value()) {
        applyTransformLeftCut(m.trackerBinding->trackedTransform, cutTime);
    }
}

void applyMaskHeadShift(Mask& m, const RationalTime& headDelta) {
    shiftAnimatableHeadByDelta(m.rect, headDelta);
    shiftAnimatableHeadByDelta(m.path, headDelta);
    shiftAnimatableHeadByDelta(m.feather, headDelta);
    shiftAnimatableHeadByDelta(m.opacity, headDelta);
    shiftAnimatableHeadByDelta(m.expansion, headDelta);
    if (m.trackerBinding.has_value()) {
        applyTransformHeadShift(m.trackerBinding->trackedTransform, headDelta);
    }
}

void applyParamMapLeftCut(ParameterMap& params, const RationalTime& cutTime) {
    for (auto& [_, val] : params) {
        std::visit(
            [&](auto& typedVal) {
                using V = std::decay_t<decltype(typedVal)>;
                if constexpr (std::is_same_v<V, AnimatableProperty<float>> ||
                              std::is_same_v<V, AnimatableProperty<Vec2>> ||
                              std::is_same_v<V, AnimatableProperty<ColorRGBA>>) {
                    trimAnimatableLeftPart(typedVal, cutTime);
                }
            },
            val);
    }
}

void applyParamMapHeadShift(ParameterMap& params, const RationalTime& headDelta) {
    for (auto& [_, val] : params) {
        std::visit(
            [&](auto& typedVal) {
                using V = std::decay_t<decltype(typedVal)>;
                if constexpr (std::is_same_v<V, AnimatableProperty<float>> ||
                              std::is_same_v<V, AnimatableProperty<Vec2>> ||
                              std::is_same_v<V, AnimatableProperty<ColorRGBA>>) {
                    shiftAnimatableHeadByDelta(typedVal, headDelta);
                }
            },
            val);
    }
}

void applyAllClipPropsLeftCut(Clip& clip, const RationalTime& cutTime) {
    trimAnimatableLeftPart(clip.opacity, cutTime);
    applyTransformLeftCut(clip.transform, cutTime);
    trimAnimatableLeftPart(clip.colorGrade.lut.intensity, cutTime);
    for (Mask& m : clip.masks) {
        applyMaskLeftCut(m, cutTime);
    }
    for (EffectInstance& fx : clip.effects) {
        applyParamMapLeftCut(fx.parameters, cutTime);
        for (Mask& em : fx.masks) {
            applyMaskLeftCut(em, cutTime);
        }
    }
    trimAnimatableLeftPart(clip.audioSettings.gainDb, cutTime);
    trimAnimatableLeftPart(clip.audioSettings.pan, cutTime);
}

void applyAllClipPropsHeadShift(Clip& clip, const RationalTime& headDelta) {
    shiftAnimatableHeadByDelta(clip.opacity, headDelta);
    applyTransformHeadShift(clip.transform, headDelta);
    shiftAnimatableHeadByDelta(clip.colorGrade.lut.intensity, headDelta);
    for (Mask& m : clip.masks) {
        applyMaskHeadShift(m, headDelta);
    }
    for (EffectInstance& fx : clip.effects) {
        applyParamMapHeadShift(fx.parameters, headDelta);
        for (Mask& em : fx.masks) {
            applyMaskHeadShift(em, headDelta);
        }
    }
    shiftAnimatableHeadByDelta(clip.audioSettings.gainDb, headDelta);
    shiftAnimatableHeadByDelta(clip.audioSettings.pan, headDelta);
}

// Splits a single Clip value at `localSplitOffset` in (0, original.duration) into {left, right}
[[nodiscard]] std::pair<Clip, Clip> splitSingleClipValue(const Clip& original,
                                                         const RationalTime& localSplitOffset,
                                                         const ClipId& newRightId) {
    const Rational clipRate = original.duration.rate();
    const RationalTime leftDur = localSplitOffset.rescaledTo(clipRate);
    const RationalTime rightDur = (original.duration - leftDur).rescaledTo(clipRate);

    Clip left = original;
    Clip right = original;
    right.id = newRightId;

    left.timelineStart = original.timelineStart;
    left.duration = leftDur;

    right.timelineStart = (original.timelineStart + leftDur).rescaledTo(original.timelineStart.rate());
    right.duration = rightDur;

    if (original.timeRemap.mode == TimeRemapMode::Constant) {
        const double safeRate = std::max(1e-4, original.timeRemap.rate);
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});
        const Rational sourceRate = original.sourceIn.rate();

        if (!original.timeRemap.reverse) {
            // Forward: left starts at original.sourceIn; right starts at original.sourceIn + leftDur * rate
            left.sourceIn = original.sourceIn;
            const RationalTime sourceAdvance =
                leftDur.scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, clipRate});
            right.sourceIn = (original.sourceIn + sourceAdvance).rescaledTo(sourceRate);
        } else {
            // Reverse: original covers [sourceIn, sourceIn + (leftDur + rightDur) * rate] backwards.
            // Left plays [sourceIn + rightDur * rate .. end] backwards; right plays [sourceIn .. sourceIn + rightDur * rate] backwards!
            const RationalTime rightSourceSpan =
                rightDur.scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, clipRate});
            left.sourceIn = (original.sourceIn + rightSourceSpan).rescaledTo(sourceRate);
            right.sourceIn = original.sourceIn;
        }

        if (left.timeRemap.referenceDuration.has_value()) {
            left.timeRemap.referenceDuration = leftDur;
        }
        if (right.timeRemap.referenceDuration.has_value()) {
            right.timeRemap.referenceDuration = rightDur;
        }
    } else {
        // SpeedRampCurve mode
        const double splitSec = std::max(0.0, original.timeRemap.speedRampOffsetSeconds.evaluate(leftDur));
        trimAnimatableLeftPart(left.timeRemap.speedRampOffsetSeconds, leftDur);

        shiftAnimatableHeadByDelta(right.timeRemap.speedRampOffsetSeconds, leftDur);
        if (!original.timeRemap.reverse) {
            std::vector<Keyframe<double>> adjFrames =
                right.timeRemap.speedRampOffsetSeconds.keyframes();
            for (Keyframe<double>& kf : adjFrames) {
                kf.value = std::max(0.0, kf.value - splitSec);
            }
            right.timeRemap.speedRampOffsetSeconds.setKeyframes(std::move(adjFrames));

            const auto advTicks = static_cast<std::int64_t>(
                std::llround(splitSec * original.sourceIn.rate().toDouble()));
            right.sourceIn =
                original.sourceIn + RationalTime{advTicks, original.sourceIn.rate()};
        }
    }

    // Preserve and offset clip-local keyframes cleanly
    applyAllClipPropsLeftCut(left, leftDur);
    applyAllClipPropsHeadShift(right, leftDur);

    // Preserve fade-in on left half only, fade-out on right half only (clamped to half duration)
    left.audioSettings.fadeOutDuration = RationalTime{0, left.audioSettings.fadeOutDuration.rate()};
    if (left.audioSettings.fadeInDuration > left.duration) {
        left.audioSettings.fadeInDuration = left.duration;
    }
    right.audioSettings.fadeInDuration = RationalTime{0, right.audioSettings.fadeInDuration.rate()};
    if (right.audioSettings.fadeOutDuration > right.duration) {
        right.audioSettings.fadeOutDuration = right.duration;
    }

    return {std::move(left), std::move(right)};
}

// Rebinds outgoing transitions from `oldClipId` to `newRightClipId` when `oldClipId` was split
void rebindTransitionsAfterSplit(Track& track,
                                 const ClipId& oldClipId,
                                 const ClipId& newRightClipId) {
    for (Transition& tr : track.transitions) {
        if (tr.fromClipId == oldClipId) {
            tr.fromClipId = newRightClipId;
        }
    }
}

// Shifts clips on `track` whose `timelineStart >= ripplePivot` by `delta` (positive = right, negative = left).
// For negative `delta` on sync-locked secondary tracks, clamps shift so clips never cross < 0 or collide with earlier clips.
void shiftDownstreamClipsOnTrack(Track& track,
                                 const RationalTime& ripplePivot,
                                 const RationalTime& delta,
                                 const Sequence& seq,
                                 std::unordered_set<ClipId>& reservedSplitIds,
                                 bool splitStraddlingAtPivot) {
    if (delta.isZero() || track.locked) {
        return;
    }

    if (splitStraddlingAtPivot && !delta.isNegative()) {
        for (std::size_t i = 0; i < track.clips.size(); ++i) {
            const Clip& c = track.clips[i];
            if (c.timelineStart < ripplePivot && ripplePivot < c.timelineRange().end()) {
                const ClipId rightId = generateUniqueSplitClipId(seq, c.id, reservedSplitIds);
                reservedSplitIds.insert(rightId);
                auto [leftHalf, rightHalf] =
                    splitSingleClipValue(c, ripplePivot - c.timelineStart, rightId);
                rebindTransitionsAfterSplit(track, c.id, rightId);
                track.clips[i] = std::move(leftHalf);
                track.clips.insert(track.clips.begin() + static_cast<std::ptrdiff_t>(i + 1),
                                   std::move(rightHalf));
                break;
            }
        }
    }

    if (!delta.isNegative()) {
        for (Clip& c : track.clips) {
            if (c.timelineStart >= ripplePivot) {
                c.timelineStart = (c.timelineStart + delta).rescaledTo(c.timelineStart.rate());
            }
        }
    } else {
        // Left shift (delta < 0): process left-to-right so floor against previous clip end is honored
        RationalTime floorTime{0, seq.frameRate};
        for (Clip& c : track.clips) {
            if (c.timelineStart >= ripplePivot) {
                RationalTime proposed = c.timelineStart + delta;
                if (proposed < floorTime) {
                    proposed = floorTime;
                }
                c.timelineStart = proposed.rescaledTo(c.timelineStart.rate());
            }
            floorTime = c.timelineRange().end();
        }
    }

    sortTrackClips(track);
    sanitizeTrackTransitions(track);
}

// Overwrites the interval [ovStart, ovEnd) on `track` without inserting a replacement clip yet
void carveRangeOnTrack(Sequence& seq,
                       Track& track,
                       const RationalTime& ovStart,
                       const RationalTime& ovEnd,
                       std::unordered_set<ClipId>& reservedIds) {
    std::vector<Clip> updated;
    updated.reserve(track.clips.size() + 1);

    for (const Clip& existing : track.clips) {
        const RationalTime exStart = existing.timelineStart;
        const RationalTime exEnd = existing.timelineRange().end();

        if (exEnd <= ovStart || exStart >= ovEnd) {
            // 1. Disjoint
            updated.push_back(existing);
            continue;
        }

        if (exStart >= ovStart && exEnd <= ovEnd) {
            // 2. Full swallow -> dropped
            continue;
        }

        if (exStart < ovStart && exEnd > ovEnd) {
            // 3. Middle split into [exStart, ovStart) and [ovEnd, exEnd)
            const ClipId midId = generateUniqueSplitClipId(seq, existing.id, reservedIds);
            reservedIds.insert(midId);
            const ClipId rightId = generateUniqueSplitClipId(seq, existing.id, reservedIds);
            reservedIds.insert(rightId);

            auto [leftPiece, midAndRight] =
                splitSingleClipValue(existing, ovStart - exStart, midId);
            auto [swallowedMid, rightPiece] =
                splitSingleClipValue(midAndRight, ovEnd - ovStart, rightId);
            (void)swallowedMid;

            rebindTransitionsAfterSplit(track, existing.id, rightPiece.id);
            updated.push_back(std::move(leftPiece));
            updated.push_back(std::move(rightPiece));
            continue;
        }

        if (exStart < ovStart) {
            // 4. Left overhang: keep [exStart, ovStart)
            const ClipId dummyRightId = generateUniqueSplitClipId(seq, existing.id, reservedIds);
            auto [leftPiece, discardedRight] =
                splitSingleClipValue(existing, ovStart - exStart, dummyRightId);
            (void)discardedRight;
            updated.push_back(std::move(leftPiece));
            continue;
        }

        // 5. Right overhang: keep [ovEnd, exEnd) with original ID
        const ClipId tempRightId{existing.id.value() + "_tmp"};
        auto [discardedLeft, rightPiece] =
            splitSingleClipValue(existing, ovEnd - exStart, tempRightId);
        (void)discardedLeft;
        rightPiece.id = existing.id;
        updated.push_back(std::move(rightPiece));
    }

    track.clips = std::move(updated);
}

} // namespace

Result<void> validateClipTrackCompatibility(const Project& project,
                                            const SequenceId& hostSequenceId,
                                            TrackType trackType,
                                            const ClipSource& source) {
    if (const auto* seqSrc = std::get_if<SequenceClipSource>(&source)) {
        if (!project.sequences.contains(seqSrc->sequenceId)) {
            return Err(ErrorCode::NotFound,
                       "Referenced nested sequence '" + seqSrc->sequenceId.value() +
                           "' does not exist");
        }
        if (project.wouldCreateCycle(hostSequenceId, seqSrc->sequenceId)) {
            return Err(ErrorCode::CycleDetected,
                       "Nesting sequence '" + seqSrc->sequenceId.value() + "' inside '" +
                           hostSequenceId.value() + "' would create a cycle");
        }
    }

    switch (trackType) {
        case TrackType::Caption:
            if (!std::holds_alternative<TextClipSource>(source)) {
                return Err(ErrorCode::InvalidArgument,
                           "Caption tracks only accept TextClipSource items");
            }
            return Result<void>::ok();

        case TrackType::Audio: {
            if (std::holds_alternative<AdjustmentLayerSource>(source) ||
                std::holds_alternative<TextClipSource>(source) ||
                std::holds_alternative<StickerClipSource>(source) ||
                std::holds_alternative<SolidColorSource>(source)) {
                return Err(ErrorCode::InvalidArgument,
                           "Visual generator clips cannot be placed on an Audio track");
            }
            if (const auto* mediaSrc = std::get_if<MediaClipSource>(&source)) {
                if (const auto it = project.assets.find(mediaSrc->assetId);
                    it != project.assets.end()) {
                    const MediaKind k = it->second.kind;
                    if (k != MediaKind::Audio && k != MediaKind::VideoAudio) {
                        return Err(ErrorCode::InvalidArgument,
                                   "MediaAsset '" + mediaSrc->assetId.value() +
                                       "' has no audio stream for an Audio track");
                    }
                }
            }
            return Result<void>::ok();
        }

        case TrackType::Video: {
            if (const auto* mediaSrc = std::get_if<MediaClipSource>(&source)) {
                if (const auto it = project.assets.find(mediaSrc->assetId);
                    it != project.assets.end()) {
                    if (it->second.kind == MediaKind::Audio ||
                        it->second.kind == MediaKind::Font ||
                        it->second.kind == MediaKind::Lut) {
                        return Err(ErrorCode::InvalidArgument,
                                   "Non-visual MediaAsset '" + mediaSrc->assetId.value() +
                                       "' cannot be placed on a Video track");
                    }
                }
            }
            return Result<void>::ok();
        }
    }

    return Result<void>::ok();
}

void sanitizeTrackTransitions(Track& track) {
    sortTrackClips(track);

    std::unordered_map<ClipId, std::size_t> indexById;
    indexById.reserve(track.clips.size());
    for (std::size_t i = 0; i < track.clips.size(); ++i) {
        indexById.emplace(track.clips[i].id, i);
    }

    std::vector<Transition> validTransitions;
    validTransitions.reserve(track.transitions.size());

    for (Transition tr : track.transitions) {
        const bool hasFrom = !tr.fromClipId.empty();
        const bool hasTo = !tr.toClipId.empty();
        if (!hasFrom && !hasTo) {
            continue;
        }
        if (!tr.duration.isValid() || tr.duration.isZero() || tr.duration.isNegative()) {
            continue;
        }

        if (hasFrom && hasTo) {
            const auto fromIt = indexById.find(tr.fromClipId);
            const auto toIt = indexById.find(tr.toClipId);
            if (fromIt == indexById.end() || toIt == indexById.end()) {
                continue;
            }
            const Clip& fromClip = track.clips[fromIt->second];
            const Clip& toClip = track.clips[toIt->second];
            // Cross-clip transition requires the two clips to touch directly at a cut boundary
            if (fromClip.timelineRange().end() != toClip.timelineStart) {
                continue;
            }

            const RationalTime maxAllowed = std::min(fromClip.duration, toClip.duration);
            if (tr.duration > maxAllowed) {
                tr.duration = maxAllowed.rescaledTo(tr.duration.rate(), RoundingMode::Floor);
            }
            if (!tr.duration.isZero() && !tr.duration.isNegative()) {
                validTransitions.push_back(std::move(tr));
            }
        } else if (hasFrom) {
            const auto fromIt = indexById.find(tr.fromClipId);
            if (fromIt == indexById.end()) {
                continue;
            }
            const Clip& fromClip = track.clips[fromIt->second];
            if (tr.duration > fromClip.duration) {
                tr.duration = fromClip.duration.rescaledTo(tr.duration.rate(), RoundingMode::Floor);
            }
            if (!tr.duration.isZero() && !tr.duration.isNegative()) {
                validTransitions.push_back(std::move(tr));
            }
        } else {
            const auto toIt = indexById.find(tr.toClipId);
            if (toIt == indexById.end()) {
                continue;
            }
            const Clip& toClip = track.clips[toIt->second];
            if (tr.duration > toClip.duration) {
                tr.duration = toClip.duration.rescaledTo(tr.duration.rate(), RoundingMode::Floor);
            }
            if (!tr.duration.isZero() && !tr.duration.isNegative()) {
                validTransitions.push_back(std::move(tr));
            }
        }
    }

    track.transitions = std::move(validTransitions);
}

Result<void> insertClip(Project& project,
                        const SequenceId& sequenceId,
                        const TrackId& trackId,
                        Clip newClip,
                        const InsertClipOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    const auto tIdxOpt = findTrackIndex(*seq, trackId);
    if (!tIdxOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Track '" + trackId.value() + "' not found");
    }

    Track& targetTrack = seq->tracks[*tIdxOpt];
    if (targetTrack.locked) {
        return Err(ErrorCode::InvalidState, "Cannot insert clip onto locked track '" + trackId.value() + "'");
    }
    if (newClip.id.empty()) {
        return Err(ErrorCode::InvalidArgument, "ClipId cannot be empty");
    }
    if (clipIdExistsInSequence(*seq, newClip.id)) {
        return Err(ErrorCode::AlreadyExists,
                   "ClipId '" + newClip.id.value() + "' already exists in sequence");
    }
    if (!newClip.timelineStart.isValid() || newClip.timelineStart.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Clip timelineStart must be >= 0");
    }
    if (!newClip.duration.isValid() || newClip.duration.isZero() || newClip.duration.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Clip duration must be > 0");
    }

    if (const auto compat =
            validateClipTrackCompatibility(project, sequenceId, targetTrack.type, newClip.source);
        !compat) {
        return compat;
    }

    const bool useRipple = shouldUseRipple(targetTrack, options.ripplePolicy);
    if (!useRipple) {
        const TimeRange newRange = newClip.timelineRange();
        for (const Clip& existing : targetTrack.clips) {
            if (existing.timelineRange().overlaps(newRange)) {
                return Err(ErrorCode::InvalidState,
                           "InsertClip overlaps existing clip '" + existing.id.value() +
                               "' on non-magnetic track (use OverwriteClip or ForceRipple)");
            }
        }
        targetTrack.clips.push_back(std::move(newClip));
        sortTrackClips(targetTrack);
        sanitizeTrackTransitions(targetTrack);
        return Result<void>::ok();
    }

    // Magnetic / Ripple insert: split straddling clip at insertion time and shift downstream right
    std::unordered_set<ClipId> reservedIds{newClip.id};
    const RationalTime insertPivot = newClip.timelineStart;
    const RationalTime shiftRight = newClip.duration;

    shiftDownstreamClipsOnTrack(targetTrack, insertPivot, shiftRight, *seq, reservedIds, /*splitStraddlingAtPivot=*/true);

    if (options.propagateSyncLock) {
        for (std::size_t i = 0; i < seq->tracks.size(); ++i) {
            if (i == *tIdxOpt) {
                continue;
            }
            Track& other = seq->tracks[i];
            if (other.syncLock && !other.locked) {
                shiftDownstreamClipsOnTrack(other, insertPivot, shiftRight, *seq, reservedIds, /*splitStraddlingAtPivot=*/true);
            }
        }
    }

    targetTrack.clips.push_back(std::move(newClip));
    sortTrackClips(targetTrack);
    sanitizeTrackTransitions(targetTrack);
    return Result<void>::ok();
}

Result<void> overwriteClip(Project& project,
                           const SequenceId& sequenceId,
                           const TrackId& trackId,
                           Clip newClip) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    const auto tIdxOpt = findTrackIndex(*seq, trackId);
    if (!tIdxOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Track '" + trackId.value() + "' not found");
    }

    Track& targetTrack = seq->tracks[*tIdxOpt];
    if (targetTrack.locked) {
        return Err(ErrorCode::InvalidState, "Cannot overwrite onto locked track '" + trackId.value() + "'");
    }
    if (newClip.id.empty()) {
        return Err(ErrorCode::InvalidArgument, "ClipId cannot be empty");
    }
    if (!newClip.timelineStart.isValid() || newClip.timelineStart.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Clip timelineStart must be >= 0");
    }
    if (!newClip.duration.isValid() || newClip.duration.isZero() || newClip.duration.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Clip duration must be > 0");
    }
    if (const auto existingLoc = findClipInSequence(*seq, newClip.id); existingLoc.has_value()) {
        // Reject duplicate ID unless that exact clip is about to be completely swallowed on targetTrack
        const Clip& dup = seq->tracks[existingLoc->trackIndex].clips[existingLoc->clipIndex];
        const bool fullySwallowedOnTarget =
            (existingLoc->trackIndex == *tIdxOpt) &&
            (dup.timelineStart >= newClip.timelineStart) &&
            (dup.timelineRange().end() <= newClip.timelineRange().end());
        if (!fullySwallowedOnTarget) {
            return Err(ErrorCode::AlreadyExists,
                       "ClipId '" + newClip.id.value() + "' already exists in sequence");
        }
    }

    if (const auto compat =
            validateClipTrackCompatibility(project, sequenceId, targetTrack.type, newClip.source);
        !compat) {
        return compat;
    }

    std::unordered_set<ClipId> reservedIds{newClip.id};
    carveRangeOnTrack(*seq,
                      targetTrack,
                      newClip.timelineStart,
                      newClip.timelineRange().end(),
                      reservedIds);

    targetTrack.clips.push_back(std::move(newClip));
    sortTrackClips(targetTrack);
    sanitizeTrackTransitions(targetTrack);
    return Result<void>::ok();
}

Result<void> moveClip(Project& project,
                      const SequenceId& sequenceId,
                      const ClipId& clipId,
                      const TrackId& targetTrackId,
                      const RationalTime& newTimelineStart,
                      const MoveClipOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!newTimelineStart.isValid() || newTimelineStart.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "MoveClip newTimelineStart must be >= 0");
    }

    const auto targetTrackIdxOpt = findTrackIndex(*seq, targetTrackId);
    if (!targetTrackIdxOpt.has_value()) {
        return Err(ErrorCode::NotFound, "Target track '" + targetTrackId.value() + "' not found");
    }
    if (seq->tracks[*targetTrackIdxOpt].locked) {
        return Err(ErrorCode::InvalidState,
                   "Target track '" + targetTrackId.value() + "' is locked");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.moveLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    const Clip& primaryOrig = seq->tracks[targets[0].trackIndex].clips[targets[0].clipIndex];
    const RationalTime timeDelta = newTimelineStart - primaryOrig.timelineStart;

    struct PendingPlacement {
        std::size_t sourceTrackIdx = 0;
        std::size_t destTrackIdx = 0;
        Clip movedClip;
    };
    std::vector<PendingPlacement> plan;
    plan.reserve(targets.size());
    std::unordered_set<ClipId> movingIds;

    for (std::size_t i = 0; i < targets.size(); ++i) {
        const ClipLocation& loc = targets[i];
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot move clip '" + loc.clipId.value() + "' from locked track '" +
                           loc.trackId.value() + "'");
        }

        Clip moved = seq->tracks[loc.trackIndex].clips[loc.clipIndex];
        const std::size_t destIdx = (i == 0) ? *targetTrackIdxOpt : loc.trackIndex;
        if (seq->tracks[destIdx].locked) {
            return Err(ErrorCode::InvalidState,
                       "Destination track '" + seq->tracks[destIdx].id.value() + "' is locked");
        }

        const RationalTime destStart =
            (i == 0) ? newTimelineStart
                     : (moved.timelineStart + timeDelta).rescaledTo(moved.timelineStart.rate());
        if (destStart.isNegative()) {
            return Err(ErrorCode::OutOfRange,
                       "MoveClip would push linked clip '" + moved.id.value() + "' before timeline 0");
        }

        if (const auto compat = validateClipTrackCompatibility(
                project, sequenceId, seq->tracks[destIdx].type, moved.source);
            !compat) {
            return compat;
        }

        moved.timelineStart = destStart;
        movingIds.insert(moved.id);
        plan.push_back(PendingPlacement{loc.trackIndex, destIdx, std::move(moved)});
    }

    // If not overwriting on overlap, verify no non-moving clip collides with any planned placement
    if (!options.overwriteOnOverlap) {
        for (const PendingPlacement& p : plan) {
            const Track& destTrack = seq->tracks[p.destTrackIdx];
            const TimeRange destRange = p.movedClip.timelineRange();
            for (const Clip& existing : destTrack.clips) {
                if (movingIds.contains(existing.id)) {
                    continue;
                }
                if (existing.timelineRange().overlaps(destRange)) {
                    return Err(ErrorCode::InvalidState,
                               "MoveClip collides with existing clip '" + existing.id.value() +
                                   "' on track '" + destTrack.id.value() + "'");
                }
            }
        }
    }

    // Remove moving clips from their original tracks
    std::unordered_set<std::size_t> touchedTrackIndices;
    for (const PendingPlacement& p : plan) {
        touchedTrackIndices.insert(p.sourceTrackIdx);
        touchedTrackIndices.insert(p.destTrackIdx);
        auto& srcClips = seq->tracks[p.sourceTrackIdx].clips;
        srcClips.erase(std::remove_if(srcClips.begin(),
                                      srcClips.end(),
                                      [&](const Clip& c) { return movingIds.contains(c.id); }),
                       srcClips.end());
    }

    // Place moved clips onto destination tracks
    std::unordered_set<ClipId> reservedIds = movingIds;
    for (PendingPlacement& p : plan) {
        Track& destTrack = seq->tracks[p.destTrackIdx];
        if (options.overwriteOnOverlap) {
            carveRangeOnTrack(*seq,
                              destTrack,
                              p.movedClip.timelineStart,
                              p.movedClip.timelineRange().end(),
                              reservedIds);
        }
        destTrack.clips.push_back(std::move(p.movedClip));
    }

    for (const std::size_t idx : touchedTrackIndices) {
        sortTrackClips(seq->tracks[idx]);
        sanitizeTrackTransitions(seq->tracks[idx]);
    }

    return Result<void>::ok();
}

Result<SplitClipOutcome> splitClip(Project& project,
                                   const SequenceId& sequenceId,
                                   const ClipId& clipId,
                                   const RationalTime& splitTimelineTime,
                                   const SplitClipOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!splitTimelineTime.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid splitTimelineTime");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.splitLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    // Validate primary clip bounds and track locks upfront before mutating anything
    const Clip& primary = seq->tracks[targets[0].trackIndex].clips[targets[0].clipIndex];
    if (splitTimelineTime <= primary.timelineStart ||
        splitTimelineTime >= primary.timelineRange().end()) {
        return Err(ErrorCode::OutOfRange,
                   "Split time must fall strictly inside clip '" + clipId.value() + "'");
    }

    std::vector<ClipLocation> splittableTargets;
    splittableTargets.reserve(targets.size());
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const ClipLocation& loc = targets[i];
        const Clip& c = seq->tracks[loc.trackIndex].clips[loc.clipIndex];
        if (splitTimelineTime > c.timelineStart && splitTimelineTime < c.timelineRange().end()) {
            if (seq->tracks[loc.trackIndex].locked) {
                return Err(ErrorCode::InvalidState,
                           "Cannot split clip on locked track '" + loc.trackId.value() + "'");
            }
            splittableTargets.push_back(loc);
        }
    }

    if (options.primaryRightClipId.has_value()) {
        if (options.primaryRightClipId->empty()) {
            return Err(ErrorCode::InvalidArgument, "primaryRightClipId cannot be empty");
        }
        if (clipIdExistsInSequence(*seq, *options.primaryRightClipId)) {
            return Err(ErrorCode::AlreadyExists,
                       "primaryRightClipId '" + options.primaryRightClipId->value() +
                           "' already exists in sequence");
        }
    }

    std::optional<LinkGroupId> rightLinkGroup;
    if (splittableTargets.size() >= 2 && primary.linkGroupId.has_value()) {
        rightLinkGroup = generateUniqueLinkGroupId(*seq, *primary.linkGroupId);
    }

    SplitClipOutcome outcome;
    std::unordered_set<ClipId> reservedIds;

    for (std::size_t i = 0; i < splittableTargets.size(); ++i) {
        // Re-locate clip on track in case an earlier linked clip resided on the same track
        const auto freshLoc = findClipInSequence(*seq, splittableTargets[i].clipId);
        if (!freshLoc.has_value()) {
            continue;
        }
        Track& track = seq->tracks[freshLoc->trackIndex];
        const Clip orig = track.clips[freshLoc->clipIndex];

        const ClipId rightId = (i == 0 && options.primaryRightClipId.has_value())
                                   ? *options.primaryRightClipId
                                   : generateUniqueSplitClipId(*seq, orig.id, reservedIds);
        reservedIds.insert(rightId);

        auto [leftHalf, rightHalf] =
            splitSingleClipValue(orig, splitTimelineTime - orig.timelineStart, rightId);
        if (rightLinkGroup.has_value()) {
            rightHalf.linkGroupId = *rightLinkGroup;
        }

        rebindTransitionsAfterSplit(track, orig.id, rightId);
        track.clips[freshLoc->clipIndex] = std::move(leftHalf);
        track.clips.insert(track.clips.begin() + static_cast<std::ptrdiff_t>(freshLoc->clipIndex + 1),
                           std::move(rightHalf));
        sanitizeTrackTransitions(track);

        outcome.createdRightClipIds.push_back(rightId);
    }

    return outcome;
}

Result<RationalTime> trimClip(Project& project,
                              const SequenceId& sequenceId,
                              const ClipId& clipId,
                              TrimEdge edge,
                              const RationalTime& requestedDelta,
                              const TrimClipOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!requestedDelta.isValid()) {
        return Err(ErrorCode::InvalidArgument, "Invalid requestedDelta in trimClip");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.trimLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot trim clip on locked track '" + loc.trackId.value() + "'");
        }
    }

    const Rational seqRate = seq->frameRate;
    const RationalTime minDur = options.minDuration.has_value()
                                    ? options.minDuration->rescaledTo(seqRate, RoundingMode::Ceil)
                                    : RationalTime{1, seqRate};
    if (minDur.isZero() || minDur.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "minDuration must be strictly positive");
    }

    const Track& primaryTrack = seq->tracks[targets[0].trackIndex];
    const bool useRipple = shouldUseRipple(primaryTrack, options.ripplePolicy);

    // Compute the joint permissible [minDelta, maxDelta] across all target clips
    std::optional<RationalTime> minAllowedDelta;
    std::optional<RationalTime> maxAllowedDelta;

    auto constrainMin = [&](const RationalTime& bound) {
        if (!minAllowedDelta.has_value() || bound > *minAllowedDelta) {
            minAllowedDelta = bound;
        }
    };
    auto constrainMax = [&](const RationalTime& bound) {
        if (!maxAllowedDelta.has_value() || bound < *maxAllowedDelta) {
            maxAllowedDelta = bound;
        }
    };

    for (const ClipLocation& loc : targets) {
        const Track& track = seq->tracks[loc.trackIndex];
        const Clip& c = track.clips[loc.clipIndex];

        if (edge == TrimEdge::In) {
            // 1. Minimum positive duration: c.duration - delta >= minDur => delta <= c.duration - minDur
            constrainMax(c.duration - minDur);

            // 2. Left neighbor / timeline 0 bound in Free mode
            if (!useRipple) {
                const RationalTime leftFloor =
                    (loc.clipIndex > 0) ? track.clips[loc.clipIndex - 1].timelineRange().end()
                                        : RationalTime{0, seqRate};
                constrainMin(leftFloor - c.timelineStart);
            }
        } else {
            // TrimEdge::Out
            // 1. Minimum positive duration: c.duration + delta >= minDur => delta >= -(c.duration - minDur)
            constrainMin(-(c.duration - minDur));

            // 2. Right neighbor bound in Free mode
            if (!useRipple && (loc.clipIndex + 1 < track.clips.size())) {
                const RationalTime rightCeil = track.clips[loc.clipIndex + 1].timelineStart;
                constrainMax(rightCeil - c.timelineRange().end());
            }
        }

        // 3. Source media bounds [0, asset.duration] for MediaClipSource
        if (const auto* mediaSrc = std::get_if<MediaClipSource>(&c.source)) {
            if (const auto assetIt = project.assets.find(mediaSrc->assetId);
                assetIt != project.assets.end() &&
                !assetIt->second.duration.isZero() &&
                !assetIt->second.duration.isNegative()) {
                const RationalTime assetDur = assetIt->second.duration;
                const double safeRate =
                    (c.timeRemap.mode == TimeRemapMode::Constant) ? std::max(1e-4, c.timeRemap.rate)
                                                                  : 1.0;
                const Rational rateRat =
                    Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});
                const Rational invRate = rateRat.inverted().valueOr(Rational{1, 1});

                const RationalTime currentSourceSpan =
                    c.duration.scaledBy(rateRat, RoundingMode::Nearest)
                        .valueOr(c.duration);
                const RationalTime availHeadSource = c.sourceIn;
                const RationalTime availTailSource = assetDur - (c.sourceIn + currentSourceSpan);

                const RationalTime availHeadTimeline =
                    availHeadSource.isNegative()
                        ? RationalTime{0, seqRate}
                        : availHeadSource.scaledBy(invRate, RoundingMode::Floor)
                              .valueOr(RationalTime{0, seqRate})
                              .rescaledTo(seqRate, RoundingMode::Floor);

                const RationalTime availTailTimeline =
                    availTailSource.isNegative()
                        ? RationalTime{0, seqRate}
                        : availTailSource.scaledBy(invRate, RoundingMode::Floor)
                              .valueOr(RationalTime{0, seqRate})
                              .rescaledTo(seqRate, RoundingMode::Floor);

                if (!c.timeRemap.reverse) {
                    if (edge == TrimEdge::In) {
                        constrainMin(-availHeadTimeline);
                    } else {
                        constrainMax(availTailTimeline);
                    }
                } else {
                    if (edge == TrimEdge::In) {
                        constrainMin(-availTailTimeline);
                    } else {
                        constrainMax(availHeadTimeline);
                    }
                }
            }
        }
    }

    RationalTime effectiveDelta = requestedDelta.rescaledTo(seqRate, RoundingMode::Nearest);
    if (minAllowedDelta.has_value() && effectiveDelta < *minAllowedDelta) {
        effectiveDelta = minAllowedDelta->rescaledTo(seqRate, RoundingMode::Ceil);
    }
    if (maxAllowedDelta.has_value() && effectiveDelta > *maxAllowedDelta) {
        effectiveDelta = maxAllowedDelta->rescaledTo(seqRate, RoundingMode::Floor);
    }

    if (minAllowedDelta.has_value() && maxAllowedDelta.has_value() &&
        *minAllowedDelta > *maxAllowedDelta) {
        effectiveDelta = RationalTime{0, seqRate};
    }

    if (effectiveDelta.isZero()) {
        return effectiveDelta;
    }

    const RationalTime primaryOldEnd =
        seq->tracks[targets[0].trackIndex].clips[targets[0].clipIndex].timelineRange().end();

    std::unordered_set<std::size_t> directlyTrimmedTracks;
    for (const ClipLocation& loc : targets) {
        directlyTrimmedTracks.insert(loc.trackIndex);
        Track& track = seq->tracks[loc.trackIndex];
        Clip& c = track.clips[loc.clipIndex];

        const Rational clipRate = c.duration.rate();
        const RationalTime dClip = effectiveDelta.rescaledTo(clipRate);
        const RationalTime oldEnd = c.timelineRange().end();

        const double safeRate =
            (c.timeRemap.mode == TimeRemapMode::Constant) ? std::max(1e-4, c.timeRemap.rate) : 1.0;
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});

        if (edge == TrimEdge::In) {
            c.duration = (c.duration - dClip).rescaledTo(clipRate);
            if (!useRipple) {
                c.timelineStart = (c.timelineStart + dClip).rescaledTo(c.timelineStart.rate());
            }
            if (!c.timeRemap.reverse) {
                const RationalTime srcShift =
                    dClip.scaledBy(rateRat, RoundingMode::Nearest)
                        .valueOr(RationalTime{0, clipRate});
                c.sourceIn = (c.sourceIn + srcShift).rescaledTo(c.sourceIn.rate());
                if (c.sourceIn.isNegative()) {
                    c.sourceIn = RationalTime{0, c.sourceIn.rate()};
                }
            }
            applyAllClipPropsHeadShift(c, dClip);

            if (useRipple) {
                // Ripple Trim In: clip stays at c.timelineStart; downstream clips shift by -dClip
                const RationalTime rippleShift = -dClip;
                for (std::size_t k = loc.clipIndex + 1; k < track.clips.size(); ++k) {
                    track.clips[k].timelineStart =
                        (track.clips[k].timelineStart + rippleShift)
                            .rescaledTo(track.clips[k].timelineStart.rate());
                }
            }
        } else {
            // TrimEdge::Out
            c.duration = (c.duration + dClip).rescaledTo(clipRate);
            if (c.timeRemap.reverse) {
                const RationalTime srcShift =
                    (-dClip).scaledBy(rateRat, RoundingMode::Nearest)
                        .valueOr(RationalTime{0, clipRate});
                c.sourceIn = (c.sourceIn + srcShift).rescaledTo(c.sourceIn.rate());
                if (c.sourceIn.isNegative()) {
                    c.sourceIn = RationalTime{0, c.sourceIn.rate()};
                }
            }

            if (useRipple) {
                for (std::size_t k = loc.clipIndex + 1; k < track.clips.size(); ++k) {
                    if (track.clips[k].timelineStart >= oldEnd) {
                        track.clips[k].timelineStart =
                            (track.clips[k].timelineStart + dClip)
                                .rescaledTo(track.clips[k].timelineStart.rate());
                    }
                }
            }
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

        sortTrackClips(track);
        sanitizeTrackTransitions(track);
    }

    if (useRipple && options.propagateSyncLock) {
        const RationalTime rippleShift =
            (edge == TrimEdge::In) ? -effectiveDelta : effectiveDelta;
        std::unordered_set<ClipId> reservedIds;
        for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
            if (directlyTrimmedTracks.contains(tIdx)) {
                continue;
            }
            Track& other = seq->tracks[tIdx];
            if (other.syncLock && !other.locked) {
                shiftDownstreamClipsOnTrack(
                    other, primaryOldEnd, rippleShift, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
            }
        }
    }

    return effectiveDelta;
}

Result<void> deleteClip(Project& project,
                        const SequenceId& sequenceId,
                        const ClipId& clipId,
                        const DeleteClipOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.deleteLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot delete clip '" + loc.clipId.value() + "' on locked track '" +
                           loc.trackId.value() + "'");
        }
    }

    const Track& primaryTrack = seq->tracks[targets[0].trackIndex];
    const Clip primaryCopy = primaryTrack.clips[targets[0].clipIndex];
    const bool useRipple = shouldUseRipple(primaryTrack, options.ripplePolicy);

    std::unordered_set<ClipId> deletingIds;
    std::unordered_map<std::size_t, std::pair<RationalTime, RationalTime>> deletedSpanByTrack;
    for (const ClipLocation& loc : targets) {
        deletingIds.insert(loc.clipId);
        const Clip& c = seq->tracks[loc.trackIndex].clips[loc.clipIndex];
        const auto it = deletedSpanByTrack.find(loc.trackIndex);
        if (it == deletedSpanByTrack.end()) {
            deletedSpanByTrack.emplace(
                loc.trackIndex, std::make_pair(c.timelineStart, c.timelineRange().end()));
        } else {
            it->second.first = std::min(it->second.first, c.timelineStart);
            it->second.second = std::max(it->second.second, c.timelineRange().end());
        }
    }

    // Remove deleted clips from their tracks
    for (const auto& [tIdx, _] : deletedSpanByTrack) {
        auto& clips = seq->tracks[tIdx].clips;
        clips.erase(
            std::remove_if(clips.begin(),
                           clips.end(),
                           [&](const Clip& c) { return deletingIds.contains(c.id); }),
            clips.end());
    }

    if (!useRipple) {
        for (const auto& [tIdx, _] : deletedSpanByTrack) {
            sanitizeTrackTransitions(seq->tracks[tIdx]);
        }
        return Result<void>::ok();
    }

    // Ripple delete: shift downstream clips left on directly edited tracks + sync-locked unlocked tracks
    std::unordered_set<ClipId> reservedIds;
    for (const auto& [tIdx, span] : deletedSpanByTrack) {
        const RationalTime gapDur = span.second - span.first;
        shiftDownstreamClipsOnTrack(
            seq->tracks[tIdx], span.second, -gapDur, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
    }

    if (options.propagateSyncLock) {
        const RationalTime primaryEnd = primaryCopy.timelineRange().end();
        const RationalTime primaryShift = -primaryCopy.duration;
        for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
            if (deletedSpanByTrack.contains(tIdx)) {
                continue;
            }
            Track& other = seq->tracks[tIdx];
            if (other.syncLock && !other.locked) {
                shiftDownstreamClipsOnTrack(
                    other, primaryEnd, primaryShift, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
            }
        }
    }

    return Result<void>::ok();
}

} // namespace cutpro::core
