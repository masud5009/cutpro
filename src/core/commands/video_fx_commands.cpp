#include <cutpro/core/commands/video_fx_commands.h>

#include <utility>

namespace cutpro::core {

namespace {

struct ResolvedVisualClip {
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] Result<ResolvedVisualClip> resolveUnlockedVisualClip(Project& project,
                                                                   const SequenceId& seqId,
                                                                   const ClipId& clipId) {
    const auto seqIt = project.sequences.find(seqId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found: " + seqId.value());
    }
    Sequence& seq = seqIt->second;
    for (Track& tr : seq.tracks) {
        for (Clip& c : tr.clips) {
            if (c.id == clipId) {
                if (tr.locked) {
                    return Err(ErrorCode::InvalidState, "Track is locked: " + tr.name);
                }
                if (tr.type == TrackType::Audio) {
                    return Err(ErrorCode::InvalidArgument,
                               "Video FX cannot be applied to an audio-only track clip");
                }
                return ResolvedVisualClip{&tr, &c};
            }
        }
    }
    return Err(ErrorCode::NotFound, "Clip not found: " + clipId.value());
}

} // namespace

// ============================================================================
// AddVideoFxCommand
// ============================================================================

AddVideoFxCommand::AddVideoFxCommand(SequenceId sequenceId,
                                     ClipId clipId,
                                     std::string fxId,
                                     EffectId* outCreatedInstanceId)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      fxId_(std::move(fxId)),
      outCreatedInstanceId_(outCreatedInstanceId) {}

Result<void> AddVideoFxCommand::execute(Project& project) {
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value().clip;

    if (VideoFxCatalog::findEffect(fxId_) == nullptr) {
        return Err(ErrorCode::NotFound, "Unknown Video FX ID: " + fxId_);
    }

    if (!previousEffects_.has_value()) {
        previousEffects_ = clip.effects;
    } else {
        clip.effects = *previousEffects_;
    }

    auto created = VideoFxCatalog::addClipVideoFx(clip, fxId_, assignedId_);
    if (!created.has_value()) {
        return Err(ErrorCode::InvalidArgument, "Failed to add Video FX: " + fxId_);
    }
    assignedId_ = *created;
    if (outCreatedInstanceId_ != nullptr) {
        *outCreatedInstanceId_ = assignedId_;
    }
    return {};
}

Result<void> AddVideoFxCommand::undo(Project& project) {
    if (!previousEffects_.has_value()) {
        return Err(ErrorCode::InvalidState, "AddVideoFxCommand was never executed");
    }
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    res.value().clip->effects = *previousEffects_;
    return {};
}

std::string AddVideoFxCommand::description() const {
    if (const VideoFxSpec* spec = VideoFxCatalog::findEffect(fxId_)) {
        return "Add FX: " + spec->displayName;
    }
    return "Add Video FX";
}

// ============================================================================
// RemoveVideoFxCommand
// ============================================================================

RemoveVideoFxCommand::RemoveVideoFxCommand(SequenceId sequenceId,
                                           ClipId clipId,
                                           EffectId instanceId)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      instanceId_(std::move(instanceId)) {}

Result<void> RemoveVideoFxCommand::execute(Project& project) {
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value().clip;
    std::vector<EffectInstance> snapshotBefore = clip.effects;

    if (!VideoFxCatalog::removeClipVideoFx(clip, instanceId_)) {
        return Err(ErrorCode::NotFound,
                   "Video FX instance not found on clip: " + instanceId_.value());
    }
    if (!previousEffects_.has_value()) {
        previousEffects_ = std::move(snapshotBefore);
    }
    return {};
}

Result<void> RemoveVideoFxCommand::undo(Project& project) {
    if (!previousEffects_.has_value()) {
        return Err(ErrorCode::InvalidState, "RemoveVideoFxCommand was never executed");
    }
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    res.value().clip->effects = *previousEffects_;
    return {};
}

std::string RemoveVideoFxCommand::description() const {
    return "Remove Video FX";
}

// ============================================================================
// UpdateVideoFxCommand
// ============================================================================

UpdateVideoFxCommand::UpdateVideoFxCommand(SequenceId sequenceId,
                                           ClipId clipId,
                                           VideoFxInstanceSettings settings,
                                           std::string mergeKey,
                                           std::string desc)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      nextSettings_(std::move(settings)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(desc)) {}

Result<void> UpdateVideoFxCommand::execute(Project& project) {
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value().clip;
    std::vector<EffectInstance> snapshotBefore = clip.effects;

    if (!VideoFxCatalog::updateClipVideoFx(clip, nextSettings_)) {
        return Err(ErrorCode::NotFound,
                   "Video FX instance not found on clip: " + nextSettings_.instanceId.value());
    }
    if (!previousEffects_.has_value()) {
        previousEffects_ = std::move(snapshotBefore);
    }
    return {};
}

Result<void> UpdateVideoFxCommand::undo(Project& project) {
    if (!previousEffects_.has_value()) {
        return Err(ErrorCode::InvalidState, "UpdateVideoFxCommand was never executed");
    }
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    res.value().clip->effects = *previousEffects_;
    return {};
}

std::string UpdateVideoFxCommand::description() const {
    return description_;
}

bool UpdateVideoFxCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const UpdateVideoFxCommand*>(&incoming);
    if (other == nullptr) {
        return false;
    }
    if (other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ ||
        other->clipId_ != clipId_ ||
        other->nextSettings_.instanceId != nextSettings_.instanceId) {
        return false;
    }
    nextSettings_ = other->nextSettings_;
    return true;
}

// ============================================================================
// ReorderVideoFxCommand
// ============================================================================

ReorderVideoFxCommand::ReorderVideoFxCommand(SequenceId sequenceId,
                                             ClipId clipId,
                                             EffectId instanceId,
                                             std::size_t targetStackIndex)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      instanceId_(std::move(instanceId)),
      targetStackIndex_(targetStackIndex) {}

Result<void> ReorderVideoFxCommand::execute(Project& project) {
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value().clip;
    std::vector<EffectInstance> snapshotBefore = clip.effects;

    if (!VideoFxCatalog::reorderClipVideoFx(clip, instanceId_, targetStackIndex_)) {
        return Err(ErrorCode::InvalidArgument,
                   "Failed to reorder Video FX instance: " + instanceId_.value());
    }
    if (!previousEffects_.has_value()) {
        previousEffects_ = std::move(snapshotBefore);
    }
    return {};
}

Result<void> ReorderVideoFxCommand::undo(Project& project) {
    if (!previousEffects_.has_value()) {
        return Err(ErrorCode::InvalidState, "ReorderVideoFxCommand was never executed");
    }
    auto res = resolveUnlockedVisualClip(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    res.value().clip->effects = *previousEffects_;
    return {};
}

std::string ReorderVideoFxCommand::description() const {
    return "Reorder Video FX";
}

} // namespace cutpro::core
