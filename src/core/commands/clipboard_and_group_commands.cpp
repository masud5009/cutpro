#include <cutpro/core/commands/clipboard_and_group_commands.h>

#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace cutpro::core {

namespace {

[[nodiscard]] bool clipIdExistsAnywhere(const Project& project, const ClipId& id) {
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& tr : seq.tracks) {
            for (const Clip& c : tr.clips) {
                if (c.id == id) {
                    return true;
                }
            }
        }
    }
    return false;
}

[[nodiscard]] ClipId makeUniqueClipId(const Project& project,
                                      const std::vector<Track>& workingTracks,
                                      std::string_view prefix,
                                      std::uint64_t& counter) {
    auto existsInWorking = [&](const ClipId& cid) {
        for (const Track& tr : workingTracks) {
            for (const Clip& c : tr.clips) {
                if (c.id == cid) {
                    return true;
                }
            }
        }
        return false;
    };

    while (true) {
        ++counter;
        ClipId candidate{std::string(prefix) + "_" + std::to_string(counter)};
        if (!clipIdExistsAnywhere(project, candidate) && !existsInWorking(candidate)) {
            return candidate;
        }
    }
}

[[nodiscard]] LinkGroupId makeUniqueGroupId(const Sequence& seq,
                                            const std::vector<Track>& workingTracks,
                                            std::string_view prefix,
                                            std::uint64_t& counter) {
    auto exists = [&](const LinkGroupId& gid) {
        for (const Track& tr : seq.tracks) {
            for (const Clip& c : tr.clips) {
                if (c.linkGroupId.has_value() && *c.linkGroupId == gid) {
                    return true;
                }
            }
        }
        for (const Track& tr : workingTracks) {
            for (const Clip& c : tr.clips) {
                if (c.linkGroupId.has_value() && *c.linkGroupId == gid) {
                    return true;
                }
            }
        }
        return false;
    };

    while (true) {
        ++counter;
        LinkGroupId candidate{std::string(prefix) + "_" + std::to_string(counter)};
        if (!exists(candidate)) {
            return candidate;
        }
    }
}

[[nodiscard]] TrackId makeUniqueTrackId(const std::vector<Track>& tracks,
                                        TrackType type,
                                        std::uint64_t& counter) {
    const char* pfx = (type == TrackType::Audio)     ? "a_auto"
                      : (type == TrackType::Caption) ? "cap_auto"
                                                     : "v_auto";
    while (true) {
        ++counter;
        TrackId candidate{std::string(pfx) + "_" + std::to_string(counter)};
        const bool clash = std::any_of(tracks.begin(), tracks.end(), [&](const Track& t) {
            return t.id == candidate;
        });
        if (!clash) {
            return candidate;
        }
    }
}

[[nodiscard]] bool trackRangeIsFree(const Track& track, const TimeRange& range) noexcept {
    if (track.locked) {
        return false;
    }
    for (const Clip& existing : track.clips) {
        if (existing.timelineRange().overlaps(range)) {
            return false;
        }
    }
    return true;
}

void sortTrackClipsInPlace(Track& track) {
    std::stable_sort(track.clips.begin(),
                     track.clips.end(),
                     [](const Clip& a, const Clip& b) noexcept {
                         return a.timelineStart < b.timelineStart;
                     });
}

[[nodiscard]] std::size_t appendCompatibleTrack(std::vector<Track>& tracks,
                                                TrackType type,
                                                std::uint64_t& trackIdCounter) {
    std::size_t sameTypeCount = 0;
    for (const Track& t : tracks) {
        if (t.type == type) {
            ++sameTypeCount;
        }
    }

    Track newTrack;
    newTrack.id = makeUniqueTrackId(tracks, type, trackIdCounter);
    newTrack.type = type;
    if (type == TrackType::Audio) {
        newTrack.name = "A" + std::to_string(sameTypeCount + 1);
        tracks.push_back(std::move(newTrack));
        return tracks.size() - 1;
    }

    newTrack.name = (type == TrackType::Caption)
                        ? ("C" + std::to_string(sameTypeCount + 1))
                        : ("V" + std::to_string(sameTypeCount + 1));

    // Insert new Video/Caption track right before the first Audio track so track visual grouping stays clean
    const auto firstAudioIt = std::find_if(tracks.begin(), tracks.end(), [](const Track& t) {
        return t.type == TrackType::Audio;
    });
    const auto insertedIt = tracks.insert(firstAudioIt, std::move(newTrack));
    return static_cast<std::size_t>(std::distance(tracks.begin(), insertedIt));
}

