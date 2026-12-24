#include <cutpro/core/timeline/sequence_snapshot.h>

#include <algorithm>

namespace cutpro::core {

Result<std::shared_ptr<const SequenceSnapshot>> SequenceSnapshot::buildRecursive(
    const Project& project,
    const SequenceId& sequenceId,
    std::uint64_t version,
    const std::shared_ptr<const AssetLibrary>& sharedAssets,
    const std::shared_ptr<const TemplateManifest>& sharedManifest,
    std::unordered_map<SequenceId, std::shared_ptr<const SequenceSnapshot>>& builtCache) {
    if (const auto cachedIt = builtCache.find(sequenceId); cachedIt != builtCache.end()) {
        return cachedIt->second;
    }

    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId.value() + "' not found when building snapshot");
    }
    const Sequence& srcSeq = seqIt->second;

    std::shared_ptr<SequenceSnapshot> snap(new SequenceSnapshot());
    snap->version_ = version;
    snap->id_ = srcSeq.id;
    snap->name_ = srcSeq.name;
    snap->frameRate_ = srcSeq.frameRate;
    snap->width_ = srcSeq.width;
    snap->height_ = srcSeq.height;
    snap->aspectLabel_ = srcSeq.aspectLabel;
    snap->defaultScalingMode_ = srcSeq.defaultScalingMode;
    snap->background_ = srcSeq.background;
    snap->coverFrameTimestamp_ = srcSeq.coverFrameTimestamp;
    snap->sampleRate_ = srcSeq.sampleRate;
    snap->colorSpace_ = srcSeq.colorSpace;
    snap->masterBus_ = srcSeq.masterBus;
    snap->assets_ = sharedAssets;
    snap->templateManifest_ = sharedManifest;

    RationalTime maxEnd{0, srcSeq.frameRate};
    snap->tracks_.reserve(srcSeq.tracks.size());

    for (std::size_t tIdx = 0; tIdx < srcSeq.tracks.size(); ++tIdx) {
        snap->tracks_.emplace_back(srcSeq.tracks[tIdx]);
        const auto& sortedClips = snap->tracks_.back().clips();

        for (std::size_t cIdx = 0; cIdx < sortedClips.size(); ++cIdx) {
            const Clip& clip = sortedClips[cIdx];
            snap->clipIndexById_.emplace(clip.id, std::make_pair(tIdx, cIdx));

            const RationalTime clipEnd = clip.timelineRange().end();
            if (clipEnd > maxEnd) {
                maxEnd = clipEnd.rescaledTo(srcSeq.frameRate, RoundingMode::Ceil);
            }

            if (const auto* nestedSrc = std::get_if<SequenceClipSource>(&clip.source)) {
                if (!snap->nestedSequences_.contains(nestedSrc->sequenceId)) {
                    const auto childRes = buildRecursive(
                        project,
                        nestedSrc->sequenceId,
                        version,
                        sharedAssets,
                        sharedManifest,
                        builtCache);
                    if (!childRes) {
                        return childRes;
                    }
                    snap->nestedSequences_.emplace(nestedSrc->sequenceId, childRes.value());
                }
            }
        }
    }

    snap->totalDuration_ = maxEnd;
    std::shared_ptr<const SequenceSnapshot> constSnap = std::move(snap);
    builtCache.emplace(sequenceId, constSnap);
    return constSnap;
}

TrackSnapshot::TrackSnapshot(Track track) : track_(std::move(track)) {
    std::stable_sort(track_.clips.begin(),
                     track_.clips.end(),
                     [](const Clip& a, const Clip& b) noexcept {
                         return a.timelineStart < b.timelineStart;
                     });
}

const Clip* TrackSnapshot::clipAt(const RationalTime& timelineTime) const noexcept {
    if (track_.clips.empty() || !timelineTime.isValid() || timelineTime.isNegative()) {
        return nullptr;
    }

    const auto upper = std::upper_bound(
        track_.clips.begin(),
        track_.clips.end(),
        timelineTime,
        [](const RationalTime& target, const Clip& clip) noexcept {
            return target < clip.timelineStart;
        });

    if (upper == track_.clips.begin()) {
        return nullptr;
    }

    const Clip& candidate = *(upper - 1);
    return candidate.timelineRange().contains(timelineTime) ? &candidate : nullptr;
}

