#include <cutpro/core/commands/project_commands.h>

#include <utility>

namespace cutpro::core {

AddAssetCommand::AddAssetCommand(MediaAsset asset) : asset_(std::move(asset)) {}

Result<void> AddAssetCommand::execute(Project& project) {
    if (asset_.id.empty()) {
        return Err(ErrorCode::InvalidArgument, "Cannot add MediaAsset with empty AssetId");
    }
    if (project.assets.contains(asset_.id)) {
        return Err(ErrorCode::AlreadyExists,
                   "MediaAsset '" + asset_.id.value() + "' already exists in project");
    }
    project.assets.emplace(asset_.id, asset_);
    return Result<void>::ok();
}

Result<void> AddAssetCommand::undo(Project& project) {
    const auto erased = project.assets.erase(asset_.id);
    if (erased == 0) {
        return Err(ErrorCode::NotFound,
                   "MediaAsset '" + asset_.id.value() + "' missing during undo");
    }
    return Result<void>::ok();
}

std::string AddAssetCommand::description() const {
    return "Import Asset: " + asset_.name;
}

RenameSequenceCommand::RenameSequenceCommand(SequenceId sequenceId,
                                             std::string newName,
                                             bool mergeable)
    : sequenceId_(std::move(sequenceId)), newName_(std::move(newName)), mergeable_(mergeable) {}

Result<void> RenameSequenceCommand::execute(Project& project) {
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' not found for rename");
    }
    if (newName_.empty()) {
        return Err(ErrorCode::InvalidArgument, "Sequence name cannot be empty");
    }
    previousName_ = it->second.name;
    it->second.name = newName_;
    return Result<void>::ok();
}

Result<void> RenameSequenceCommand::undo(Project& project) {
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' missing during undo");
    }
    it->second.name = previousName_;
    return Result<void>::ok();
}

std::string RenameSequenceCommand::description() const {
    return "Rename Sequence to " + newName_;
}

bool RenameSequenceCommand::tryMergeWith(const ICommand& incoming) {
    if (!mergeable_) {
        return false;
    }
    const auto* other = dynamic_cast<const RenameSequenceCommand*>(&incoming);
    if (other == nullptr || !other->mergeable_ || other->sequenceId_ != sequenceId_) {
        return false;
    }
    newName_ = other->newName_;
    return true;
}

namespace {

Clip* findMutableClipInSequence(Sequence& seq, const ClipId& clipId) noexcept {
    for (Track& track : seq.tracks) {
        for (Clip& clip : track.clips) {
            if (clip.id == clipId) {
                return &clip;
            }
        }
    }
    return nullptr;
}

Track* findMutableTrackInSequence(Sequence& seq, const TrackId& trackId) noexcept {
    for (Track& track : seq.tracks) {
        if (track.id == trackId) {
            return &track;
        }
    }
    return nullptr;
}

} // namespace

ModifyClipPropertiesCommand::ModifyClipPropertiesCommand(SequenceId sequenceId,
                                                         ClipId clipId,
                                                         Clip updatedClip,
                                                         std::string mergeKey,
                                                         std::string desc)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      updatedClip_(std::move(updatedClip)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(desc)) {}

Result<void> ModifyClipPropertiesCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found for ModifyClipPropertiesCommand");
    }
    Clip* target = findMutableClipInSequence(seqIt->second, clipId_);
    if (target == nullptr) {
        return Err(ErrorCode::NotFound, "Clip not found for ModifyClipPropertiesCommand");
    }
    if (!previousClip_.has_value()) {
        previousClip_ = *target;
    }
    // Preserve timeline placement (`timelineStart`, `duration`, `sourceIn`, `id`) in case caller
    // modified inspector properties concurrently with a prior state snapshot
    updatedClip_.id = target->id;
    updatedClip_.timelineStart = target->timelineStart;
    updatedClip_.duration = target->duration;
    updatedClip_.sourceIn = target->sourceIn;
    *target = updatedClip_;
    return Result<void>::ok();
}

Result<void> ModifyClipPropertiesCommand::undo(Project& project) {
    if (!previousClip_.has_value()) {
        return Err(ErrorCode::InvalidState, "ModifyClipPropertiesCommand has no prior snapshot");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence missing during ModifyClipPropertiesCommand undo");
    }
    Clip* target = findMutableClipInSequence(seqIt->second, clipId_);
    if (target == nullptr) {
        return Err(ErrorCode::NotFound, "Clip missing during ModifyClipPropertiesCommand undo");
    }
    *target = *previousClip_;
    return Result<void>::ok();
}

