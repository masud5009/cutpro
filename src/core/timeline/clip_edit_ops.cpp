#include <cutpro/core/timeline/clip_edit_ops.h>

#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] Clip& clipAt(Sequence& seq, const ClipLocation& at) {
    return seq.tracks[at.trackIndex].clips[at.clipIndex];
}
[[nodiscard]] const Clip& clipAt(const Sequence& seq, const ClipLocation& at) {
    return seq.tracks[at.trackIndex].clips[at.clipIndex];
}

[[nodiscard]] bool showsPicture(const MediaAsset& a) {
    return a.video.has_value() || a.kind == MediaKind::Video || a.kind == MediaKind::VideoAudio ||
           a.kind == MediaKind::Image;
}
[[nodiscard]] bool hasSound(const MediaAsset& a) {
    return a.audio.has_value() || a.kind == MediaKind::Audio || a.kind == MediaKind::VideoAudio;
}

// The clip whose sound settings are heard: the linked audio clip of a video clip, or the clip
// itself. Empty for clips without sound.
[[nodiscard]] std::optional<ClipLocation> soundClip(const Sequence& seq, const ClipLocation& at) {
    const Clip& clip = clipAt(seq, at);
    if (seq.tracks[at.trackIndex].type == TrackType::Video && clip.linkGroupId.has_value()) {
        for (const ClipLocation& member : findClipsInLinkGroup(seq, *clip.linkGroupId)) {
            if (seq.tracks[member.trackIndex].type == TrackType::Audio &&
                clipAt(seq, member).timelineRange().overlaps(clip.timelineRange())) {
                return member;
            }
        }
    }
    if (std::holds_alternative<MediaClipSource>(clip.source) ||
        std::holds_alternative<SequenceClipSource>(clip.source)) {
        return at;
    }
    return std::nullopt;
}

[[nodiscard]] ClipAttributeSet attributesOf(const Clip& clip, TrackType track, bool sound) {
    ClipAttributeSet set = sound ? bit(ClipAttribute::Audio) : 0U;
    const bool timed = std::holds_alternative<MediaClipSource>(clip.source) ||
                       std::holds_alternative<SequenceClipSource>(clip.source);
    if (timed) {
        set |= bit(ClipAttribute::Speed);
    }
    if (track == TrackType::Audio) {
        return set;
    }
    set |= bit(ClipAttribute::Blend) | bit(ClipAttribute::Color) | bit(ClipAttribute::Effects) |
           bit(ClipAttribute::Masks);
    if (std::holds_alternative<MediaClipSource>(clip.source)) {
        set |= bit(ClipAttribute::Beauty);
    }
    if (!std::holds_alternative<AdjustmentLayerSource>(clip.source)) {
        set |= bit(ClipAttribute::Transform) | bit(ClipAttribute::Animation);
    }
    if (std::holds_alternative<TextClipSource>(clip.source)) {
        set |= bit(ClipAttribute::TextStyle);
    }
    return set;
}

[[nodiscard]] ClipAttributeSet changedFromDefault(const Clip& c, const std::optional<AudioClipSettings>& audio) {
    ClipAttributeSet set = 0;
    const auto mark = [&set](ClipAttribute a, bool differs) { set |= differs ? bit(a) : 0U; };
    const Clip fresh;
    mark(ClipAttribute::Transform, c.transform != fresh.transform);
    mark(ClipAttribute::Blend, c.opacity != fresh.opacity || c.blendMode != fresh.blendMode);
    mark(ClipAttribute::Color, c.colorGrade != fresh.colorGrade);
    mark(ClipAttribute::Beauty, c.beauty.choicesOnly() != fresh.beauty.choicesOnly());
    mark(ClipAttribute::Effects, !c.effects.empty() || c.cleanup.noiseReduction > 0.0f);
    mark(ClipAttribute::Masks, !c.masks.empty());
    const auto* text = std::get_if<TextClipSource>(&c.source);
    mark(ClipAttribute::Animation,
         !c.animation.isIdentity() ||
             (text != nullptr && (text->inAnimation != TextInOutAnimation{} ||
                                  text->outAnimation != TextInOutAnimation{} ||
                                  text->loopAnimation != TextLoopAnimation{})));
    mark(ClipAttribute::Speed,
         c.timeRemap.mode != TimeRemapMode::Constant || c.timeRemap.rate != 1.0 || c.timeRemap.reverse ||
             c.timeRemap.frameBlend != FrameBlendMode::Nearest);
    if (audio.has_value()) {
        AudioClipSettings plain;
        plain.muted = audio->muted;
        plain.loudness = audio->loudness;
        mark(ClipAttribute::Audio, *audio != plain);
    }
    mark(ClipAttribute::TextStyle, text != nullptr);
    return set;
}

