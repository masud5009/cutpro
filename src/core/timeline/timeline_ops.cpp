#include <cutpro/core/timeline/timeline_ops.h>

#include <cutpro/core/timeline/caption_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/source_edit.h>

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

[[nodiscard]] ClipId generateUniqueFreezeClipId(const Sequence& seq,
                                                const ClipId& baseId,
                                                const std::unordered_set<ClipId>& reserved) {
    for (std::uint32_t counter = 1;; ++counter) {
        const ClipId candidate{baseId.value() + "_freeze_" + std::to_string(counter)};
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
    trimAnimatableLeftPart(tr.positionX, cutTime);
    trimAnimatableLeftPart(tr.positionY, cutTime);
    trimAnimatableLeftPart(tr.scaleX, cutTime);
    trimAnimatableLeftPart(tr.scaleY, cutTime);
    trimAnimatableLeftPart(tr.rotationDegrees, cutTime);
    trimAnimatableLeftPart(tr.rotateXDegrees, cutTime);
    trimAnimatableLeftPart(tr.rotateYDegrees, cutTime);
    trimAnimatableLeftPart(tr.zDepthOffset, cutTime);
    trimAnimatableLeftPart(tr.anchor, cutTime);
    trimAnimatableLeftPart(tr.crop.left, cutTime);
    trimAnimatableLeftPart(tr.crop.top, cutTime);
    trimAnimatableLeftPart(tr.crop.right, cutTime);
    trimAnimatableLeftPart(tr.crop.bottom, cutTime);
}

void applyTransformHeadShift(Transform2D& tr, const RationalTime& headDelta) {
    shiftAnimatableHeadByDelta(tr.position, headDelta);
    shiftAnimatableHeadByDelta(tr.scale, headDelta);
    shiftAnimatableHeadByDelta(tr.positionX, headDelta);
    shiftAnimatableHeadByDelta(tr.positionY, headDelta);
    shiftAnimatableHeadByDelta(tr.scaleX, headDelta);
    shiftAnimatableHeadByDelta(tr.scaleY, headDelta);
    shiftAnimatableHeadByDelta(tr.rotationDegrees, headDelta);
    shiftAnimatableHeadByDelta(tr.rotateXDegrees, headDelta);
    shiftAnimatableHeadByDelta(tr.rotateYDegrees, headDelta);
    shiftAnimatableHeadByDelta(tr.zDepthOffset, headDelta);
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

    if (original.timeRemap.isFreezeFrame()) {
        // Freeze-frame hold: both split halves hold the exact same frozen source timestamp!
        left.sourceIn = original.sourceIn;
        right.sourceIn = original.sourceIn;
        left.timeRemap.constantSourceSpan.reset();
        right.timeRemap.constantSourceSpan.reset();
        if (left.timeRemap.referenceDuration.has_value()) {
            left.timeRemap.referenceDuration = leftDur;
        }
        if (right.timeRemap.referenceDuration.has_value()) {
            right.timeRemap.referenceDuration = rightDur;
        }
    } else if (original.timeRemap.mode == TimeRemapMode::Constant) {
        const double safeRate = std::max(1e-4, original.timeRemap.rate);
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});
        const Rational sourceRate = original.sourceIn.rate();

        const RationalTime leftSourceSpan =
            leftDur.scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, clipRate});
        const RationalTime rightSourceSpan =
            rightDur.scaledBy(rateRat, RoundingMode::Nearest).valueOr(RationalTime{0, clipRate});

        if (!original.timeRemap.reverse) {
            // Forward: left starts at original.sourceIn; right starts at original.sourceIn + leftDur * rate
            left.sourceIn = original.sourceIn;
            right.sourceIn = (original.sourceIn + leftSourceSpan).rescaledTo(sourceRate);
        } else {
            // Reverse: original covers [sourceIn, sourceIn + (leftDur + rightDur) * rate] backwards.
            // Left plays [sourceIn + rightDur * rate .. end] backwards; right plays [sourceIn .. sourceIn + rightDur * rate] backwards!
            left.sourceIn = (original.sourceIn + rightSourceSpan).rescaledTo(sourceRate);
            right.sourceIn = original.sourceIn;
        }

        if (original.timeRemap.constantSourceSpan.has_value()) {
            left.timeRemap.constantSourceSpan = leftSourceSpan.rescaledTo(sourceRate);
            right.timeRemap.constantSourceSpan = rightSourceSpan.rescaledTo(sourceRate);
        }

        if (left.timeRemap.referenceDuration.has_value()) {
            left.timeRemap.referenceDuration = leftDur;
        }
        if (right.timeRemap.referenceDuration.has_value()) {
            right.timeRemap.referenceDuration = rightDur;
        }
    } else if (original.timeRemap.speedCurve.isAnimated()) {
        // Normalized `speedCurve` SpeedRampCurve mode: slice `[0, uCut]` and `[uCut, 1]`
        const double totalDurSec = std::max(1e-6, original.duration.toSecondsDouble());
        const double uCut = std::clamp(leftDur.toSecondsDouble() / totalDurSec, 1e-5, 1.0 - 1e-5);
        const Rational sourceRate = original.sourceIn.rate();
        const RationalTime totalSpan = original.timeRemap.effectiveSourceSpan(original.duration);
        const double leftSpanSec = original.timeRemap.evaluateForwardSourceOffsetSeconds(
            leftDur.toSecondsDouble(), totalDurSec, totalSpan.toSecondsDouble());
        const double rightSpanSec = std::max(0.0, totalSpan.toSecondsDouble() - leftSpanSec);

        const auto leftSpanTicks =
            static_cast<std::int64_t>(std::llround(leftSpanSec * sourceRate.toDouble()));
        const auto rightSpanTicks =
            static_cast<std::int64_t>(std::llround(rightSpanSec * sourceRate.toDouble()));
        const RationalTime leftSpan{std::max<std::int64_t>(1, leftSpanTicks), sourceRate};
        const RationalTime rightSpan{std::max<std::int64_t>(1, rightSpanTicks), sourceRate};

        left.timeRemap.speedCurve = original.timeRemap.sliceNormalizedSpeedCurve(0.0, uCut);
        right.timeRemap.speedCurve = original.timeRemap.sliceNormalizedSpeedCurve(uCut, 1.0);
        left.timeRemap.constantSourceSpan = leftSpan;
        right.timeRemap.constantSourceSpan = rightSpan;
        left.timeRemap.referenceDuration = leftDur;
        right.timeRemap.referenceDuration = rightDur;

        if (!original.timeRemap.reverse) {
            left.sourceIn = original.sourceIn;
            right.sourceIn = (original.sourceIn + leftSpan).rescaledTo(sourceRate);
        } else {
            left.sourceIn = (original.sourceIn + rightSpan).rescaledTo(sourceRate);
            right.sourceIn = original.sourceIn;
        }
    } else {
        // Legacy `speedRampOffsetSeconds` SpeedRampCurve mode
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
    divideCaptionAtCut(left, right);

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

void shiftClipKeyframesOnHeadTrim(Clip& clip, const RationalTime& headDelta) {
    applyAllClipPropsHeadShift(clip, headDelta);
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

Result<void> placeSource(Project& project,
                         const SequenceId& sequenceId,
                         SourceEditMode mode,
                         const std::vector<SourcePlacement>& placements) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (placements.empty()) {
        return Err(ErrorCode::InvalidArgument, "No track was chosen for the source");
    }

    const RationalTime start = placements.front().clip.timelineStart;
    const RationalTime length = placements.front().clip.duration;
    if (!start.isValid() || start.isNegative() || !length.isValid() || length.value() <= 0) {
        return Err(ErrorCode::InvalidArgument, "The source needs a start and a length");
    }
    std::unordered_set<ClipId> reserved;
    std::vector<std::size_t> targets;
    for (const SourcePlacement& p : placements) {
        const auto index = findTrackIndex(*seq, p.trackId);
        if (!index.has_value()) {
            return Err(ErrorCode::NotFound, "Track '" + p.trackId.value() + "' not found");
        }
        const Track& track = seq->tracks[*index];
        if (track.locked) {
            return Err(ErrorCode::InvalidState, "Track '" + track.name + "' is locked");
        }
        if (std::find(targets.begin(), targets.end(), *index) != targets.end()) {
            return Err(ErrorCode::InvalidArgument, "Two parts of the source cannot go to one track");
        }
        if (p.clip.timelineStart != start || p.clip.duration != length) {
            return Err(ErrorCode::InvalidArgument, "The parts of the source must lie side by side");
        }
        if (p.clip.id.empty() || clipIdExistsInSequence(*seq, p.clip.id) || !reserved.insert(p.clip.id).second) {
            return Err(ErrorCode::AlreadyExists, "The new clips need ids of their own");
        }
        if (const auto fits = validateClipTrackCompatibility(project, sequenceId, track.type, p.clip.source); !fits) {
            return fits;
        }
        targets.push_back(*index);
    }

    // From here on nothing can fail
    std::unordered_set<ClipId> known;
    for (const Track& t : seq->tracks) {
        for (const Clip& c : t.clips) {
            known.insert(c.id);
        }
    }
    for (std::size_t i = 0; i < seq->tracks.size(); ++i) {
        Track& track = seq->tracks[i];
        const bool isTarget = std::find(targets.begin(), targets.end(), i) != targets.end();
        if (track.locked) {
            continue;
        }
        if (mode == SourceEditMode::Overwrite) {
            if (isTarget) {
                carveRangeOnTrack(*seq, track, start, start + length, reserved);
            }
        } else if (isTarget || track.syncLock) {
            shiftDownstreamClipsOnTrack(track, start, length, *seq, reserved, /*splitStraddlingAtPivot=*/true);
        }
    }

    // A linked clip that was cut in two: its second half belongs to the second halves of the others
    const RationalTime after = start + length;
    std::unordered_set<LinkGroupId> cutGroups;
    for (const Track& t : seq->tracks) {
        for (const Clip& c : t.clips) {
            if (c.linkGroupId.has_value() && !known.contains(c.id)) {
                cutGroups.insert(*c.linkGroupId);
            }
        }
    }
    for (const LinkGroupId& group : cutGroups) {
        std::vector<Clip*> left;
        std::vector<Clip*> right;
        for (Track& t : seq->tracks) {
            for (Clip& c : t.clips) {
                if (!t.locked && c.linkGroupId == group) {
                    (c.timelineStart >= after ? right : left).push_back(&c);
                }
            }
        }
        const LinkGroupId next = generateUniqueLinkGroupId(*seq, group);
        for (Clip* c : right) {
            c->linkGroupId = right.size() > 1U ? std::optional<LinkGroupId>{next} : std::nullopt;
        }
        if (left.size() == 1U) {
            const std::vector<ClipLocation> rest = findClipsInLinkGroup(*seq, group); // Also on locked tracks
            if (rest.size() == 1U) {
                left.front()->linkGroupId.reset();
            }
        }
    }

    for (std::size_t i = 0; i < placements.size(); ++i) {
        seq->tracks[targets[i]].clips.push_back(placements[i].clip);
    }
    for (Track& track : seq->tracks) {
        if (!track.locked) {
            sortTrackClips(track);
            sanitizeTrackTransitions(track);
        }
        if (track.type == TrackType::Caption && !track.locked && mode == SourceEditMode::Insert) {
            refreshCaptionTrack(track);
        }
    }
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
        // A picture clip whose file also has sound would silently turn into a sound clip
        if ((seq->tracks[loc.trackIndex].type == TrackType::Audio) !=
            (seq->tracks[destIdx].type == TrackType::Audio)) {
            return Err(ErrorCode::InvalidArgument,
                       "Picture clips stay on picture tracks and sound clips on sound tracks");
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

    const bool includeLinked = options.trimLinkedClips && !options.ignoreLink;
    const auto targetsRes = resolveTargetClips(*seq, clipId, includeLinked);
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

        // 3. Source media bounds [0, asset.duration] for non-freeze MediaClipSource
        if (!c.timeRemap.isFreezeFrame()) {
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
    }

    // 4. Multi-track sync-lock gap collision prevention:
    //    When Ripple trimming produces a negative downstream shift (`rippleShift < 0`), clamp the
    //    shift across all unlocked `syncLock` secondary tracks so every sync-locked track moves in
    //    exact lockstep without colliding into upstream clips or timeline 0 (`locked` tracks are
    //    never touched and never block edits).
    if (useRipple && options.propagateSyncLock) {
        std::unordered_set<std::size_t> targetTrackSet;
        for (const ClipLocation& loc : targets) {
            targetTrackSet.insert(loc.trackIndex);
        }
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
                    const RationalTime clampedMaxLeft =
                        maxLeftShift.isNegative() ? RationalTime{0, seqRate} : maxLeftShift;
                    if (edge == TrimEdge::Out) {
                        // rippleShift = delta >= -clampedMaxLeft
                        constrainMin(-clampedMaxLeft);
                    } else {
                        // rippleShift = -delta >= -clampedMaxLeft => delta <= clampedMaxLeft
                        constrainMax(clampedMaxLeft);
                    }
                    break;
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

        const bool isFreeze = c.timeRemap.isFreezeFrame();
        const double safeRate =
            (!isFreeze && c.timeRemap.mode == TimeRemapMode::Constant)
                ? std::max(1e-4, c.timeRemap.rate)
                : 1.0;
        const Rational rateRat = Rational::fromDouble(safeRate, 1000000).valueOr(Rational{1, 1});

        if (edge == TrimEdge::In) {
            c.duration = (c.duration - dClip).rescaledTo(clipRate);
            if (!useRipple) {
                c.timelineStart = (c.timelineStart + dClip).rescaledTo(c.timelineStart.rate());
            }
            if (!isFreeze && !c.timeRemap.reverse) {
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
            if (!isFreeze && c.timeRemap.reverse) {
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
    std::unordered_map<std::size_t, std::vector<TimeRange>> deletedRangesByTrack;
    for (const ClipLocation& loc : targets) {
        deletingIds.insert(loc.clipId);
        const Clip& c = seq->tracks[loc.trackIndex].clips[loc.clipIndex];
        deletedRangesByTrack[loc.trackIndex].push_back(c.timelineRange());
    }

    // Remove deleted clips from their tracks
    for (const auto& [tIdx, _] : deletedRangesByTrack) {
        auto& clips = seq->tracks[tIdx].clips;
        clips.erase(
            std::remove_if(clips.begin(),
                           clips.end(),
                           [&](const Clip& c) { return deletingIds.contains(c.id); }),
            clips.end());
    }

    if (!useRipple) {
        for (const auto& [tIdx, _] : deletedRangesByTrack) {
            sanitizeTrackTransitions(seq->tracks[tIdx]);
        }
        return Result<void>::ok();
    }

    // Ripple delete: shift each remaining clip left by the exact sum of deleted clip durations
    // on its track that ended at or before that clip's start (supports multi-clip same-track groups
    // even when non-adjacent), and propagate primary ripple shift to sync-locked unlocked tracks.
    std::unordered_set<ClipId> reservedIds;
    for (auto& [tIdx, ranges] : deletedRangesByTrack) {
        Track& tr = seq->tracks[tIdx];
        if (ranges.size() == 1) {
            shiftDownstreamClipsOnTrack(tr,
                                        ranges[0].end(),
                                        -ranges[0].duration(),
                                        *seq,
                                        reservedIds,
                                        /*splitStraddlingAtPivot=*/false);
        } else {
            for (Clip& rem : tr.clips) {
                RationalTime cumDeleted{0, seq->frameRate};
                for (const TimeRange& dr : ranges) {
                    if (dr.end() <= rem.timelineStart) {
                        cumDeleted = (cumDeleted + dr.duration()).rescaledTo(seq->frameRate);
                    }
                }
                if (!cumDeleted.isZero()) {
                    const RationalTime nextStart =
                        (rem.timelineStart - cumDeleted).rescaledTo(rem.timelineStart.rate());
                    rem.timelineStart = nextStart.isNegative()
                                            ? RationalTime{0, rem.timelineStart.rate()}
                                            : nextStart;
                }
            }
            sortTrackClips(tr);
            sanitizeTrackTransitions(tr);
        }
    }

    if (options.propagateSyncLock) {
        const RationalTime primaryEnd = primaryCopy.timelineRange().end();
        const RationalTime primaryShift = -primaryCopy.duration;
        for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
            if (deletedRangesByTrack.contains(tIdx)) {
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

Result<RationalTime> setClipSpeed(Project& project,
                                  const SequenceId& sequenceId,
                                  const ClipId& clipId,
                                  double newRate,
                                  const SetClipSpeedOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!std::isfinite(newRate) || newRate <= 0.0) {
        return Err(ErrorCode::InvalidArgument, "Speed rate must be a finite positive number");
    }

    const double clampedRate =
        std::clamp(newRate, TimeRemap::kMinConstantRate, TimeRemap::kMaxConstantRate);

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.affectLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot change speed of clip on locked track '" + loc.trackId.value() + "'");
        }
        if (seq->tracks[loc.trackIndex].clips[loc.clipIndex].timeRemap.isFreezeFrame()) {
            return Err(ErrorCode::InvalidState,
                       "Cannot change playback speed of a freeze-frame clip");
        }
    }

    const Rational seqFps = seq->frameRate;
    const Track& primaryTrack = seq->tracks[targets[0].trackIndex];
    const Clip& primaryClip = primaryTrack.clips[targets[0].clipIndex];
    const RationalTime primaryOldDur = primaryClip.duration.rescaledTo(seqFps, RoundingMode::Nearest);
    const RationalTime primaryOldEnd = primaryClip.timelineRange().end();
    const bool useRipple = shouldUseRipple(primaryTrack, options.ripplePolicy);

    auto computePreservedSourceSpan = [&](const Clip& c) -> RationalTime {
        return c.timeRemap.effectiveSourceSpan(c.duration);
    };

    const RationalTime primarySourceSpan = computePreservedSourceSpan(primaryClip);
    const double newDurSeconds =
        std::max(0.0, primarySourceSpan.toSecondsDouble()) / clampedRate;
    const std::int64_t newFrames =
        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(newDurSeconds * seqFps.toDouble())));
    const RationalTime appliedNewDur{newFrames, seqFps};
    const RationalTime primaryDelta = appliedNewDur - primaryOldDur;

    // Scale clip-local keyframe timestamps proportionally when duration changes
    auto scaleAnimatableDuration = [](auto& prop, double timeScale, Rational targetRate) {
        if (!prop.isAnimated()) {
            return;
        }
        auto kfs = prop.keyframes();
        for (auto& kf : kfs) {
            const double newSec = std::max(0.0, kf.time.toSecondsDouble() * timeScale);
            const auto ticks =
                static_cast<std::int64_t>(std::llround(newSec * targetRate.toDouble()));
            kf.time = RationalTime{ticks, targetRate};
        }
        prop.setKeyframes(std::move(kfs));
    };

    std::unordered_set<std::size_t> directlyModifiedTracks;
    for (const ClipLocation& loc : targets) {
        directlyModifiedTracks.insert(loc.trackIndex);
        Track& track = seq->tracks[loc.trackIndex];
        Clip& c = track.clips[loc.clipIndex];

        const Rational clipRate = c.duration.rate();
        const RationalTime oldClipEnd = c.timelineRange().end();
        const double oldDurSec = std::max(1e-6, c.duration.toSecondsDouble());

        const RationalTime cSourceSpan = computePreservedSourceSpan(c);
        const double cNewSec = std::max(0.0, cSourceSpan.toSecondsDouble()) / clampedRate;
        const std::int64_t cNewFrames =
            (loc.clipId == primaryClip.id)
                ? newFrames
                : std::max<std::int64_t>(
                      1, static_cast<std::int64_t>(std::llround(cNewSec * seqFps.toDouble())));
        const RationalTime cNewDur = RationalTime{cNewFrames, seqFps}.rescaledTo(clipRate);
        const RationalTime cDelta = cNewDur - c.duration;

        c.timeRemap.mode = TimeRemapMode::Constant;
        c.timeRemap.freezeFrame = false;
        c.timeRemap.frozenSourceTime.reset();
        c.timeRemap.speedCurve = AnimatableProperty<double>{1.0};
        c.timeRemap.rate = clampedRate;
        c.timeRemap.constantSourceSpan = cSourceSpan;
        if (options.preservePitch.has_value()) {
            c.timeRemap.preservePitch = *options.preservePitch;
        }

        const double kfScale = cNewDur.toSecondsDouble() / oldDurSec;
        if (std::abs(kfScale - 1.0) > 1e-6) {
            scaleAnimatableDuration(c.opacity, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.position, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.scale, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.rotationDegrees, kfScale, clipRate);
            scaleAnimatableDuration(c.audioSettings.gainDb, kfScale, clipRate);
            scaleAnimatableDuration(c.audioSettings.pan, kfScale, clipRate);
        }

        c.duration = cNewDur;
        if (c.timeRemap.referenceDuration.has_value()) {
            c.timeRemap.referenceDuration = cNewDur;
        }
        if (c.audioSettings.fadeInDuration > c.duration) {
            c.audioSettings.fadeInDuration = c.duration;
        }
        if (c.audioSettings.fadeOutDuration > c.duration) {
            c.audioSettings.fadeOutDuration = c.duration;
        }

        if (useRipple) {
            // Magnetic / Ripple: shift all downstream clips by exact `cDelta` (both positive & negative)
            if (!cDelta.isZero()) {
                std::unordered_set<ClipId> reservedIds;
                shiftDownstreamClipsOnTrack(
                    track, oldClipEnd, cDelta, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
            } else {
                sortTrackClips(track);
                sanitizeTrackTransitions(track);
            }
        } else {
            // Free track: shrinking leaves a free gap; expanding consumes any free gap first and only
            // pushes colliding downstream clips on the same track so clips never overlap!
            if (loc.clipIndex + 1 < track.clips.size()) {
                const RationalTime newEnd = c.timelineRange().end();
                const RationalTime nextStart = track.clips[loc.clipIndex + 1].timelineStart;
                if (newEnd > nextStart) {
                    const RationalTime minPush = newEnd - nextStart;
                    for (std::size_t k = loc.clipIndex + 1; k < track.clips.size(); ++k) {
                        track.clips[k].timelineStart =
                            (track.clips[k].timelineStart + minPush)
                                .rescaledTo(track.clips[k].timelineStart.rate());
                    }
                }
            }
            sortTrackClips(track);
            sanitizeTrackTransitions(track);
        }
    }

    if (useRipple && options.propagateSyncLock && !primaryDelta.isZero()) {
        std::unordered_set<ClipId> reservedIds;
        for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
            if (directlyModifiedTracks.contains(tIdx)) {
                continue;
            }
            Track& other = seq->tracks[tIdx];
            if (other.syncLock && !other.locked) {
                shiftDownstreamClipsOnTrack(
                    other, primaryOldEnd, primaryDelta, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
            }
        }
    }

    return appliedNewDur;
}

Result<RationalTime> setClipTimeRemap(Project& project,
                                      const SequenceId& sequenceId,
                                      const ClipId& clipId,
                                      const TimeRemap& desiredRemap,
                                      const SetTimeRemapOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (desiredRemap.isFreezeFrame()) {
        return Err(ErrorCode::InvalidArgument,
                   "Use insertFreezeFrame to create freeze-frame clips");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.affectLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot edit time remapping on locked track '" + loc.trackId.value() + "'");
        }
        if (seq->tracks[loc.trackIndex].clips[loc.clipIndex].timeRemap.isFreezeFrame()) {
            return Err(ErrorCode::InvalidState,
                       "Cannot apply speed remapping to a freeze-frame clip");
        }
    }

    TimeRemap sanitized = desiredRemap;
    sanitized.freezeFrame = false;
    sanitized.frozenSourceTime.reset();
    sanitized.rate =
        std::clamp(std::isfinite(sanitized.rate) ? sanitized.rate : 1.0,
                   TimeRemap::kMinConstantRate,
                   TimeRemap::kMaxConstantRate);

    if (sanitized.mode == TimeRemapMode::SpeedRampCurve && sanitized.speedCurve.isAnimated()) {
        std::vector<Keyframe<double>> clampedKfs = sanitized.speedCurve.keyframes();
        const Rational uRate = TimeRemap::normalizedCurveRate();
        for (Keyframe<double>& kf : clampedKfs) {
            const double u = std::clamp(kf.time.toSecondsDouble(), 0.0, 1.0);
            kf.time = RationalTime{static_cast<std::int64_t>(std::llround(u * 1000000.0)), uRate};
            kf.value = std::clamp(
                std::isfinite(kf.value) ? kf.value : 1.0,
                TimeRemap::kMinRampSpeed,
                TimeRemap::kMaxRampSpeed);
        }
        sanitized.speedCurve.setKeyframes(std::move(clampedKfs));
        sanitized.speedCurve.recomputeSmoothTangents();
    }

    const Rational seqFps = seq->frameRate;
    const Track& primaryTrack = seq->tracks[targets[0].trackIndex];
    const Clip& primaryClip = primaryTrack.clips[targets[0].clipIndex];
    const RationalTime primaryOldDur = primaryClip.duration.rescaledTo(seqFps, RoundingMode::Nearest);
    const RationalTime primaryOldEnd = primaryClip.timelineRange().end();
    const bool useRipple = shouldUseRipple(primaryTrack, options.ripplePolicy);

    const RationalTime primarySourceSpan = primaryClip.timeRemap.effectiveSourceSpan(primaryClip.duration);
    const RationalTime appliedNewDur =
        sanitized.computeSynchronizedTimelineDuration(primarySourceSpan, seqFps);
    const RationalTime primaryDelta = appliedNewDur - primaryOldDur;

    auto scaleAnimatableDuration = [](auto& prop, double timeScale, Rational targetRate) {
        if (!prop.isAnimated()) {
            return;
        }
        auto kfs = prop.keyframes();
        for (auto& kf : kfs) {
            const double newSec = std::max(0.0, kf.time.toSecondsDouble() * timeScale);
            const auto ticks =
                static_cast<std::int64_t>(std::llround(newSec * targetRate.toDouble()));
            kf.time = RationalTime{ticks, targetRate};
        }
        prop.setKeyframes(std::move(kfs));
    };

    std::unordered_set<std::size_t> directlyModifiedTracks;
    for (const ClipLocation& loc : targets) {
        directlyModifiedTracks.insert(loc.trackIndex);
        Track& track = seq->tracks[loc.trackIndex];
        Clip& c = track.clips[loc.clipIndex];

        const Rational clipRate = c.duration.rate();
        const RationalTime oldClipEnd = c.timelineRange().end();
        const double oldDurSec = std::max(1e-6, c.duration.toSecondsDouble());

        const RationalTime cSourceSpan = c.timeRemap.effectiveSourceSpan(c.duration);
        const RationalTime cNewDur =
            (loc.clipId == primaryClip.id)
                ? appliedNewDur.rescaledTo(clipRate)
                : sanitized.computeSynchronizedTimelineDuration(cSourceSpan, seqFps)
                      .rescaledTo(clipRate);
        const RationalTime cDelta = cNewDur - c.duration;

        TimeRemap updatedRemap = sanitized;
        updatedRemap.constantSourceSpan = cSourceSpan;
        updatedRemap.referenceDuration = cNewDur;
        c.timeRemap = std::move(updatedRemap);

        const double kfScale = cNewDur.toSecondsDouble() / oldDurSec;
        if (std::abs(kfScale - 1.0) > 1e-6) {
            scaleAnimatableDuration(c.opacity, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.position, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.scale, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.positionX, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.positionY, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.scaleX, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.scaleY, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.rotationDegrees, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.crop.left, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.crop.top, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.crop.right, kfScale, clipRate);
            scaleAnimatableDuration(c.transform.crop.bottom, kfScale, clipRate);
            scaleAnimatableDuration(c.audioSettings.gainDb, kfScale, clipRate);
            scaleAnimatableDuration(c.audioSettings.pan, kfScale, clipRate);
        }

        c.duration = cNewDur;
        if (c.audioSettings.fadeInDuration > c.duration) {
            c.audioSettings.fadeInDuration = c.duration;
        }
        if (c.audioSettings.fadeOutDuration > c.duration) {
            c.audioSettings.fadeOutDuration = c.duration;
        }

        if (useRipple) {
            if (!cDelta.isZero()) {
                std::unordered_set<ClipId> reservedIds;
                shiftDownstreamClipsOnTrack(
                    track, oldClipEnd, cDelta, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
            } else {
                sortTrackClips(track);
                sanitizeTrackTransitions(track);
            }
        } else {
            if (loc.clipIndex + 1 < track.clips.size()) {
                const RationalTime newEnd = c.timelineRange().end();
                const RationalTime nextStart = track.clips[loc.clipIndex + 1].timelineStart;
                if (newEnd > nextStart) {
                    const RationalTime minPush = newEnd - nextStart;
                    for (std::size_t k = loc.clipIndex + 1; k < track.clips.size(); ++k) {
                        track.clips[k].timelineStart =
                            (track.clips[k].timelineStart + minPush)
                                .rescaledTo(track.clips[k].timelineStart.rate());
                    }
                }
            }
            sortTrackClips(track);
            sanitizeTrackTransitions(track);
        }
    }

    if (useRipple && options.propagateSyncLock && !primaryDelta.isZero()) {
        std::unordered_set<ClipId> reservedIds;
        for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
            if (directlyModifiedTracks.contains(tIdx)) {
                continue;
            }
            Track& other = seq->tracks[tIdx];
            if (other.syncLock && !other.locked) {
                shiftDownstreamClipsOnTrack(
                    other, primaryOldEnd, primaryDelta, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
            }
        }
    }

    return appliedNewDur;
}

Result<void> setClipReverse(Project& project,
                            const SequenceId& sequenceId,
                            const ClipId& clipId,
                            bool reverse,
                            const SetClipReverseOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.affectLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot reverse clip on locked track '" + loc.trackId.value() + "'");
        }
        if (seq->tracks[loc.trackIndex].clips[loc.clipIndex].timeRemap.isFreezeFrame()) {
            return Err(ErrorCode::InvalidState, "Cannot reverse a freeze-frame clip");
        }
    }

    for (const ClipLocation& loc : targets) {
        Clip& c = seq->tracks[loc.trackIndex].clips[loc.clipIndex];
        c.timeRemap.reverse = reverse;
        sanitizeTrackTransitions(seq->tracks[loc.trackIndex]);
    }

    return Result<void>::ok();
}

Result<InsertFreezeFrameOutcome> insertFreezeFrame(Project& project,
                                                   const SequenceId& sequenceId,
                                                   const ClipId& clipId,
                                                   const RationalTime& playheadTimelineTime,
                                                   const RationalTime& holdDuration,
                                                   const InsertFreezeFrameOptions& options) {
    Sequence* seq = findSequenceMut(project, sequenceId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    if (!playheadTimelineTime.isValid() || playheadTimelineTime.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Invalid playheadTimelineTime for freeze frame");
    }
    if (!holdDuration.isValid() || holdDuration.isZero() || holdDuration.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Freeze frame holdDuration must be > 0");
    }

    const auto targetsRes = resolveTargetClips(*seq, clipId, options.splitLinkedClips);
    if (!targetsRes) {
        return Err(targetsRes.error().code, targetsRes.error().message);
    }
    const auto& targets = targetsRes.value();

    const std::size_t primaryTrackIdx = targets[0].trackIndex;
    if (seq->tracks[primaryTrackIdx].type != TrackType::Video) {
        return Err(ErrorCode::InvalidArgument, "Freeze frames can only be created from Video clips");
    }
    for (const ClipLocation& loc : targets) {
        if (seq->tracks[loc.trackIndex].locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot insert freeze frame on locked track '" + loc.trackId.value() + "'");
        }
    }

    const Clip primarySnapshot = seq->tracks[primaryTrackIdx].clips[targets[0].clipIndex];
    if (!primarySnapshot.timelineRange().contains(playheadTimelineTime)) {
        return Err(ErrorCode::OutOfRange,
                   "Playhead must fall within [clip.timelineStart, clip.end) for freeze frame");
    }

    const Rational seqFps = seq->frameRate;
    const RationalTime pivot = playheadTimelineTime.rescaledTo(seqFps, RoundingMode::Nearest);
    const RationalTime normalizedHold =
        std::max(RationalTime{1, seqFps}, holdDuration.rescaledTo(seqFps, RoundingMode::Nearest));

    if (options.freezeClipId.has_value()) {
        if (options.freezeClipId->empty()) {
            return Err(ErrorCode::InvalidArgument, "freezeClipId cannot be empty");
        }
        if (clipIdExistsInSequence(*seq, *options.freezeClipId)) {
            return Err(ErrorCode::AlreadyExists,
                       "freezeClipId '" + options.freezeClipId->value() + "' already exists");
        }
    }

    // 1. Capture exact `frozenSourceTime` & static visual pose at playhead BEFORE splitting!
    const RationalTime localOffset = pivot - primarySnapshot.timelineStart;
    const RationalTime frozenPts = primarySnapshot.mapToSourceTime(localOffset);

    std::unordered_set<std::size_t> linkedAndPrimaryTrackIndices;
    for (const ClipLocation& loc : targets) {
        linkedAndPrimaryTrackIndices.insert(loc.trackIndex);
    }

    // 2. If `pivot` is strictly inside `primarySnapshot`, split the video clip (and linked audio clip)
    if (pivot > primarySnapshot.timelineStart && pivot < primarySnapshot.timelineRange().end()) {
        SplitClipOptions splitOpts;
        splitOpts.splitLinkedClips = options.splitLinkedClips;
        const auto splitRes = splitClip(project, sequenceId, clipId, pivot, splitOpts);
        if (!splitRes) {
            return Err(splitRes.error().code, splitRes.error().message);
        }
    }

    // 3. Shift downstream clips (`>= pivot`) right by `normalizedHold`:
    //    - Always on `primaryTrackIdx` and any linked audio track (creating a clean silent audio gap
    //      while keeping the trailing halves of linked A/V 100% synchronized!).
    //    - Also on unlocked sync-locked tracks when ripple/syncLock propagation applies.
    std::unordered_set<ClipId> reservedIds;
    const ClipId finalFreezeId =
        options.freezeClipId.has_value()
            ? *options.freezeClipId
            : generateUniqueFreezeClipId(*seq, primarySnapshot.id, reservedIds);
    reservedIds.insert(finalFreezeId);

    const bool propagateOtherTracks =
        options.propagateSyncLock &&
        (shouldUseRipple(seq->tracks[primaryTrackIdx], options.ripplePolicy) ||
         seq->tracks[primaryTrackIdx].syncLock);

    for (std::size_t tIdx = 0; tIdx < seq->tracks.size(); ++tIdx) {
        Track& trk = seq->tracks[tIdx];
        if (trk.locked) {
            continue;
        }
        if (linkedAndPrimaryTrackIndices.contains(tIdx)) {
            shiftDownstreamClipsOnTrack(
                trk, pivot, normalizedHold, *seq, reservedIds, /*splitStraddlingAtPivot=*/false);
        } else if (propagateOtherTracks && trk.syncLock) {
            shiftDownstreamClipsOnTrack(
                trk, pivot, normalizedHold, *seq, reservedIds, /*splitStraddlingAtPivot=*/true);
        }
    }

    // 4. Construct and insert the still-hold `FreezeFrame` video clip at `[pivot, pivot + normalizedHold)`
    Clip freezeClip = primarySnapshot;
    freezeClip.id = finalFreezeId;
    freezeClip.name = primarySnapshot.name + " (Freeze)";
    freezeClip.timelineStart = pivot;
    freezeClip.duration = normalizedHold;
    freezeClip.sourceIn = frozenPts;
    freezeClip.linkGroupId.reset(); // Standalone video hold; linked audio track has silent gap!

    freezeClip.timeRemap = TimeRemap{};
    freezeClip.timeRemap.mode = TimeRemapMode::FreezeFrame;
    freezeClip.timeRemap.freezeFrame = true;
    freezeClip.timeRemap.rate = 0.0;
    freezeClip.timeRemap.reverse = false;
    freezeClip.timeRemap.frozenSourceTime = frozenPts;

    // Freeze animated transform & opacity at the captured moment
    freezeClip.opacity = AnimatableProperty<float>{primarySnapshot.opacity.evaluate(localOffset)};
    freezeClip.transform.position =
        AnimatableProperty<Vec2>{primarySnapshot.transform.position.evaluate(localOffset)};
    freezeClip.transform.scale =
        AnimatableProperty<Vec2>{primarySnapshot.transform.scale.evaluate(localOffset)};
    freezeClip.transform.rotationDegrees =
        AnimatableProperty<float>{primarySnapshot.transform.rotationDegrees.evaluate(localOffset)};
    freezeClip.transform.anchor =
        AnimatableProperty<Vec2>{primarySnapshot.transform.anchor.evaluate(localOffset)};
    freezeClip.transform.crop.left =
        AnimatableProperty<float>{primarySnapshot.transform.crop.left.evaluate(localOffset)};
    freezeClip.transform.crop.top =
        AnimatableProperty<float>{primarySnapshot.transform.crop.top.evaluate(localOffset)};
    freezeClip.transform.crop.right =
        AnimatableProperty<float>{primarySnapshot.transform.crop.right.evaluate(localOffset)};
    freezeClip.transform.crop.bottom =
        AnimatableProperty<float>{primarySnapshot.transform.crop.bottom.evaluate(localOffset)};

    freezeClip.audioSettings.muted = true;
    freezeClip.audioSettings.fadeInDuration = RationalTime{0, seqFps};
    freezeClip.audioSettings.fadeOutDuration = RationalTime{0, seqFps};

    Track& vTrack = seq->tracks[primaryTrackIdx];
    vTrack.clips.push_back(std::move(freezeClip));
    sortTrackClips(vTrack);
    sanitizeTrackTransitions(vTrack);

    return InsertFreezeFrameOutcome{finalFreezeId, frozenPts};
}

} // namespace cutpro::core
