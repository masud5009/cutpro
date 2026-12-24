#include <cutpro/core/commands/mask_commands.h>

#include <utility>

namespace cutpro::core {

namespace {

struct LocatedClipTrack {
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] LocatedClipTrack locateClipInSequence(Sequence& seq, const ClipId& cid) noexcept {
    for (Track& t : seq.tracks) {
        for (Clip& c : t.clips) {
            if (c.id == cid) {
                return LocatedClipTrack{&t, &c};
            }
        }
    }
    return {};
}

[[nodiscard]] std::vector<Mask>* resolveTargetMaskList(Clip& clip,
                                                       const EffectId& effectId) noexcept {
    if (effectId.empty()) {
        return &clip.masks;
    }
    for (EffectInstance& fx : clip.effects) {
        if (fx.id == effectId) {
            return &fx.masks;
        }
    }
    return nullptr;
}

} // namespace

EditClipMasksCommand::EditClipMasksCommand(SequenceId sequenceId,
                                           ClipId clipId,
                                           std::vector<Mask> updatedMasks,
                                           std::string mergeKey,
                                           std::string customDescription,
                                           EffectId targetEffectId,
                                           std::optional<ClipId> attachedClipId,
                                           std::optional<Transform2D> updatedAttachedTransform)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      targetEffectId_(std::move(targetEffectId)),
      afterMasks_(std::move(updatedMasks)),
      attachedClipId_(std::move(attachedClipId)),
      afterAttachedTransform_(std::move(updatedAttachedTransform)),
      mergeKey_(std::move(mergeKey)),
      description_(customDescription.empty() ? "Edit Clip Masks" : std::move(customDescription)) {}

Result<void> EditClipMasksCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' not found for EditClipMasksCommand");
    }
    Sequence& seq = seqIt->second;

    const auto primaryLoc = locateClipInSequence(seq, clipId_);
    if (primaryLoc.clip == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Clip '" + clipId_.value() + "' not found for EditClipMasksCommand");
    }
    if (primaryLoc.track != nullptr && primaryLoc.track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot edit masks on locked track '" + primaryLoc.track->name + "'");
    }

    std::vector<Mask>* dstMasks = resolveTargetMaskList(*primaryLoc.clip, targetEffectId_);
    if (dstMasks == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Effect '" + targetEffectId_.value() + "' not found on clip");
    }

    LocatedClipTrack attachedLoc{};
    if (attachedClipId_.has_value() && !attachedClipId_->empty() &&
        afterAttachedTransform_.has_value()) {
        attachedLoc = locateClipInSequence(seq, *attachedClipId_);
        if (attachedLoc.clip == nullptr) {
            return Err(ErrorCode::NotFound,
                       "Attached target clip '" + attachedClipId_->value() + "' not found");
        }
        if (attachedLoc.track != nullptr && attachedLoc.track->locked) {
            return Err(ErrorCode::InvalidState,
                       "Attached target clip track '" + attachedLoc.track->name + "' is locked");
        }
    }

    if (!capturedBefore_) {
        beforeMasks_ = *dstMasks;
        if (attachedLoc.clip != nullptr) {
            beforeAttachedTransform_ = attachedLoc.clip->transform;
        }
        capturedBefore_ = true;
    }

    *dstMasks = afterMasks_;
    if (attachedLoc.clip != nullptr && afterAttachedTransform_.has_value()) {
        attachedLoc.clip->transform = *afterAttachedTransform_;
    }
    return Result<void>::ok();
}

Result<void> EditClipMasksCommand::undo(Project& project) {
    if (!capturedBefore_) {
        return Err(ErrorCode::InvalidState, "EditClipMasksCommand was never executed");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence missing during EditClipMasksCommand undo");
    }
    Sequence& seq = seqIt->second;

    const auto primaryLoc = locateClipInSequence(seq, clipId_);
    if (primaryLoc.clip == nullptr) {
        return Err(ErrorCode::NotFound, "Clip missing during EditClipMasksCommand undo");
    }
    std::vector<Mask>* dstMasks = resolveTargetMaskList(*primaryLoc.clip, targetEffectId_);
    if (dstMasks == nullptr) {
        return Err(ErrorCode::NotFound, "Effect missing during EditClipMasksCommand undo");
    }
    *dstMasks = beforeMasks_;

    if (attachedClipId_.has_value() && beforeAttachedTransform_.has_value()) {
        const auto attachedLoc = locateClipInSequence(seq, *attachedClipId_);
        if (attachedLoc.clip != nullptr) {
            attachedLoc.clip->transform = *beforeAttachedTransform_;
        }
    }
    return Result<void>::ok();
}

std::string EditClipMasksCommand::description() const {
    return description_;
}

bool EditClipMasksCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const EditClipMasksCommand*>(&incoming);
    if (other == nullptr || other->mergeKey_ != mergeKey_ ||
        other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->targetEffectId_ != targetEffectId_ || other->attachedClipId_ != attachedClipId_) {
        return false;
    }
    afterMasks_ = other->afterMasks_;
    afterAttachedTransform_ = other->afterAttachedTransform_;
    return true;
}

} // namespace cutpro::core
