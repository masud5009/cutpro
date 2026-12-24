#include <cutpro/core/commands/color_grade_commands.h>

#include <cutpro/core/model/project.h>

#include <utility>

namespace cutpro::core {

namespace {

struct LocatedClip {
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] LocatedClip locateClipInSequence(Project& project,
                                               const SequenceId& sequenceId,
                                               const ClipId& clipId) noexcept {
    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return {};
    }
    for (Track& tr : seqIt->second.tracks) {
        for (Clip& c : tr.clips) {
            if (c.id == clipId) {
                return LocatedClip{&tr, &c};
            }
        }
    }
    return {};
}

} // namespace

SetColorGradeCommand::SetColorGradeCommand(SequenceId sequenceId,
                                           ClipId clipId,
                                           ColorGrade newGrade,
                                           std::string mergeKey,
                                           std::string customDescription)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      newGrade_(std::move(newGrade)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(customDescription)) {}

Result<void> SetColorGradeCommand::execute(Project& project) {
    const LocatedClip loc = locateClipInSequence(project, sequenceId_, clipId_);
    if (loc.clip == nullptr || loc.track == nullptr) {
        return Err(ErrorCode::NotFound, "Target clip for SetColorGradeCommand not found");
    }
    if (loc.track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot modify ColorGrade on locked track '" + loc.track->name + "'");
    }

    if (!capturedPrevious_) {
        previousGrade_ = loc.clip->colorGrade;
        capturedPrevious_ = true;
    }
    loc.clip->colorGrade = newGrade_;
    return Result<void>::ok();
}

Result<void> SetColorGradeCommand::undo(Project& project) {
    if (!capturedPrevious_) {
        return Err(ErrorCode::InvalidState, "SetColorGradeCommand was never executed");
    }
    const LocatedClip loc = locateClipInSequence(project, sequenceId_, clipId_);
    if (loc.clip == nullptr || loc.track == nullptr) {
        return Err(ErrorCode::NotFound, "Target clip for SetColorGradeCommand undo not found");
    }
    if (loc.track->locked) {
        return Err(ErrorCode::InvalidState,
                   "Cannot undo ColorGrade on locked track '" + loc.track->name + "'");
    }

    loc.clip->colorGrade = previousGrade_;
    return Result<void>::ok();
}

std::string SetColorGradeCommand::description() const {
    return description_;
}

bool SetColorGradeCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetColorGradeCommand*>(&incoming);
    if (other == nullptr) {
        return false;
    }
    if (other->mergeKey_ != mergeKey_ || other->sequenceId_ != sequenceId_ ||
        other->clipId_ != clipId_) {
        return false;
    }
    newGrade_ = other->newGrade_;
    return true;
}

} // namespace cutpro::core