[[nodiscard]] Result<void> instantiateBundleIntoTracks(
    const Project& project,
    const Sequence& seq,
    const ClipboardClipBundle& bundle,
    const RationalTime& baseStart,
    bool tryExactSourceTracksFirst,
    const PasteClipsOptions& options,
    std::vector<Track>& workingTracks,
    std::vector<ClipId>& outCreatedIds) {
    if (bundle.empty()) {
        return Err(ErrorCode::InvalidArgument, "Clipboard bundle is empty");
    }
    if (!baseStart.isValid() || baseStart.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Target paste start time must be non-negative");
    }

    // Count occurrences of each LinkGroupId inside the bundle so only groups with >= 2 copied
    // members stay linked on paste.
    std::unordered_map<LinkGroupId, std::size_t> groupCounts;
    for (const ClipboardClipEntry& entry : bundle.entries) {
        if (entry.clip.linkGroupId.has_value() && !entry.clip.linkGroupId->empty()) {
            ++groupCounts[*entry.clip.linkGroupId];
        }
    }

    std::uint64_t idCounter = 0;
    std::unordered_map<LinkGroupId, LinkGroupId> remappedGroups;
    for (const auto& [oldGid, count] : groupCounts) {
        if (count >= 2) {
            remappedGroups.emplace(
                oldGid, makeUniqueGroupId(seq, workingTracks, "grp", idCounter));
        }
    }

    struct PreparedClip {
        Clip clip;
        TrackType trackType = TrackType::Video;
        std::size_t sourceTrackIndex = 0;
        std::size_t relativeTrackOrder = 0;
        ClipId originalClipId;
    };

    std::vector<PreparedClip> prepared;
    prepared.reserve(bundle.entries.size());
    std::unordered_map<ClipId, ClipId> oldToNewClipId;

    for (const ClipboardClipEntry& entry : bundle.entries) {
        Clip cloned = entry.clip;
        if (const auto* nestedSrc = std::get_if<SequenceClipSource>(&cloned.source)) {
            if (nestedSrc->sequenceId == seq.id ||
                project.wouldCreateCycle(seq.id, nestedSrc->sequenceId)) {
                return Err(ErrorCode::CycleDetected,
                           "Cannot paste nested sequence clip into itself or an ancestor cycle");
            }
        }

        const ClipId freshId = makeUniqueClipId(project, workingTracks, "clip_paste", idCounter);
        oldToNewClipId.emplace(entry.clip.id, freshId);
        cloned.id = freshId;

        const RationalTime destStart =
            (baseStart + entry.relativeStartOffset).rescaledTo(seq.frameRate, RoundingMode::Nearest);
        cloned.timelineStart =
            destStart.isNegative() ? RationalTime{0, seq.frameRate} : destStart;
        cloned.duration = entry.clip.duration.rescaledTo(seq.frameRate, RoundingMode::Nearest);
        if (cloned.duration.value() <= 0) {
            cloned.duration = RationalTime{1, seq.frameRate};
        }

        if (cloned.linkGroupId.has_value()) {
            const auto git = remappedGroups.find(*cloned.linkGroupId);
            if (git != remappedGroups.end()) {
                cloned.linkGroupId = git->second;
            } else {
                cloned.linkGroupId.reset();
            }
        }

        for (std::size_t mIdx = 0; mIdx < cloned.masks.size(); ++mIdx) {
            cloned.masks[mIdx].id =
                MaskId{freshId.value() + "_m" + std::to_string(mIdx + 1)};
        }
        for (std::size_t fxIdx = 0; fxIdx < cloned.effects.size(); ++fxIdx) {
            cloned.effects[fxIdx].id =
                EffectId{freshId.value() + "_fx" + std::to_string(fxIdx + 1)};
        }

        // Reserve ID immediately on a temporary list check by storing in `prepared`
        prepared.push_back(PreparedClip{
            std::move(cloned),
            entry.trackType,
            entry.sourceTrackIndex,
            entry.relativeTrackOrder,
            entry.clip.id,
        });
    }

    // Ensure every generated ClipId is pairwise distinct across `prepared` too
    {
        std::unordered_set<ClipId> usedBatchIds;
        for (PreparedClip& pc : prepared) {
            while (!usedBatchIds.insert(pc.clip.id).second) {
                const ClipId replacement =
                    makeUniqueClipId(project, workingTracks, "clip_paste", idCounter);
                oldToNewClipId[pc.originalClipId] = replacement;
                pc.clip.id = replacement;
            }
        }
    }

    std::unordered_map<ClipId, std::size_t> placedTrackByNewClipId;

    // Fast-path for `Ctrl+D` (`DuplicateClipsCommand`): if every clip fits cleanly onto its
    // original unlocked track at `baseStart + offset`, place them directly on the same tracks!
    bool placedOnExactSourceTracks = false;
    if (tryExactSourceTracksFirst) {
        bool allFitSameTracks = true;
        for (const PreparedClip& pc : prepared) {
            if (pc.sourceTrackIndex >= workingTracks.size() ||
                workingTracks[pc.sourceTrackIndex].type != pc.trackType ||
                !trackRangeIsFree(workingTracks[pc.sourceTrackIndex], pc.clip.timelineRange())) {
                allFitSameTracks = false;
                break;
            }
        }
        if (allFitSameTracks) {
            for (PreparedClip& pc : prepared) {
                outCreatedIds.push_back(pc.clip.id);
                placedTrackByNewClipId.emplace(pc.clip.id, pc.sourceTrackIndex);
                workingTracks[pc.sourceTrackIndex].clips.push_back(std::move(pc.clip));
            }
            for (Track& t : workingTracks) {
                sortTrackClipsInPlace(t);
            }
            placedOnExactSourceTracks = true;
        }
    }

    if (!placedOnExactSourceTracks) {
        auto collectSameTypeTrackIndices = [&](TrackType type) {
            std::vector<std::size_t> indices;
            for (std::size_t i = 0; i < workingTracks.size(); ++i) {
                if (workingTracks[i].type == type) {
                    indices.push_back(i);
                }
            }
            return indices;
        };

        auto resolveBaseOrderIndex = [&](TrackType type,
                                         const std::vector<std::size_t>& sameTypeIndices) -> std::size_t {
            const std::optional<TrackId>& pref =
                (type == TrackType::Audio) ? options.preferredAudioTrackId
                                           : options.preferredVideoTrackId;
            if (pref.has_value() && !pref->empty()) {
                for (std::size_t ord = 0; ord < sameTypeIndices.size(); ++ord) {
                    if (workingTracks[sameTypeIndices[ord]].id == *pref) {
                        return ord;
                    }
                }
            }
            return 0;
        };

        std::uint64_t trackCounter = 0;
        for (PreparedClip& pc : prepared) {
            auto sameTypeIndices = collectSameTypeTrackIndices(pc.trackType);
            const std::size_t baseOrd = resolveBaseOrderIndex(pc.trackType, sameTypeIndices);
            const std::size_t desiredOrd = baseOrd + pc.relativeTrackOrder;

            std::optional<std::size_t> chosenTrackIdx;
            for (std::size_t ord = desiredOrd; ord < sameTypeIndices.size(); ++ord) {
                const std::size_t candIdx = sameTypeIndices[ord];
                if (trackRangeIsFree(workingTracks[candIdx], pc.clip.timelineRange())) {
                    chosenTrackIdx = candIdx;
                    break;
                }
            }
            if (!chosenTrackIdx.has_value()) {
                // Also check lower tracks of the same type before creating a new track
                for (std::size_t ord = 0; ord < std::min(desiredOrd, sameTypeIndices.size()); ++ord) {
                    const std::size_t candIdx = sameTypeIndices[ord];
                    if (trackRangeIsFree(workingTracks[candIdx], pc.clip.timelineRange())) {
                        chosenTrackIdx = candIdx;
                        break;
                    }
                }
            }

            if (!chosenTrackIdx.has_value()) {
                if (!options.createNewTracksIfOccupied) {
                    return Err(ErrorCode::InvalidState,
                               "No unlocked non-overlapping track available for pasted clip");
                }
                const std::size_t newIdx =
                    appendCompatibleTrack(workingTracks, pc.trackType, trackCounter);
                // Update previously recorded indices if a Video track was inserted before Audio tracks
                for (auto& [_, existingIdx] : placedTrackByNewClipId) {
                    if (existingIdx >= newIdx) {
                        ++existingIdx;
                    }
                }
                chosenTrackIdx = newIdx;
            }

            outCreatedIds.push_back(pc.clip.id);
            placedTrackByNewClipId.emplace(pc.clip.id, *chosenTrackIdx);
            workingTracks[*chosenTrackIdx].clips.push_back(std::move(pc.clip));
            sortTrackClipsInPlace(workingTracks[*chosenTrackIdx]);
        }
    }

    // Re-attach internal transitions whose endpoints were both copied onto the same destination track
    std::uint64_t transCounter = 0;
    for (const Transition& origTr : bundle.internalTransitions) {
        ClipId newFrom;
        ClipId newTo;
        std::optional<std::size_t> fromTrack;
        std::optional<std::size_t> toTrack;

        if (!origTr.fromClipId.empty()) {
            const auto it = oldToNewClipId.find(origTr.fromClipId);
            if (it == oldToNewClipId.end()) {
                continue;
            }
            newFrom = it->second;
            fromTrack = placedTrackByNewClipId[it->second];
        }
        if (!origTr.toClipId.empty()) {
            const auto it = oldToNewClipId.find(origTr.toClipId);
            if (it == oldToNewClipId.end()) {
                continue;
            }
            newTo = it->second;
            toTrack = placedTrackByNewClipId[it->second];
        }

        if (!fromTrack.has_value() && !toTrack.has_value()) {
            continue;
        }
        if (fromTrack.has_value() && toTrack.has_value() && *fromTrack != *toTrack) {
            continue;
        }
        const std::size_t targetTrackIdx = fromTrack.has_value() ? *fromTrack : *toTrack;
        Transition clonedTr = origTr;
        ++transCounter;
        clonedTr.id = TransitionId{"tr_paste_" + std::to_string(idCounter) + "_" +
                                   std::to_string(transCounter)};
        clonedTr.fromClipId = std::move(newFrom);
        clonedTr.toClipId = std::move(newTo);
        workingTracks[targetTrackIdx].transitions.push_back(std::move(clonedTr));
    }

    for (Track& tr : workingTracks) {
        sanitizeTrackTransitions(tr);
    }

    return Result<void>::ok();
}

} // namespace