// Effect and mask ids that no clip uses yet.
class FreshIds {
public:
    explicit FreshIds(const Project& project) {
        for (const auto& [_, seq] : project.sequences) {
            for (const Track& t : seq.tracks) {
                for (const Clip& c : t.clips) {
                    addMasks(c.masks);
                    for (const EffectInstance& fx : c.effects) {
                        used_.insert(fx.id.value());
                        addMasks(fx.masks);
                    }
                }
            }
        }
    }

    [[nodiscard]] std::vector<Mask> masks(std::vector<Mask> list) {
        for (Mask& m : list) {
            m.id = MaskId{next("mask_attr_")};
            m.trackerBinding.reset(); // The tracked object is in the other clip's picture
        }
        return list;
    }
    [[nodiscard]] std::vector<EffectInstance> effects(std::vector<EffectInstance> list) {
        for (EffectInstance& fx : list) {
            fx.id = EffectId{next("fx_attr_")};
            fx.masks = masks(std::move(fx.masks));
        }
        return list;
    }

private:
    void addMasks(const std::vector<Mask>& list) {
        for (const Mask& m : list) {
            used_.insert(m.id.value());
        }
    }
    [[nodiscard]] std::string next(const char* prefix) {
        for (;;) {
            std::string id = prefix + std::to_string(++counter_);
            if (used_.insert(id).second) {
                return id;
            }
        }
    }

    std::unordered_set<std::string> used_;
    std::size_t counter_ = 0;
};

} // namespace

std::vector<std::string> clearMediaMeasurements(Clip& clip) {
    std::vector<std::string> dropped;
    BackgroundRemovalSettings& cutout = clip.backgroundRemoval;
    if (cutout.enabled || !cutout.matteCachePath.empty()) {
        const BackgroundRemovalSettings old = std::exchange(cutout, BackgroundRemovalSettings{});
        cutout.modelId = old.modelId;
        cutout.modelPath = old.modelPath;
        cutout.feather = old.feather;
        cutout.edgeExpand = old.edgeExpand;
        cutout.invert = old.invert;
        dropped.emplace_back("background removal");
    }
    if (clip.stabilization.enabled || clip.stabilization.hasTrajectory()) {
        const StabilizationSettings old = std::exchange(clip.stabilization, StabilizationSettings{});
        clip.stabilization.smoothness = old.smoothness;
        clip.stabilization.maxAutoCrop = old.maxAutoCrop;
        clip.stabilization.edgeMirrorPadding = old.edgeMirrorPadding;
        dropped.emplace_back("stabilization");
    }
    if (clip.reframe.enabled || !clip.reframe.samples.empty()) {
        clip.reframe = clip.reframe.choicesOnly();
        dropped.emplace_back("auto reframe");
    }
    if (clip.cleanup.deflicker || clip.cleanup.flicker != nullptr) {
        clip.cleanup = clip.cleanup.choicesOnly();
        dropped.emplace_back("flicker removal");
    }
    if (clip.objectRemoval.enabled || clip.objectRemoval.hasMarks()) {
        clip.objectRemoval = clip.objectRemoval.choicesOnly();
        dropped.emplace_back("object removal");
    }
    if (clip.beauty.hasTracks()) {
        clip.beauty = clip.beauty.choicesOnly();
        dropped.emplace_back("face tracking");
    }
    if (clip.audioSettings.loudness.enabled) {
        clip.audioSettings.loudness = LoudnessSettings{};
        dropped.emplace_back("loudness matching");
    }
    return dropped;
}