std::vector<const Clip*> TrackSnapshot::activeClipsInRange(const TimeRange& range) const {
    std::vector<const Clip*> active;
    if (track_.clips.empty() || range.empty()) {
        return active;
    }

    const RationalTime start = range.start();
    const RationalTime end = range.end();

    // Binary search for the first clip whose end() > start
    const auto first = std::lower_bound(
        track_.clips.begin(),
        track_.clips.end(),
        start,
        [](const Clip& clip, const RationalTime& rangeStart) noexcept {
            return clip.timelineRange().end() <= rangeStart;
        });

    for (auto it = first; it != track_.clips.end(); ++it) {
        if (it->timelineStart >= end) {
            break;
        }
        active.push_back(&(*it));
    }
    return active;
}

Result<std::shared_ptr<const SequenceSnapshot>> SequenceSnapshot::create(
    const Project& project,
    const SequenceId& sequenceId,
    std::uint64_t version) {
    if (!project.sequences.contains(sequenceId)) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId.value() + "' does not exist in project");
    }
    if (const auto dagRes = project.validateSequenceGraph(); !dagRes) {
        return Err(dagRes.error().code, dagRes.error().message);
    }

    const auto sharedAssets = std::make_shared<const AssetLibrary>(project.assets);
    const auto sharedManifest =
        std::make_shared<const TemplateManifest>(project.templateManifest);
    std::unordered_map<SequenceId, std::shared_ptr<const SequenceSnapshot>> builtCache;
    return buildRecursive(project, sequenceId, version, sharedAssets, sharedManifest, builtCache);
}

std::vector<SequenceSnapshot::ActiveClipRef> SequenceSnapshot::clipsAt(
    const RationalTime& timelineTime) const {
    std::vector<ActiveClipRef> out;
    for (std::size_t tIdx = 0; tIdx < tracks_.size(); ++tIdx) {
        if (const Clip* c = tracks_[tIdx].clipAt(timelineTime); c != nullptr) {
            out.push_back(ActiveClipRef{&tracks_[tIdx], tIdx, c});
        }
    }
    return out;
}

std::vector<SequenceSnapshot::ActiveClipRef> SequenceSnapshot::activeClipsInRange(
    const TimeRange& range) const {
    std::vector<ActiveClipRef> out;
    for (std::size_t tIdx = 0; tIdx < tracks_.size(); ++tIdx) {
        const auto trackHits = tracks_[tIdx].activeClipsInRange(range);
        for (const Clip* c : trackHits) {
            out.push_back(ActiveClipRef{&tracks_[tIdx], tIdx, c});
        }
    }
    return out;
}

std::optional<SequenceSnapshot::ActiveClipRef> SequenceSnapshot::findClip(
    const ClipId& clipId) const noexcept {
    const auto it = clipIndexById_.find(clipId);
    if (it == clipIndexById_.end()) {
        return std::nullopt;
    }
    const auto [tIdx, cIdx] = it->second;
    return ActiveClipRef{&tracks_[tIdx], tIdx, &tracks_[tIdx].clips()[cIdx]};
}

const MediaAsset* SequenceSnapshot::findAsset(const AssetId& assetId) const noexcept {
    if (assets_ == nullptr) {
        return nullptr;
    }
    const auto it = assets_->find(assetId);
    return it != assets_->end() ? &(it->second) : nullptr;
}

std::shared_ptr<const SequenceSnapshot> SequenceSnapshot::findNestedSequence(
    const SequenceId& nestedId) const noexcept {
    const auto it = nestedSequences_.find(nestedId);
    return it != nestedSequences_.end() ? it->second : nullptr;
}

const PlaceholderSlot* SequenceSnapshot::findUnfilledSlotForClip(
    const ClipId& clipId) const noexcept {
    if (!templateManifest_) {
        return nullptr;
    }
    const PlaceholderSlot* slot = templateManifest_->findSlotForClip(clipId);
    if (slot != nullptr && !slot->filled) {
        return slot;
    }
    return nullptr;
}

Result<std::shared_ptr<const SequenceSnapshot>> SequenceSnapshotPublisher::publish(
    const Project& project,
    const SequenceId& sequenceId) {
    const std::uint64_t assignedVer = nextVersion_.fetch_add(1, std::memory_order_relaxed);
    auto snapRes = SequenceSnapshot::create(project, sequenceId, assignedVer);
    if (!snapRes) {
        return snapRes;
    }
    current_.store(snapRes.value(), std::memory_order_release);
    return snapRes;
}

} // namespace cutpro::core