Result<ClipboardClipBundle> copyClipsToClipboard(const Project& project,
                                                 const SequenceId& sequenceId,
                                                 const std::vector<ClipId>& selectedClipIds,
                                                 bool includeLinked) {
    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    const Sequence& seq = seqIt->second;

    if (selectedClipIds.empty()) {
        return Err(ErrorCode::InvalidArgument, "No clips selected to copy");
    }

    std::unordered_set<ClipId> targetSet;
    for (const ClipId& cid : selectedClipIds) {
        const auto resolved = resolveTargetClips(seq, cid, includeLinked);
        if (!resolved) {
            return Err(resolved.error().code, resolved.error().message);
        }
        for (const ClipLocation& loc : resolved.value()) {
            targetSet.insert(loc.clipId);
        }
    }

    if (targetSet.empty()) {
        return Err(ErrorCode::InvalidArgument, "No valid clips resolved for clipboard copy");
    }

    std::optional<RationalTime> minStart;
    std::optional<RationalTime> maxEnd;

    // Compute per-TrackType relative track ordering among tracks that contribute copied clips
    std::unordered_map<TrackType, std::size_t> nextRelativeOrderByType;
    std::unordered_map<std::size_t, std::size_t> trackIndexToRelativeOrder;

    for (std::size_t tIdx = 0; tIdx < seq.tracks.size(); ++tIdx) {
        const Track& track = seq.tracks[tIdx];
        bool trackHasCopiedClip = false;
        for (const Clip& c : track.clips) {
            if (targetSet.contains(c.id)) {
                trackHasCopiedClip = true;
                const RationalTime cs = c.timelineStart.rescaledTo(seq.frameRate);
                const RationalTime ce = c.timelineRange().end().rescaledTo(seq.frameRate);
                if (!minStart.has_value() || cs < *minStart) minStart = cs;
                if (!maxEnd.has_value() || ce > *maxEnd) maxEnd = ce;
            }
        }
        if (trackHasCopiedClip) {
            const std::size_t relOrd = nextRelativeOrderByType[track.type]++;
            trackIndexToRelativeOrder.emplace(tIdx, relOrd);
        }
    }

    ClipboardClipBundle bundle;
    bundle.sourceFrameRate = seq.frameRate;
    bundle.anchorStart = minStart.value_or(RationalTime{0, seq.frameRate});
    bundle.totalSpanDuration =
        (maxEnd.has_value() && minStart.has_value() && *maxEnd > *minStart)
            ? (*maxEnd - *minStart).rescaledTo(seq.frameRate)
            : RationalTime{1, seq.frameRate};

    for (std::size_t tIdx = 0; tIdx < seq.tracks.size(); ++tIdx) {
        const Track& track = seq.tracks[tIdx];
        for (const Clip& c : track.clips) {
            if (!targetSet.contains(c.id)) {
                continue;
            }
            ClipboardClipEntry entry;
            entry.clip = c;
            entry.trackType = track.type;
            entry.sourceTrackIndex = tIdx;
            entry.relativeTrackOrder = trackIndexToRelativeOrder[tIdx];
            entry.relativeStartOffset =
                (c.timelineStart.rescaledTo(seq.frameRate) - bundle.anchorStart)
                    .rescaledTo(seq.frameRate);
            bundle.entries.push_back(std::move(entry));
        }

        for (const Transition& tr : track.transitions) {
            const bool fromOk = tr.fromClipId.empty() || targetSet.contains(tr.fromClipId);
            const bool toOk = tr.toClipId.empty() || targetSet.contains(tr.toClipId);
            const bool anyEndpoint = !tr.fromClipId.empty() || !tr.toClipId.empty();
            if (anyEndpoint && fromOk && toOk) {
                bundle.internalTransitions.push_back(tr);
            }
        }
    }

    return bundle;
}