Result<ReplaceClipOutcome> replaceClipMedia(Project& project,
                                            const SequenceId& sequenceId,
                                            const ClipId& clipId,
                                            const AssetId& newAssetId,
                                            const ReplaceClipOptions& options) {
    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    Sequence& seq = seqIt->second;
    const auto at = findClipInSequence(seq, clipId);
    if (!at.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId.value() + "' not found");
    }
    const auto assetIt = project.assets.find(newAssetId);
    if (assetIt == project.assets.end()) {
        return Err(ErrorCode::NotFound, "Media '" + newAssetId.value() + "' is not in the project");
    }
    const MediaAsset& media = assetIt->second;
    const Clip original = clipAt(seq, *at);
    const auto* oldSource = std::get_if<MediaClipSource>(&original.source);
    if (oldSource == nullptr) {
        return Err(ErrorCode::InvalidArgument, "Only video, picture and audio clips can be replaced");
    }
    const TrackType trackType = seq.tracks[at->trackIndex].type;
    if (trackType == TrackType::Video && !showsPicture(media)) {
        return Err(ErrorCode::InvalidArgument, "A video clip needs a video or a picture");
    }
    if (trackType == TrackType::Audio && !hasSound(media)) {
        return Err(ErrorCode::InvalidArgument, "'" + media.name + "' has no sound");
    }

    // The clip and the linked clip that plays the other half of the same media
    std::vector<ClipId> targets{clipId};
    if (original.linkGroupId.has_value()) {
        for (const ClipLocation& member : findClipsInLinkGroup(seq, *original.linkGroupId)) {
            const Clip& c = clipAt(seq, member);
            const auto* source = std::get_if<MediaClipSource>(&c.source);
            if (member.clipId != clipId && source != nullptr && source->assetId == oldSource->assetId &&
                seq.tracks[member.trackIndex].type != trackType &&
                c.timelineRange().overlaps(original.timelineRange())) {
                targets.push_back(member.clipId);
            }
        }
    }
    for (const ClipId& id : targets) {
        const Track& track = seq.tracks[findClipInSequence(seq, id)->trackIndex];
        if (track.locked) {
            return Err(ErrorCode::InvalidState, "Track '" + track.name + "' is locked");
        }
    }

    const Rational fps = seq.frameRate;
    const RationalTime zero{0, fps};
    const bool endless = media.kind == MediaKind::Image || media.duration.value() <= 0;
    const RationalTime end = media.duration.rescaledTo(fps, RoundingMode::Floor);
    RationalTime start = endless ? zero : options.sourceStart.rescaledTo(fps);
    if (start.isNegative() || (!endless && start >= end)) {
        start = zero;
    }
    // Every linked clip keeps its distance to this one, and none may start before the media does
    RationalTime shift = (start - original.sourceIn).rescaledTo(fps);
    for (const ClipId& id : targets) {
        const RationalTime in = clipAt(seq, *findClipInSequence(seq, id)).sourceIn + shift;
        if (in.isNegative()) {
            shift = (shift - in).rescaledTo(fps);
        }
    }

    ReplaceClipOutcome outcome;
    std::unordered_set<std::size_t> touched;
    for (const ClipId& id : targets) {
        const ClipLocation loc = *findClipInSequence(seq, id);
        Track& track = seq.tracks[loc.trackIndex];
        touched.insert(loc.trackIndex);
        if (track.type == TrackType::Audio && !hasSound(media)) {
            track.clips.erase(track.clips.begin() + static_cast<std::ptrdiff_t>(loc.clipIndex));
            outcome.soundRemoved = true;
            continue;
        }
        Clip& c = track.clips[loc.clipIndex];
        c.source = MediaClipSource{newAssetId};
        c.name = media.name.empty() ? c.name : media.name;
        c.multicam.reset();
        for (std::string& what : clearMediaMeasurements(c)) {
            if (std::find(outcome.dropped.begin(), outcome.dropped.end(), what) == outcome.dropped.end()) {
                outcome.dropped.push_back(std::move(what));
            }
        }
        if (endless) {
            c.sourceIn = zero;
            if (c.timeRemap.isFreezeFrame()) {
                c.timeRemap.frozenSourceTime = zero;
            }
            continue;
        }
        if (c.timeRemap.isFreezeFrame()) {
            const RationalTime held = std::min(start, (end - RationalTime{1, fps}).rescaledTo(fps));
            c.sourceIn = held;
            c.timeRemap.frozenSourceTime = held;
            continue;
        }
        c.sourceIn = (c.sourceIn + shift).rescaledTo(fps);
        const RationalTime left = (end - c.sourceIn).rescaledTo(fps);
        if (left.value() <= 0) {
            return Err(ErrorCode::OutOfRange, "'" + media.name + "' is too short for this clip");
        }
        if (left < c.timeRemap.effectiveSourceSpan(c.duration)) {
            const RationalTime oldLength = c.duration;
            const double slower = left.toSecondsDouble() / std::max(1e-6, oldLength.toSecondsDouble());
            if (options.stretchShortMedia && c.timeRemap.mode == TimeRemapMode::Constant &&
                slower >= TimeRemap::kMinConstantRate) {
                c.timeRemap.rate = slower;
                outcome.stretched = true;
            } else {
                const RationalTime fits = c.timeRemap.computeSynchronizedTimelineDuration(left, fps);
                c.duration = std::min(oldLength, fits);
                outcome.shortened = c.duration < oldLength || outcome.shortened;
            }
            c.timeRemap.constantSourceSpan = left;
            if (c.timeRemap.referenceDuration.has_value()) {
                c.timeRemap.referenceDuration = c.duration;
            }
        }
    }
    if (outcome.soundRemoved && original.linkGroupId.has_value()) {
        const auto rest = findClipsInLinkGroup(seq, *original.linkGroupId);
        if (rest.size() == 1) {
            clipAt(seq, rest[0]).linkGroupId.reset();
        }
    }
    for (const std::size_t t : touched) {
        sanitizeTrackTransitions(seq.tracks[t]);
    }
    for (PlaceholderSlot& slot : project.templateManifest.placeholders) {
        if (slot.boundClipId == clipId) {
            slot.filled = true;
        }
    }
    return outcome;
}

