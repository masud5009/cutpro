#include <cutpro/core/commands/nesting_commands.h>

#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] bool clipExistsInTracks(const std::vector<Track>& tracks,
                                      const ClipId& id) noexcept {
    for (const Track& t : tracks) {
        for (const Clip& c : t.clips) {
            if (c.id == id) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] ClipId makeUniqueClipId(const std::vector<Track>& tracks,
                                      const std::string& prefix) {
    for (std::uint32_t idx = 1;; ++idx) {
        const ClipId cand{prefix + std::to_string(idx)};
        if (!clipExistsInTracks(tracks, cand)) {
            return cand;
        }
    }
}

[[nodiscard]] TrackId makeUniqueTrackId(const std::vector<Track>& tracks,
                                        const std::string& prefix) {
    for (std::uint32_t idx = 1;; ++idx) {
        const TrackId cand{prefix + std::to_string(idx)};
        bool used = false;
        for (const Track& t : tracks) {
            if (t.id == cand) {
                used = true;
                break;
            }
        }
        if (!used) {
            return cand;
        }
    }
}

[[nodiscard]] SequenceId makeUniqueSequenceId(const Project& project,
                                              const std::string& prefix) {
    for (std::uint32_t idx = 1;; ++idx) {
        const SequenceId cand{prefix + std::to_string(idx)};
        if (!project.sequences.contains(cand)) {
            return cand;
        }
    }
}

[[nodiscard]] LinkGroupId makeUniqueLinkGroupId(const Sequence& seq,
                                                const std::string& prefix) {
    for (std::uint32_t idx = 1;; ++idx) {
        const LinkGroupId cand{prefix + std::to_string(idx)};
        if (findClipsInLinkGroup(seq, cand).empty()) {
            return cand;
        }
    }
}

void sortClipsByStart(Track& track) {
    std::stable_sort(track.clips.begin(),
                     track.clips.end(),
                     [](const Clip& a, const Clip& b) noexcept {
                         return a.timelineStart < b.timelineStart;
                     });
}

} // namespace

bool isSequenceReferencedInProject(const Project& project,
                                   const SequenceId& targetSeqId) noexcept {
    if (targetSeqId.empty()) {
        return false;
    }
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& tr : seq.tracks) {
            for (const Clip& c : tr.clips) {
                if (const auto* seqSrc = std::get_if<SequenceClipSource>(&c.source)) {
                    if (seqSrc->sequenceId == targetSeqId) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// ---- CreateSequenceCommand ----

CreateSequenceCommand::CreateSequenceCommand(Sequence newSequence, bool makeActive)
    : newSequence_(std::move(newSequence)), makeActive_(makeActive) {}

Result<void> CreateSequenceCommand::execute(Project& project) {
    if (newSequence_.id.empty()) {
        return Err(ErrorCode::InvalidArgument, "New SequenceId cannot be empty");
    }
    if (project.sequences.contains(newSequence_.id)) {
        return Err(ErrorCode::AlreadyExists,
                   "Sequence '" + newSequence_.id.value() + "' already exists");
    }

    previousActiveId_ = project.activeSequenceId;
    project.sequences.emplace(newSequence_.id, newSequence_);
    if (makeActive_ || !project.activeSequenceId.has_value()) {
        project.activeSequenceId = newSequence_.id;
    }
    executed_ = true;
    return Result<void>::ok();
}

Result<void> CreateSequenceCommand::undo(Project& project) {
    if (!executed_) {
        return Err(ErrorCode::InvalidState, "CreateSequenceCommand was never executed");
    }
    project.sequences.erase(newSequence_.id);
    project.activeSequenceId = previousActiveId_;
    return Result<void>::ok();
}

std::string CreateSequenceCommand::description() const {
    return "Create Sequence: " + newSequence_.name;
}

// ---- DeleteSequenceCommand ----

DeleteSequenceCommand::DeleteSequenceCommand(SequenceId sequenceId)
    : sequenceId_(std::move(sequenceId)) {}

Result<void> DeleteSequenceCommand::execute(Project& project) {
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' not found for deletion");
    }
    if (project.sequences.size() <= 1U) {
        return Err(ErrorCode::InvalidState,
                   "Cannot delete the last remaining sequence in the project");
    }
    if (isSequenceReferencedInProject(project, sequenceId_)) {
        return Err(ErrorCode::InvalidState,
                   "Cannot delete sequence '" + it->second.name +
                       "' because it is referenced as a nested sequence in another timeline");
    }

    previousActiveId_ = project.activeSequenceId;
    deletedSequence_ = it->second;
    project.sequences.erase(it);

    if (project.activeSequenceId == sequenceId_) {
        project.activeSequenceId = project.sequences.begin()->first;
    }
    return Result<void>::ok();
}

Result<void> DeleteSequenceCommand::undo(Project& project) {
    if (!deletedSequence_.has_value()) {
        return Err(ErrorCode::InvalidState, "DeleteSequenceCommand was never executed");
    }
    project.sequences.emplace(sequenceId_, *deletedSequence_);
    project.activeSequenceId = previousActiveId_;
    return Result<void>::ok();
}

std::string DeleteSequenceCommand::description() const {
    return "Delete Sequence";
}

// ---- InsertAdjustmentLayerCommand ----

InsertAdjustmentLayerCommand::InsertAdjustmentLayerCommand(SequenceId sequenceId,
                                                           RationalTime timelineStart,
                                                           RationalTime duration,
                                                           InsertAdjustmentLayerOptions options,
                                                           ClipId* outCreatedClipId)
    : sequenceId_(std::move(sequenceId)),
      timelineStart_(timelineStart),
      duration_(duration),
      options_(std::move(options)),
      outCreatedClipId_(outCreatedClipId) {}

Result<void> InsertAdjustmentLayerCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Target sequence for Adjustment Layer not found");
    }
    Sequence& seq = seqIt->second;

    const Rational fps = seq.frameRate;
    const RationalTime start =
        timelineStart_.isNegative() ? RationalTime{0, fps} : timelineStart_.rescaledTo(fps);
    RationalTime dur = duration_.rescaledTo(fps);
    if (dur.value() <= 0) {
        dur = RationalTime{std::max<std::int64_t>(1, (fps.num * 5) / fps.den), fps};
    }

    if (!capturedBefore_) {
        previousTracks_ = seq.tracks;
        capturedBefore_ = true;
    } else {
        // Re-apply cleanly from baseline on Redo
        seq.tracks = previousTracks_;
    }

    if (createdClipId_.empty()) {
        createdClipId_ = options_.forcedClipId.has_value() && !options_.forcedClipId->empty()
                             ? *options_.forcedClipId
                             : makeUniqueClipId(seq.tracks, "clip_adj_");
    }
    if (clipExistsInTracks(seq.tracks, createdClipId_)) {
        return Err(ErrorCode::AlreadyExists,
                   "Adjustment layer ClipId '" + createdClipId_.value() + "' already exists");
    }

    const TimeRange desiredRange{start, dur};

    // Locate video tracks (ordered bottom-to-top in `seq.tracks`: index 0 = V1 primary, >= 1 = overlays)
    std::vector<std::size_t> videoIndices;
    std::size_t insertAfterVideoIdx = 0;
    for (std::size_t i = 0; i < seq.tracks.size(); ++i) {
        if (seq.tracks[i].type == TrackType::Video) {
            videoIndices.push_back(i);
            insertAfterVideoIdx = i + 1U;
        }
    }

    std::optional<std::size_t> targetTrackIdx;
    if (options_.preferredTrackId.has_value() && !options_.preferredTrackId->empty()) {
        for (std::size_t i = 0; i < seq.tracks.size(); ++i) {
            if (seq.tracks[i].id == *options_.preferredTrackId) {
                if (seq.tracks[i].type != TrackType::Video) {
                    return Err(ErrorCode::InvalidArgument,
                               "Adjustment Layer can only be placed on a Video track");
                }
                if (seq.tracks[i].locked) {
                    return Err(ErrorCode::InvalidState,
                               "Target track for Adjustment Layer is locked");
                }
                targetTrackIdx = i;
                break;
            }
        }
        if (!targetTrackIdx.has_value()) {
            return Err(ErrorCode::NotFound, "Preferred track for Adjustment Layer not found");
        }
    } else {
        // Find an unlocked overlay video track strictly above primary `V1` (`videoIndices[0]`)
        // that has no overlapping clip in `desiredRange`.
        for (std::size_t k = 1; k < videoIndices.size(); ++k) {
            const Track& cand = seq.tracks[videoIndices[k]];
            if (cand.locked) {
                continue;
            }
            bool overlaps = false;
            for (const Clip& existing : cand.clips) {
                if (existing.timelineRange().overlaps(desiredRange)) {
                    overlaps = true;
                    break;
                }
            }
            if (!overlaps) {
                targetTrackIdx = videoIndices[k];
                break;
            }
        }

        // If `seq` had zero video tracks at all, create V1 first so Adjustment Layer sits above V1 on V2!
        if (videoIndices.empty()) {
            Track v1;
            v1.id = makeUniqueTrackId(seq.tracks, "v");
            v1.name = "V1  •  Main Video";
            v1.type = TrackType::Video;
            seq.tracks.insert(seq.tracks.begin(), std::move(v1));
            videoIndices.push_back(0U);
            insertAfterVideoIdx = 1U;
        }

        if (!targetTrackIdx.has_value()) {
            Track overlay;
            overlay.id = makeUniqueTrackId(seq.tracks, "v_adj_");
            overlay.name = "V" + std::to_string(videoIndices.size() + 1U) + "  •  Adjustment";
            overlay.type = TrackType::Video;
            overlay.visible = true;
            overlay.syncLock = true;
            seq.tracks.insert(
                seq.tracks.begin() + static_cast<std::ptrdiff_t>(insertAfterVideoIdx),
                std::move(overlay));
            targetTrackIdx = insertAfterVideoIdx;
        }
    }

    Clip adjClip;
    adjClip.id = createdClipId_;
    adjClip.name = options_.clipName.empty() ? "Adjustment Layer" : options_.clipName;
    adjClip.source = AdjustmentLayerSource{};
    adjClip.timelineStart = start;
    adjClip.duration = dur;
    adjClip.sourceIn = RationalTime{0, fps};

    const TrackId dstTrackId = seq.tracks[*targetTrackIdx].id;
    const auto ovRes = overwriteClip(project, sequenceId_, dstTrackId, std::move(adjClip));
    if (!ovRes) {
        seq.tracks = previousTracks_;
        return ovRes;
    }

    if (outCreatedClipId_ != nullptr) {
        *outCreatedClipId_ = createdClipId_;
        outCreatedClipId_ = nullptr;
    }
    return Result<void>::ok();
}

Result<void> InsertAdjustmentLayerCommand::undo(Project& project) {
    if (!capturedBefore_) {
        return Err(ErrorCode::InvalidState, "InsertAdjustmentLayerCommand was never executed");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Target sequence for Adjustment Layer undo not found");
    }
    seqIt->second.tracks = previousTracks_;
    return Result<void>::ok();
}

std::string InsertAdjustmentLayerCommand::description() const {
    return "Insert Adjustment Layer";
}

// ---- NestClipsIntoSequenceCommand ----

NestClipsIntoSequenceCommand::NestClipsIntoSequenceCommand(SequenceId hostSequenceId,
                                                           std::vector<ClipId> selectedClipIds,
                                                           NestClipsOptions options,
                                                           SequenceId* outNestedSequenceId,
                                                           ClipId* outNestedVideoClipId)
    : hostSequenceId_(std::move(hostSequenceId)),
      selectedClipIds_(std::move(selectedClipIds)),
      options_(std::move(options)),
      outNestedSequenceId_(outNestedSequenceId),
      outNestedVideoClipId_(outNestedVideoClipId) {}

Result<void> NestClipsIntoSequenceCommand::execute(Project& project) {
    const auto hostIt = project.sequences.find(hostSequenceId_);
    if (hostIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Host sequence '" + hostSequenceId_.value() + "' not found for nesting");
    }
    if (selectedClipIds_.empty()) {
        return Err(ErrorCode::InvalidArgument, "Cannot nest an empty clip selection");
    }

    Sequence& hostSeq = hostIt->second;

    if (builtOnce_) {
        if (project.sequences.contains(createdSequenceId_)) {
            return Err(ErrorCode::AlreadyExists,
                       "Nested sequence '" + createdSequenceId_.value() + "' already exists");
        }
        project.sequences.emplace(createdSequenceId_, builtChildSequence_);
        hostSeq.tracks = nextHostTracks_;
        return Result<void>::ok();
    }

    // 1. Expand clip set with linked A/V siblings when `includeLinkedClips` is enabled
    std::unordered_set<ClipId> selectedSet;
    for (const ClipId& cid : selectedClipIds_) {
        if (!cid.empty()) {
            selectedSet.insert(cid);
        }
    }

    if (options_.includeLinkedClips) {
        std::vector<LinkGroupId> groupsToExpand;
        for (const Track& tr : hostSeq.tracks) {
            for (const Clip& c : tr.clips) {
                if (selectedSet.contains(c.id) && c.linkGroupId.has_value()) {
                    groupsToExpand.push_back(*c.linkGroupId);
                }
            }
        }
        for (const LinkGroupId& lg : groupsToExpand) {
            for (const ClipLocation& member : findClipsInLinkGroup(hostSeq, lg)) {
                selectedSet.insert(member.clipId);
            }
        }
    }

    // 2. Verify all selected clips exist in `hostSeq`, check track locks, and compute `[minStart, maxEnd)`
    std::size_t matchedCount = 0;
    bool hasMinMax = false;
    const Rational fps = hostSeq.frameRate;
    RationalTime minStart{0, fps};
    RationalTime maxEnd{0, fps};

    std::optional<std::size_t> firstVisualTrackIdx;
    std::optional<std::size_t> firstAudioTrackIdx;

    for (std::size_t tIdx = 0; tIdx < hostSeq.tracks.size(); ++tIdx) {
        const Track& tr = hostSeq.tracks[tIdx];
        for (const Clip& c : tr.clips) {
            if (!selectedSet.contains(c.id)) {
                continue;
            }
            if (tr.locked) {
                return Err(ErrorCode::InvalidState,
                           "Cannot nest clips on locked track '" + tr.name + "'");
            }
            ++matchedCount;
            const RationalTime cs = c.timelineStart.rescaledTo(fps);
            const RationalTime ce = c.timelineRange().end().rescaledTo(fps);
            if (!hasMinMax) {
                minStart = cs;
                maxEnd = ce;
                hasMinMax = true;
            } else {
                if (cs < minStart) minStart = cs;
                if (ce > maxEnd) maxEnd = ce;
            }

            if (tr.type == TrackType::Audio) {
                if (!firstAudioTrackIdx.has_value()) firstAudioTrackIdx = tIdx;
            } else {
                if (!firstVisualTrackIdx.has_value()) firstVisualTrackIdx = tIdx;
            }
        }
    }

    if (matchedCount == 0 || !hasMinMax || maxEnd <= minStart) {
        return Err(ErrorCode::NotFound, "No valid clips found in host sequence to nest");
    }
    if (matchedCount < selectedClipIds_.size()) {
        // Ensure every explicitly requested ClipId was actually present in `hostSeq`
        for (const ClipId& reqId : selectedClipIds_) {
            if (!findClipInSequence(hostSeq, reqId).has_value()) {
                return Err(ErrorCode::NotFound,
                           "Selected clip '" + reqId.value() + "' not found in host sequence");
            }
        }
    }

    const SequenceId childSeqId =
        (options_.forcedNestedSequenceId.has_value() && !options_.forcedNestedSequenceId->empty())
            ? *options_.forcedNestedSequenceId
            : makeUniqueSequenceId(project, "seq_nest_");
    if (project.sequences.contains(childSeqId) || childSeqId == hostSequenceId_) {
        return Err(ErrorCode::AlreadyExists,
                   "Nested SequenceId '" + childSeqId.value() + "' already exists or matches host");
    }

    // 3. Construct child `Sequence` re-based so `minStart -> 0`
    Sequence childSeq;
    childSeq.id = childSeqId;
    childSeq.name = options_.nestedSequenceName.empty() ? "Nested Sequence"
                                                        : options_.nestedSequenceName;
    childSeq.frameRate = hostSeq.frameRate;
    childSeq.width = hostSeq.width;
    childSeq.height = hostSeq.height;
    childSeq.sampleRate = hostSeq.sampleRate;
    childSeq.colorSpace = hostSeq.colorSpace;
    childSeq.masterBus = hostSeq.masterBus;

    std::vector<Track> updatedHostTracks = hostSeq.tracks;

    for (std::size_t tIdx = 0; tIdx < hostSeq.tracks.size(); ++tIdx) {
        const Track& srcTrack = hostSeq.tracks[tIdx];
        Track childTrack;
        childTrack.id = srcTrack.id;
        childTrack.name = srcTrack.name;
        childTrack.type = srcTrack.type;
        childTrack.visible = srcTrack.visible;
        childTrack.muted = srcTrack.muted;
        childTrack.solo = false;
        childTrack.locked = false;
        childTrack.syncLock = srcTrack.syncLock;
        childTrack.magnetic = false;
        childTrack.blendMode = srcTrack.blendMode;
        childTrack.opacity = srcTrack.opacity;
        childTrack.channelStrip = srcTrack.channelStrip;

        std::vector<Clip> remainingHostClips;
        for (const Clip& c : srcTrack.clips) {
            if (selectedSet.contains(c.id)) {
                Clip moved = c;
                moved.timelineStart = (c.timelineStart - minStart).rescaledTo(fps);
                childTrack.clips.push_back(std::move(moved));
            } else {
                remainingHostClips.push_back(c);
            }
        }

        if (!childTrack.clips.empty()) {
            // Move transitions completely enclosed within `selectedSet` into `childTrack`
            std::vector<Transition> remainingHostTransitions;
            for (const Transition& tr : srcTrack.transitions) {
                const bool fromOk = tr.fromClipId.empty() || selectedSet.contains(tr.fromClipId);
                const bool toOk = tr.toClipId.empty() || selectedSet.contains(tr.toClipId);
                const bool touchesSelected =
                    (!tr.fromClipId.empty() && selectedSet.contains(tr.fromClipId)) ||
                    (!tr.toClipId.empty() && selectedSet.contains(tr.toClipId));
                if (touchesSelected && fromOk && toOk) {
                    childTrack.transitions.push_back(tr);
                } else if (!touchesSelected) {
                    remainingHostTransitions.push_back(tr);
                }
            }
            sortClipsByStart(childTrack);
            sanitizeTrackTransitions(childTrack);
            childSeq.tracks.push_back(std::move(childTrack));

            updatedHostTracks[tIdx].clips = std::move(remainingHostClips);
            updatedHostTracks[tIdx].transitions = std::move(remainingHostTransitions);
            sanitizeTrackTransitions(updatedHostTracks[tIdx]);
        }
    }

    // Ensure child sequence always has at least 1 Video and 1 Audio track for editing ergonomics
    bool childHasVideo = false;
    bool childHasAudio = false;
    for (const Track& ct : childSeq.tracks) {
        if (ct.type == TrackType::Audio) childHasAudio = true;
        else childHasVideo = true;
    }
    if (!childHasVideo) {
        Track defV;
        defV.id = makeUniqueTrackId(childSeq.tracks, "v");
        defV.name = "V1  •  Video";
        defV.type = TrackType::Video;
        childSeq.tracks.insert(childSeq.tracks.begin(), std::move(defV));
    }
    if (!childHasAudio) {
        Track defA;
        defA.id = makeUniqueTrackId(childSeq.tracks, "a");
        defA.name = "A1  •  Audio";
        defA.type = TrackType::Audio;
        childSeq.tracks.push_back(std::move(defA));
    }

    // 4. Insert `SequenceClipSource{childSeqId}` clip(s) into `updatedHostTracks` at `minStart`
    const RationalTime nestDuration = (maxEnd - minStart).rescaledTo(fps);
    std::optional<LinkGroupId> parentLinkGroup;
    if (firstVisualTrackIdx.has_value() && firstAudioTrackIdx.has_value()) {
        parentLinkGroup = makeUniqueLinkGroupId(hostSeq, "lg_nest_");
    }

    ClipId parentVidId;
    if (firstVisualTrackIdx.has_value()) {
        // If the lowest participating visual track was a Caption track, move to an unlocked Video track!
        std::size_t targetVIdx = *firstVisualTrackIdx;
        if (updatedHostTracks[targetVIdx].type == TrackType::Caption) {
            for (std::size_t i = 0; i < updatedHostTracks.size(); ++i) {
                if (updatedHostTracks[i].type == TrackType::Video && !updatedHostTracks[i].locked) {
                    targetVIdx = i;
                    break;
                }
            }
        }

        parentVidId =
            (options_.forcedParentVideoClipId.has_value() &&
             !options_.forcedParentVideoClipId->empty())
                ? *options_.forcedParentVideoClipId
                : makeUniqueClipId(updatedHostTracks, "clip_nest_v_");

        Clip vNest;
        vNest.id = parentVidId;
        vNest.name = childSeq.name;
        vNest.source = SequenceClipSource{childSeqId};
        vNest.timelineStart = minStart;
        vNest.duration = nestDuration;
        vNest.sourceIn = RationalTime{0, fps};
        vNest.linkGroupId = parentLinkGroup;

        updatedHostTracks[targetVIdx].clips.push_back(std::move(vNest));
        sortClipsByStart(updatedHostTracks[targetVIdx]);
        sanitizeTrackTransitions(updatedHostTracks[targetVIdx]);
    }

    if (firstAudioTrackIdx.has_value()) {
        const ClipId parentAudId =
            (options_.forcedParentAudioClipId.has_value() &&
             !options_.forcedParentAudioClipId->empty())
                ? *options_.forcedParentAudioClipId
                : makeUniqueClipId(updatedHostTracks, "clip_nest_a_");
        if (!firstVisualTrackIdx.has_value()) {
            parentVidId = parentAudId;
        }

        Clip aNest;
        aNest.id = parentAudId;
        aNest.name = childSeq.name;
        aNest.source = SequenceClipSource{childSeqId};
        aNest.timelineStart = minStart;
        aNest.duration = nestDuration;
        aNest.sourceIn = RationalTime{0, fps};
        aNest.linkGroupId = parentLinkGroup;

        updatedHostTracks[*firstAudioTrackIdx].clips.push_back(std::move(aNest));
        sortClipsByStart(updatedHostTracks[*firstAudioTrackIdx]);
        sanitizeTrackTransitions(updatedHostTracks[*firstAudioTrackIdx]);
    }

    // 5. Validate DAG acyclicity on a trial `Project` state before committing
    previousHostTracks_ = hostSeq.tracks;
    project.sequences.emplace(childSeqId, childSeq);
    hostSeq.tracks = updatedHostTracks;

    if (const auto dagRes = project.validateSequenceGraph(); !dagRes) {
        hostSeq.tracks = previousHostTracks_;
        project.sequences.erase(childSeqId);
        return dagRes;
    }

    createdSequenceId_ = childSeqId;
    createdVideoClipId_ = parentVidId;
    builtChildSequence_ = std::move(childSeq);
    nextHostTracks_ = std::move(updatedHostTracks);
    builtOnce_ = true;

    if (outNestedSequenceId_ != nullptr) {
        *outNestedSequenceId_ = createdSequenceId_;
        outNestedSequenceId_ = nullptr;
    }
    if (outNestedVideoClipId_ != nullptr) {
        *outNestedVideoClipId_ = createdVideoClipId_;
        outNestedVideoClipId_ = nullptr;
    }
    return Result<void>::ok();
}

Result<void> NestClipsIntoSequenceCommand::undo(Project& project) {
    if (!builtOnce_) {
        return Err(ErrorCode::InvalidState, "NestClipsIntoSequenceCommand was never executed");
    }
    const auto hostIt = project.sequences.find(hostSequenceId_);
    if (hostIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Host sequence not found for NestClips undo");
    }
    hostIt->second.tracks = previousHostTracks_;
    project.sequences.erase(createdSequenceId_);
    return Result<void>::ok();
}

std::string NestClipsIntoSequenceCommand::description() const {
    return "Nest Clips into Sequence";
}

} // namespace cutpro::core