PasteClipsCommand::PasteClipsCommand(SequenceId sequenceId,
                                     ClipboardClipBundle bundle,
                                     RationalTime pasteTimelineStart,
                                     PasteClipsOptions options,
                                     std::vector<ClipId>* outPastedClipIds)
    : sequenceId_(std::move(sequenceId)),
      bundle_(std::move(bundle)),
      pasteTimelineStart_(pasteTimelineStart),
      options_(std::move(options)),
      outPastedClipIds_(outPastedClipIds) {}

Result<void> PasteClipsCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    if (!builtOnce_) {
        previousTracks_ = seq.tracks;
        std::vector<Track> working = seq.tracks;
        std::vector<ClipId> created;
        const auto res = instantiateBundleIntoTracks(project,
                                                     seq,
                                                     bundle_,
                                                     pasteTimelineStart_,
                                                     /*tryExactSourceTracksFirst=*/false,
                                                     options_,
                                                     working,
                                                     created);
        if (!res) {
            return res;
        }
        nextTracks_ = std::move(working);
        pastedClipIds_ = std::move(created);
        builtOnce_ = true;
    }

    seq.tracks = nextTracks_;
    if (outPastedClipIds_ != nullptr) {
        *outPastedClipIds_ = pastedClipIds_;
    }
    return Result<void>::ok();
}

