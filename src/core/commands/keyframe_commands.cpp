#include <cutpro/core/commands/keyframe_commands.h>

#include <utility>

namespace cutpro::core {

namespace {

struct LocatedClip {
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] LocatedClip locateMutableClip(Sequence& seq, const ClipId& clipId) noexcept {
    for (Track& track : seq.tracks) {
        for (Clip& clip : track.clips) {
            if (clip.id == clipId) {
                return LocatedClip{&track, &clip};
            }
        }
    }
    return {};
}

} // namespace

EditClipKeyframesCommand::EditClipKeyframesCommand(SequenceId sequenceId,
                                                   ClipId clipId,
                                                   Clip updatedClip,
                                                   std::string mergeKey,
                                                   std::string description)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      updatedClip_(std::move(updatedClip)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(description)) {}

Result<void> EditClipKeyframesCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found for EditClipKeyframesCommand");
    }

    const LocatedClip loc = locateMutableClip(seqIt->second, clipId_);
    if (loc.clip == nullptr || loc.track == nullptr) {
        return Err(ErrorCode::NotFound, "Clip not found for EditClipKeyframesCommand");
    }
    if (loc.track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot edit keyframes on locked track '" + loc.track->name + "'");
    }

    if (!previousClip_.has_value()) {
        previousClip_ = *loc.clip;
    }

    updatedClip_.id = loc.clip->id;
    updatedClip_.timelineStart = loc.clip->timelineStart;
    updatedClip_.duration = loc.clip->duration;
    updatedClip_.sourceIn = loc.clip->sourceIn;
    *loc.clip = updatedClip_;
    return Result<void>::ok();
}

Result<void> EditClipKeyframesCommand::undo(Project& project) {
    if (!previousClip_.has_value()) {
        return Err(ErrorCode::InvalidState, "EditClipKeyframesCommand has no prior snapshot");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence missing during EditClipKeyframesCommand undo");
    }

    const LocatedClip loc = locateMutableClip(seqIt->second, clipId_);
    if (loc.clip == nullptr) {
        return Err(ErrorCode::NotFound, "Clip missing during EditClipKeyframesCommand undo");
    }
    *loc.clip = *previousClip_;
    return Result<void>::ok();
}

std::string EditClipKeyframesCommand::description() const {
    return description_;
}

bool EditClipKeyframesCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const EditClipKeyframesCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_) {
        return false;
    }
    updatedClip_ = other->updatedClip_;
    return true;
}

} // namespace cutpro::core
