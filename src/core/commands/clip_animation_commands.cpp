#include <cutpro/core/commands/clip_animation_commands.h>

#include <cutpro/core/model/keyframe_ops.h>

#include <utility>
#include <variant>

namespace cutpro::core {

namespace {

[[nodiscard]] Result<Clip*> findUnlockedClipMut(Project& project,
                                                const SequenceId& seqId,
                                                const ClipId& clipId) {
    const auto seqIt = project.sequences.find(seqId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found: " + seqId.value());
    }
    for (Track& tr : seqIt->second.tracks) {
        for (Clip& c : tr.clips) {
            if (c.id == clipId) {
                if (tr.locked) {
                    return Err(ErrorCode::InvalidState, "Track is locked: " + tr.name);
                }
                return &c;
            }
        }
    }
    return Err(ErrorCode::NotFound, "Clip not found: " + clipId.value());
}

void syncLegacyTextAnimationFieldsIfApplicable(ClipSource& src,
                                               const ClipAnimationSettings& anim) {
    auto* txt = std::get_if<TextClipSource>(&src);
    if (txt == nullptr) {
        return;
    }
    const auto inRaw = static_cast<int>(anim.inAnimation.type);
    txt->inAnimation.type = (inRaw >= 0 && inRaw <= 7)
                                ? static_cast<TextInOutAnimationType>(inRaw)
                                : TextInOutAnimationType::None;
    txt->inAnimation.duration = anim.inAnimation.duration;

    const auto outRaw = static_cast<int>(anim.outAnimation.type);
    txt->outAnimation.type = (outRaw >= 0 && outRaw <= 7)
                                 ? static_cast<TextInOutAnimationType>(outRaw)
                                 : TextInOutAnimationType::None;
    txt->outAnimation.duration = anim.outAnimation.duration;

    const auto comboRaw = static_cast<int>(anim.comboAnimation.type);
    txt->loopAnimation.type = (comboRaw >= 0 && comboRaw <= 3)
                                  ? static_cast<TextLoopAnimationType>(comboRaw)
                                  : TextLoopAnimationType::None;
    txt->loopAnimation.cycleDuration = anim.comboAnimation.cycleDuration;
}

} // namespace

// ============================================================================
// SetClipAnimationCommand
// ============================================================================

SetClipAnimationCommand::SetClipAnimationCommand(SequenceId sequenceId,
                                                 ClipId clipId,
                                                 ClipAnimationSettings settings,
                                                 std::string mergeKey,
                                                 std::string desc)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      nextSettings_(std::move(settings)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(desc)) {}

Result<void> SetClipAnimationCommand::execute(Project& project) {
    auto res = findUnlockedClipMut(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value();
    if (!previousSettings_.has_value()) {
        previousSettings_ = clip.animation;
        previousSource_ = clip.source;
    }
    clip.animation = nextSettings_;
    syncLegacyTextAnimationFieldsIfApplicable(clip.source, nextSettings_);
    return {};
}

Result<void> SetClipAnimationCommand::undo(Project& project) {
    if (!previousSettings_.has_value()) {
        return Err(ErrorCode::InvalidState, "SetClipAnimationCommand was never executed");
    }
    auto res = findUnlockedClipMut(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value();
    clip.animation = *previousSettings_;
    if (previousSource_.has_value()) {
        clip.source = *previousSource_;
    }
    return {};
}

std::string SetClipAnimationCommand::description() const {
    return description_;
}

bool SetClipAnimationCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetClipAnimationCommand*>(&incoming);
    if (other == nullptr) {
        return false;
    }
    if (other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ ||
        other->clipId_ != clipId_) {
        return false;
    }
    nextSettings_ = other->nextSettings_;
    return true;
}

// ============================================================================
// MoveMotionPathWaypointCommand
// ============================================================================

MoveMotionPathWaypointCommand::MoveMotionPathWaypointCommand(SequenceId sequenceId,
                                                             ClipId clipId,
                                                             std::size_t waypointIndex,
                                                             Vec2 newPosition,
                                                             std::string mergeKey,
                                                             std::string desc)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      waypointIndex_(waypointIndex),
      nextPosition_(newPosition),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(desc)) {}

Result<void> MoveMotionPathWaypointCommand::execute(Project& project) {
    auto res = findUnlockedClipMut(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    Clip& clip = *res.value();
    if (!previousTransform_.has_value()) {
        previousTransform_ = clip.transform;
    } else {
        clip.transform = *previousTransform_;
    }
    return moveMotionPathWaypoint(clip, waypointIndex_, nextPosition_);
}

Result<void> MoveMotionPathWaypointCommand::undo(Project& project) {
    if (!previousTransform_.has_value()) {
        return Err(ErrorCode::InvalidState, "MoveMotionPathWaypointCommand was never executed");
    }
    auto res = findUnlockedClipMut(project, sequenceId_, clipId_);
    if (!res) {
        return Err(res.error().code, res.error().message);
    }
    res.value()->transform = *previousTransform_;
    return {};
}

std::string MoveMotionPathWaypointCommand::description() const {
    return description_;
}

bool MoveMotionPathWaypointCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const MoveMotionPathWaypointCommand*>(&incoming);
    if (other == nullptr) {
        return false;
    }
    if (other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ ||
        other->clipId_ != clipId_ || other->waypointIndex_ != waypointIndex_) {
        return false;
    }
    nextPosition_ = other->nextPosition_;
    return true;
}

} // namespace cutpro::core