Result<void> PasteClipsCommand::undo(Project& project) {
    if (!builtOnce_) {
        return Err(ErrorCode::InvalidState, "Cannot undo PasteClipsCommand before execute()");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    seqIt->second.tracks = previousTracks_;
    return Result<void>::ok();
}

std::string PasteClipsCommand::description() const {
    return "Paste Clips";
}

DuplicateClipsCommand::DuplicateClipsCommand(SequenceId sequenceId,
                                             std::vector<ClipId> selectedClipIds,
                                             bool includeLinked,
                                             std::vector<ClipId>* outDuplicatedClipIds)
    : sequenceId_(std::move(sequenceId)),
      selectedClipIds_(std::move(selectedClipIds)),
      includeLinked_(includeLinked),
      outDuplicatedClipIds_(outDuplicatedClipIds) {}

Result<void> DuplicateClipsCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    if (!builtOnce_) {
        const auto bundleRes =
            copyClipsToClipboard(project, sequenceId_, selectedClipIds_, includeLinked_);
        if (!bundleRes) {
            return Err(bundleRes.error().code, bundleRes.error().message);
        }
        const ClipboardClipBundle& bundle = bundleRes.value();
        const RationalTime dupStart =
            (bundle.anchorStart + bundle.totalSpanDuration).rescaledTo(seq.frameRate);

        previousTracks_ = seq.tracks;
        std::vector<Track> working = seq.tracks;
        std::vector<ClipId> created;
        PasteClipsOptions opts;
        opts.createNewTracksIfOccupied = true;

        const auto res = instantiateBundleIntoTracks(project,
                                                     seq,
                                                     bundle,
                                                     dupStart,
                                                     /*tryExactSourceTracksFirst=*/true,
                                                     opts,
                                                     working,
                                                     created);
        if (!res) {
            return res;
        }
        nextTracks_ = std::move(working);
        duplicatedClipIds_ = std::move(created);
        builtOnce_ = true;
    }

    seq.tracks = nextTracks_;
    if (outDuplicatedClipIds_ != nullptr) {
        *outDuplicatedClipIds_ = duplicatedClipIds_;
    }
    return Result<void>::ok();
}

