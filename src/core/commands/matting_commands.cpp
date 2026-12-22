#include <cutpro/core/commands/matting_commands.h>

#include <variant>

namespace cutpro::core {

namespace {

[[nodiscard]] Clip* locateClipMut(Project& project,
                                  const SequenceId& seqId,
                                  const ClipId& clipId,
                                  Track** outTrack = nullptr) noexcept {
    const auto seqIt = project.sequences.find(seqId);
    if (seqIt == project.sequences.end()) {
        return nullptr;
    }
    for (Track& tr : seqIt->second.tracks) {
        for (Clip& c : tr.clips) {
            if (c.id == clipId) {
                if (outTrack != nullptr) {
                    *outTrack = &tr;
                }
                return &c;
            }
        }
    }
    return nullptr;
}

} // namespace

SetBackgroundRemovalCommand::SetBackgroundRemovalCommand(SequenceId sequenceId,
                                                         ClipId clipId,
                                                         BackgroundRemovalSettings settings,
                                                         std::string mergeKey,
                                                         std::string description)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      updated_(std::move(settings)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(description)) {}

Result<void> SetBackgroundRemovalCommand::execute(Project& project) {
    Track* track = nullptr;
    Clip* clip = locateClipMut(project, sequenceId_, clipId_, &track);
    if (clip == nullptr || track == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Clip '" + clipId_.value() + "' not found for SetBackgroundRemovalCommand");
    }
    if (track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot modify Background Removal on locked track '" + track->id.value() + "'");
    }
    if (!std::holds_alternative<MediaClipSource>(clip->source) ||
        track->type == TrackType::Audio) {
        return Err(ErrorCode::InvalidArgument,
                   "Background Removal requires a video MediaClipSource clip");
    }

    if (!previous_.has_value()) {
        previous_ = clip->backgroundRemoval;
    }
    clip->backgroundRemoval = updated_;
    return Result<void>::ok();
}

Result<void> SetBackgroundRemovalCommand::undo(Project& project) {
    if (!previous_.has_value()) {
        return Err(ErrorCode::InvalidState, "SetBackgroundRemovalCommand was not executed");
    }
    Clip* clip = locateClipMut(project, sequenceId_, clipId_);
    if (clip == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Clip '" + clipId_.value() + "' missing during SetBackgroundRemovalCommand undo");
    }
    clip->backgroundRemoval = *previous_;
    return Result<void>::ok();
}

std::string SetBackgroundRemovalCommand::description() const {
    return description_;
}

bool SetBackgroundRemovalCommand::tryMergeWith(const ICommand& next) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* incoming = dynamic_cast<const SetBackgroundRemovalCommand*>(&next);
    if (incoming == nullptr || incoming->mergeKey_ != mergeKey_ ||
        incoming->sequenceId_ != sequenceId_ || incoming->clipId_ != clipId_) {
        return false;
    }
    updated_ = incoming->updated_;
    return true;
}

} // namespace cutpro::core