std::string ModifyClipPropertiesCommand::description() const {
    return description_;
}

bool ModifyClipPropertiesCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const ModifyClipPropertiesCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_) {
        return false;
    }
    updatedClip_ = other->updatedClip_;
    return true;
}

ModifyTrackStateCommand::ModifyTrackStateCommand(SequenceId sequenceId,
                                                 TrackId trackId,
                                                 TrackFlagsPatch patch,
                                                 std::string desc)
    : sequenceId_(std::move(sequenceId)),
      trackId_(std::move(trackId)),
      patch_(patch),
      description_(std::move(desc)) {}

Result<void> ModifyTrackStateCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found for ModifyTrackStateCommand");
    }
    Track* track = findMutableTrackInSequence(seqIt->second, trackId_);
    if (track == nullptr) {
        return Err(ErrorCode::NotFound, "Track not found for ModifyTrackStateCommand");
    }

    before_.muted = track->muted;
    before_.solo = track->solo;
    before_.locked = track->locked;
    before_.syncLock = track->syncLock;
    before_.magnetic = track->magnetic;
    before_.visible = track->visible;

    if (patch_.muted.has_value()) track->muted = *patch_.muted;
    if (patch_.solo.has_value()) track->solo = *patch_.solo;
    if (patch_.locked.has_value()) track->locked = *patch_.locked;
    if (patch_.syncLock.has_value()) track->syncLock = *patch_.syncLock;
    if (patch_.magnetic.has_value()) track->magnetic = *patch_.magnetic;
    if (patch_.visible.has_value()) track->visible = *patch_.visible;
    return Result<void>::ok();
}

Result<void> ModifyTrackStateCommand::undo(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence missing during ModifyTrackStateCommand undo");
    }
    Track* track = findMutableTrackInSequence(seqIt->second, trackId_);
    if (track == nullptr) {
        return Err(ErrorCode::NotFound, "Track missing during ModifyTrackStateCommand undo");
    }

    if (before_.muted.has_value()) track->muted = *before_.muted;
    if (before_.solo.has_value()) track->solo = *before_.solo;
    if (before_.locked.has_value()) track->locked = *before_.locked;
    if (before_.syncLock.has_value()) track->syncLock = *before_.syncLock;
    if (before_.magnetic.has_value()) track->magnetic = *before_.magnetic;
    if (before_.visible.has_value()) track->visible = *before_.visible;
    return Result<void>::ok();
}

std::string ModifyTrackStateCommand::description() const {
    return description_;
}

AddTrackCommand::AddTrackCommand(SequenceId sequenceId,
                                 Track newTrack,
                                 std::optional<std::size_t> insertIndex)
    : sequenceId_(std::move(sequenceId)),
      track_(std::move(newTrack)),
      requestedIndex_(insertIndex) {}

Result<void> AddTrackCommand::execute(Project& project) {
    if (track_.id.empty()) {
        return Err(ErrorCode::InvalidArgument, "Cannot add Track with empty TrackId");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found for AddTrackCommand");
    }
    Sequence& seq = seqIt->second;
    if (findMutableTrackInSequence(seq, track_.id) != nullptr) {
        return Err(ErrorCode::AlreadyExists,
                   "Track '" + track_.id.value() + "' already exists in sequence");
    }

    const std::size_t idx = requestedIndex_.has_value()
                                ? std::min(*requestedIndex_, seq.tracks.size())
                                : seq.tracks.size();
    seq.tracks.insert(seq.tracks.begin() + static_cast<std::ptrdiff_t>(idx), track_);
    actualInsertedIndex_ = idx;
    return Result<void>::ok();
}

Result<void> AddTrackCommand::undo(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence missing during AddTrackCommand undo");
    }
    Sequence& seq = seqIt->second;
    for (auto it = seq.tracks.begin(); it != seq.tracks.end(); ++it) {
        if (it->id == track_.id) {
            seq.tracks.erase(it);
            return Result<void>::ok();
        }
    }
    return Err(ErrorCode::NotFound, "Track missing during AddTrackCommand undo");
}

std::string AddTrackCommand::description() const {
    return "Add Track: " + track_.name;
}

} // namespace cutpro::core