Result<void> DuplicateClipsCommand::undo(Project& project) {
    if (!builtOnce_) {
        return Err(ErrorCode::InvalidState, "Cannot undo DuplicateClipsCommand before execute()");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    seqIt->second.tracks = previousTracks_;
    return Result<void>::ok();
}

std::string DuplicateClipsCommand::description() const {
    return "Duplicate Clips";
}

GroupClipsCommand::GroupClipsCommand(SequenceId sequenceId,
                                     std::vector<ClipId> clipIds,
                                     bool expandExistingLinks,
                                     LinkGroupId* outGroupId)
    : sequenceId_(std::move(sequenceId)),
      requestedClipIds_(std::move(clipIds)),
      expandExistingLinks_(expandExistingLinks),
      outGroupId_(outGroupId) {}

Result<void> GroupClipsCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    if (!builtOnce_) {
        if (requestedClipIds_.empty()) {
            return Err(ErrorCode::InvalidArgument, "Grouping requires at least 2 clips");
        }

        std::vector<ClipId> expandedIds;
        std::unordered_set<ClipId> seen;
        for (const ClipId& cid : requestedClipIds_) {
            const auto resolved = resolveTargetClips(seq, cid, expandExistingLinks_);
            if (!resolved) {
                return Err(resolved.error().code, resolved.error().message);
            }
            for (const ClipLocation& loc : resolved.value()) {
                if (seq.tracks[loc.trackIndex].locked) {
                    return Err(ErrorCode::InvalidState,
                               "Cannot group clip on locked track '" + loc.trackId.value() + "'");
                }
                if (seen.insert(loc.clipId).second) {
                    expandedIds.push_back(loc.clipId);
                    savedLinks_.push_back(SavedClipLink{
                        loc.clipId,
                        seq.tracks[loc.trackIndex].clips[loc.clipIndex].linkGroupId,
                    });
                }
            }
        }

        if (expandedIds.size() < 2) {
            return Err(ErrorCode::InvalidArgument,
                       "Group Clips requires at least 2 distinct clips");
        }

        std::uint64_t counter = 0;
        assignedGroupId_ = makeUniqueGroupId(seq, {}, "grp_merged", counter);
        builtOnce_ = true;
    }

    std::vector<ClipId> idsToLink;
    idsToLink.reserve(savedLinks_.size());
    for (const SavedClipLink& item : savedLinks_) {
        idsToLink.push_back(item.clipId);
    }

    if (const auto res = linkClips(seq, idsToLink, assignedGroupId_); !res) {
        return res;
    }
    if (outGroupId_ != nullptr) {
        *outGroupId_ = assignedGroupId_;
    }
    return Result<void>::ok();
}