Result<ClipAttributes> copyClipAttributes(const Project& project,
                                          const SequenceId& sequenceId,
                                          const ClipId& clipId) {
    const auto seqIt = project.sequences.find(sequenceId);
    const auto at = seqIt != project.sequences.end() ? findClipInSequence(seqIt->second, clipId) : std::nullopt;
    if (!at.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId.value() + "' not found");
    }
    const Sequence& seq = seqIt->second;
    ClipAttributes out;
    out.clip = clipAt(seq, *at);
    if (const auto sound = soundClip(seq, *at)) {
        out.audio = clipAt(seq, *sound).audioSettings;
    }
    out.available = attributesOf(out.clip, seq.tracks[at->trackIndex].type, out.audio.has_value());
    if (out.clip.timeRemap.isFreezeFrame()) {
        out.available &= ~bit(ClipAttribute::Speed); // A held frame is not a speed
    }
    out.changed = changedFromDefault(out.clip, out.audio) & out.available;
    return out;
}

Result<std::size_t> pasteClipAttributes(Project& project,
                                        const SequenceId& sequenceId,
                                        const std::vector<ClipId>& targets,
                                        const ClipAttributes& attributes,
                                        ClipAttributeSet chosen) {
    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    Sequence& seq = seqIt->second;
    chosen &= attributes.available;
    if (chosen == 0 || targets.empty()) {
        return Err(ErrorCode::InvalidArgument, "Choose at least one setting and one clip");
    }

    FreshIds ids(project);
    const Clip& from = attributes.clip;
    std::unordered_set<ClipId> soundDone;
    std::vector<ClipId> speedTargets;
    std::size_t changed = 0;
    bool sawLocked = false;
    for (const ClipId& id : targets) {
        const auto at = findClipInSequence(seq, id);
        if (!at.has_value()) {
            return Err(ErrorCode::NotFound, "Clip '" + id.value() + "' not found");
        }
        const Track& track = seq.tracks[at->trackIndex];
        if (track.locked) {
            sawLocked = true;
            continue;
        }
        Clip& c = clipAt(seq, *at);
        const auto sound = soundClip(seq, *at);
        const ClipAttributeSet use = chosen & attributesOf(c, track.type, sound.has_value());
        const auto has = [use](ClipAttribute a) { return (use & bit(a)) != 0U; };
        if (has(ClipAttribute::Transform)) {
            c.transform = from.transform;
            c.follow.reset();
        }
        if (has(ClipAttribute::Blend)) {
            c.opacity = from.opacity;
            c.blendMode = from.blendMode;
        }
        if (has(ClipAttribute::Color)) c.colorGrade = from.colorGrade;
        if (has(ClipAttribute::Beauty)) {
            VideoBeautySettings pasted = from.beauty.choicesOnly();
            pasted.tracks = c.beauty.tracks;
            pasted.bodyAvailable = c.beauty.bodyAvailable;
            pasted.bodyUnavailableReason = c.beauty.bodyUnavailableReason;
            pasted.sourceFileSizeSnapshot = c.beauty.sourceFileSizeSnapshot;
            pasted.sourceLastWriteTicksSnapshot = c.beauty.sourceLastWriteTicksSnapshot;
            c.beauty = std::move(pasted);
        }
        if (has(ClipAttribute::Effects)) {
            c.effects = ids.effects(from.effects);
            c.cleanup.noiseReduction = from.cleanup.noiseReduction;
        }
        if (has(ClipAttribute::Masks)) c.masks = ids.masks(from.masks);
        auto* text = std::get_if<TextClipSource>(&c.source);
        const auto* fromText = std::get_if<TextClipSource>(&from.source);
        if (has(ClipAttribute::Animation)) {
            c.animation = from.animation;
            if (text != nullptr && fromText != nullptr) {
                text->inAnimation = fromText->inAnimation;
                text->outAnimation = fromText->outAnimation;
                text->loopAnimation = fromText->loopAnimation;
            }
        }
        if (has(ClipAttribute::TextStyle) && text != nullptr && fromText != nullptr) {
            text->style = fromText->style;
        }
        bool did = (use & ~(bit(ClipAttribute::Audio) | bit(ClipAttribute::Speed))) != 0U;
        if (has(ClipAttribute::Audio) && attributes.audio.has_value()) {
            if (seq.tracks[sound->trackIndex].locked) {
                sawLocked = true;
            } else {
                if (soundDone.insert(sound->clipId).second) {
                    AudioClipSettings& audio = clipAt(seq, *sound).audioSettings;
                    AudioClipSettings pasted = *attributes.audio;
                    pasted.muted = audio.muted;       // Silent clips stay silent
                    pasted.loudness = audio.loudness; // Measured on the clip's own sound
                    audio = std::move(pasted);
                }
                did = true;
            }
        }
        if (has(ClipAttribute::Speed) && !c.timeRemap.isFreezeFrame()) {
            speedTargets.push_back(id);
            did = true;
        }
        changed += did ? 1U : 0U;
    }

    // Last, because a new speed changes lengths and can move the clips that follow
    std::unordered_set<LinkGroupId> groupsDone;
    for (const ClipId& id : speedTargets) {
        const Clip& c = clipAt(seq, *findClipInSequence(seq, id));
        if (c.linkGroupId.has_value() && !groupsDone.insert(*c.linkGroupId).second) {
            continue; // Its linked clip already took the group along
        }
        TimeRemap speed = from.timeRemap;
        speed.constantSourceSpan.reset();
        speed.referenceDuration.reset();
        if (const auto set = setClipTimeRemap(project, sequenceId, id, speed); !set) {
            return Err(set.error().code, set.error().message);
        }
    }
    if (changed == 0) {
        return sawLocked ? Err(ErrorCode::InvalidState, "The selected clips are on locked tracks")
                         : Err(ErrorCode::InvalidArgument, "The selected clips do not have these settings");
    }
    return changed;
}

} // namespace cutpro::core