Result<void> GroupClipsCommand::undo(Project& project) {
    if (!builtOnce_) {
        return Err(ErrorCode::InvalidState, "Cannot undo GroupClipsCommand before execute()");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    for (const SavedClipLink& saved : savedLinks_) {
        const auto loc = findClipInSequence(seq, saved.clipId);
        if (!loc.has_value()) {
            return Err(ErrorCode::NotFound,
                       "Clip '" + saved.clipId.value() + "' missing during GroupClips undo");
        }
        seq.tracks[loc->trackIndex].clips[loc->clipIndex].linkGroupId = saved.previousGroup;
    }
    return Result<void>::ok();
}

std::string GroupClipsCommand::description() const {
    return "Group Clips";
}

UngroupClipsCommand::UngroupClipsCommand(SequenceId sequenceId,
                                         std::vector<ClipId> clipIds,
                                         bool ungroupEntireGroup)
    : sequenceId_(std::move(sequenceId)),
      requestedClipIds_(std::move(clipIds)),
      ungroupEntireGroup_(ungroupEntireGroup) {}

Result<void> UngroupClipsCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    if (!builtOnce_) {
        if (requestedClipIds_.empty()) {
            return Err(ErrorCode::InvalidArgument, "No clips specified to ungroup");
        }

        std::unordered_set<ClipId> seen;
        for (const ClipId& cid : requestedClipIds_) {
            const auto resolved = resolveTargetClips(seq, cid, ungroupEntireGroup_);
            if (!resolved) {
                return Err(resolved.error().code, resolved.error().message);
            }
            for (const ClipLocation& loc : resolved.value()) {
                if (seq.tracks[loc.trackIndex].locked) {
                    return Err(ErrorCode::InvalidState,
                               "Cannot ungroup clip on locked track '" + loc.trackId.value() + "'");
                }
                const auto& prevGrp = seq.tracks[loc.trackIndex].clips[loc.clipIndex].linkGroupId;
                if (prevGrp.has_value() && seen.insert(loc.clipId).second) {
                    savedLinks_.push_back(SavedClipLink{loc.clipId, prevGrp});
                }
            }
        }

        if (savedLinks_.empty()) {
            return Err(ErrorCode::InvalidState, "Selected clips are not part of any group");
        }

        // Also capture any singleton survivor in a touched group if `ungroupEntireGroup_ == false`
        if (!ungroupEntireGroup_) {
            std::unordered_set<LinkGroupId> touched;
            for (const SavedClipLink& s : savedLinks_) {
                if (s.previousGroup.has_value()) {
                    touched.insert(*s.previousGroup);
                }
            }
            for (const LinkGroupId& gid : touched) {
                for (const ClipLocation& m : findClipsInLinkGroup(seq, gid)) {
                    if (seen.insert(m.clipId).second) {
                        savedLinks_.push_back(SavedClipLink{
                            m.clipId,
                            seq.tracks[m.trackIndex].clips[m.clipIndex].linkGroupId,
                        });
                    }
                }
            }
        }
        builtOnce_ = true;
    }

    std::vector<ClipId> targetIds;
    targetIds.reserve(requestedClipIds_.size());
    if (ungroupEntireGroup_) {
        for (const SavedClipLink& s : savedLinks_) {
            targetIds.push_back(s.clipId);
        }
    } else {
        targetIds = requestedClipIds_;
    }

    return unlinkClips(seq, targetIds);
}

Result<void> UngroupClipsCommand::undo(Project& project) {
    if (!builtOnce_) {
        return Err(ErrorCode::InvalidState, "Cannot undo UngroupClipsCommand before execute()");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    Sequence& seq = seqIt->second;

    for (const SavedClipLink& saved : savedLinks_) {
        const auto loc = findClipInSequence(seq, saved.clipId);
        if (!loc.has_value()) {
            return Err(ErrorCode::NotFound,
                       "Clip '" + saved.clipId.value() + "' missing during UngroupClips undo");
        }
        seq.tracks[loc->trackIndex].clips[loc->clipIndex].linkGroupId = saved.previousGroup;
    }
    return Result<void>::ok();
}

std::string UngroupClipsCommand::description() const {
    return "Ungroup Clips";
}

} // namespace cutpro::core
