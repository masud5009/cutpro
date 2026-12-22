#include <cutpro/core/commands/timeline_commands.h>

#include <cutpro/core/timeline/transition_handle_validator.h>

#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] Sequence* requireSequence(Project& project, const SequenceId& seqId) {
    const auto it = project.sequences.find(seqId);
    return it != project.sequences.end() ? &(it->second) : nullptr;
}

[[nodiscard]] std::vector<TrackStateDelta> computeModifiedTrackDeltas(
    const std::vector<Track>& beforeTracks,
    const std::vector<Track>& afterTracks) {
    std::vector<TrackStateDelta> deltas;
    const std::size_t count = std::min(beforeTracks.size(), afterTracks.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (beforeTracks[i] != afterTracks[i]) {
            deltas.push_back(TrackStateDelta{i, beforeTracks[i], afterTracks[i]});
        }
    }
    return deltas;
}

[[nodiscard]] Result<void> applyAfterDeltas(Project& project,
                                            const SequenceId& seqId,
                                            const std::vector<TrackStateDelta>& deltas) {
    Sequence* seq = requireSequence(project, seqId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + seqId.value() + "' missing during redo");
    }
    for (const TrackStateDelta& d : deltas) {
        if (d.trackIndex >= seq->tracks.size()) {
            return Err(ErrorCode::InvalidState, "Track index out of bounds during redo");
        }
        seq->tracks[d.trackIndex] = d.after;
    }
    return Result<void>::ok();
}

[[nodiscard]] Result<void> applyBeforeDeltas(Project& project,
                                             const SequenceId& seqId,
                                             const std::vector<TrackStateDelta>& deltas) {
    Sequence* seq = requireSequence(project, seqId);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + seqId.value() + "' missing during undo");
    }
    for (const TrackStateDelta& d : deltas) {
        if (d.trackIndex >= seq->tracks.size()) {
            return Err(ErrorCode::InvalidState, "Track index out of bounds during undo");
        }
        seq->tracks[d.trackIndex] = d.before;
    }
    return Result<void>::ok();
}

} // namespace

// ---- InsertClipCommand ----

InsertClipCommand::InsertClipCommand(SequenceId sequenceId,
                                     TrackId trackId,
                                     Clip clip,
                                     InsertClipOptions options)
    : sequenceId_(std::move(sequenceId)),
      trackId_(std::move(trackId)),
      clip_(std::move(clip)),
      options_(options) {}

Result<void> InsertClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = insertClip(project, sequenceId_, trackId_, clip_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return res;
    }
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> InsertClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string InsertClipCommand::description() const {
    return "Insert Clip: " + clip_.name;
}

// ---- OverwriteClipCommand ----

OverwriteClipCommand::OverwriteClipCommand(SequenceId sequenceId, TrackId trackId, Clip clip)
    : sequenceId_(std::move(sequenceId)),
      trackId_(std::move(trackId)),
      clip_(std::move(clip)) {}

Result<void> OverwriteClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = overwriteClip(project, sequenceId_, trackId_, clip_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return res;
    }
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> OverwriteClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string OverwriteClipCommand::description() const {
    return "Overwrite Clip: " + clip_.name;
}

// ---- MoveClipCommand ----

MoveClipCommand::MoveClipCommand(SequenceId sequenceId,
                                 ClipId clipId,
                                 TrackId targetTrackId,
                                 RationalTime newTimelineStart,
                                 MoveClipOptions options)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      targetTrackId_(std::move(targetTrackId)),
      newTimelineStart_(newTimelineStart),
      options_(options) {}

Result<void> MoveClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res =
        moveClip(project, sequenceId_, clipId_, targetTrackId_, newTimelineStart_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return res;
    }
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> MoveClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string MoveClipCommand::description() const {
    return "Move Clip: " + clipId_.value();
}

// ---- SplitClipCommand ----

SplitClipCommand::SplitClipCommand(SequenceId sequenceId,
                                   ClipId clipId,
                                   RationalTime splitTimelineTime,
                                   SplitClipOptions options)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      splitTimelineTime_(splitTimelineTime),
      options_(std::move(options)) {}

Result<void> SplitClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = splitClip(project, sequenceId_, clipId_, splitTimelineTime_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }
    createdRightClipIds_ = res.value().createdRightClipIds;
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SplitClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string SplitClipCommand::description() const {
    return "Split Clip: " + clipId_.value();
}

// ---- TrimClipCommand ----

TrimClipCommand::TrimClipCommand(SequenceId sequenceId,
                                 ClipId clipId,
                                 TrimEdge edge,
                                 RationalTime requestedDelta,
                                 TrimClipOptions options,
                                 std::string mergeKey,
                                 RationalTime* outAppliedDelta)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      edge_(edge),
      requestedDelta_(requestedDelta),
      options_(options),
      mergeKey_(std::move(mergeKey)),
      outAppliedDelta_(outAppliedDelta) {}

Result<void> TrimClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = trimClip(project, sequenceId_, clipId_, edge_, requestedDelta_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }
    appliedDelta_ = res.value();
    if (outAppliedDelta_ != nullptr) {
        *outAppliedDelta_ = appliedDelta_;
        outAppliedDelta_ = nullptr;
    }
    deltas_.clear();
    deltas_.reserve(beforeTracks.size());
    for (std::size_t i = 0; i < beforeTracks.size(); ++i) {
        deltas_.push_back(TrackStateDelta{i, beforeTracks[i], seq->tracks[i]});
    }
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> TrimClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string TrimClipCommand::description() const {
    return std::string(edge_ == TrimEdge::In ? "Trim In: " : "Trim Out: ") + clipId_.value();
}

bool TrimClipCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const TrimClipCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->edge_ != edge_ || other->mergeKey_ != mergeKey_ ||
        other->deltas_.size() != deltas_.size()) {
        return false;
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        if (deltas_[i].trackIndex != other->deltas_[i].trackIndex) {
            return false;
        }
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        deltas_[i].after = other->deltas_[i].after;
    }
    appliedDelta_ = (appliedDelta_ + other->appliedDelta_).rescaledTo(appliedDelta_.rate());
    return true;
}

// ---- DeleteClipCommand ----

DeleteClipCommand::DeleteClipCommand(SequenceId sequenceId,
                                     ClipId clipId,
                                     DeleteClipOptions options)
    : sequenceId_(std::move(sequenceId)), clipId_(std::move(clipId)), options_(options) {}

Result<void> DeleteClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = deleteClip(project, sequenceId_, clipId_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return res;
    }
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> DeleteClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string DeleteClipCommand::description() const {
    return "Delete Clip: " + clipId_.value();
}

SetTransitionCommand::SetTransitionCommand(SequenceId sequenceId,
                                           TrackId trackId,
                                           Transition transition,
                                           std::string mergeKey)
    : sequenceId_(std::move(sequenceId)),
      trackId_(std::move(trackId)),
      transition_(std::move(transition)),
      mergeKey_(std::move(mergeKey)) {}

Result<void> SetTransitionCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }

    Track* targetTrack = nullptr;
    for (Track& t : seq->tracks) {
        if (t.id == trackId_) {
            targetTrack = &t;
            break;
        }
    }
    if (targetTrack == nullptr) {
        return Err(ErrorCode::NotFound, "Track '" + trackId_.value() + "' not found");
    }
    if (targetTrack->locked) {
        return Err(ErrorCode::InvalidState, "Cannot edit transition on locked track");
    }
    if (transition_.id.empty()) {
        return Err(ErrorCode::InvalidArgument, "TransitionId cannot be empty");
    }

    const std::vector<Track> beforeTracks = seq->tracks;
    sanitizeTrackTransitions(*targetTrack);

    const auto val =
        TransitionHandleValidator::validate(*targetTrack, project.assets, transition_, seq->frameRate);
    if (!val.valid) {
        seq->tracks = beforeTracks;
        return Err(ErrorCode::InvalidArgument, val.reason);
    }

    Transition normalized = transition_;
    normalized.duration = val.clampedDuration;

    // Replace existing transition with matching ID OR occupying the same cut/edge
    std::erase_if(targetTrack->transitions, [&](const Transition& existing) {
        if (existing.id == normalized.id) {
            return true;
        }
        // Same exact `(fromClipId, toClipId)` edge/cut
        if (existing.fromClipId == normalized.fromClipId &&
            existing.toClipId == normalized.toClipId) {
            return true;
        }
        // Cross-clip transition replaces single-clip Out on `fromClip` or single-clip In on `toClip`
        if (!normalized.fromClipId.empty() && !normalized.toClipId.empty()) {
            if (existing.fromClipId == normalized.fromClipId && existing.toClipId.empty()) {
                return true;
            }
            if (existing.fromClipId.empty() && existing.toClipId == normalized.toClipId) {
                return true;
            }
        }
        return false;
    });

    targetTrack->transitions.push_back(std::move(normalized));
    sanitizeTrackTransitions(*targetTrack);

    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SetTransitionCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string SetTransitionCommand::description() const {
    return "Set Transition: " + transition_.shaderId;
}

bool SetTransitionCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetTransitionCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->trackId_ != trackId_ ||
        other->mergeKey_ != mergeKey_ || other->deltas_.size() != deltas_.size()) {
        return false;
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        if (deltas_[i].trackIndex != other->deltas_[i].trackIndex) {
            return false;
        }
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        deltas_[i].after = other->deltas_[i].after;
    }
    transition_ = other->transition_;
    return true;
}

RemoveTransitionCommand::RemoveTransitionCommand(SequenceId sequenceId,
                                                 TrackId trackId,
                                                 TransitionId transitionId)
    : sequenceId_(std::move(sequenceId)),
      trackId_(std::move(trackId)),
      transitionId_(std::move(transitionId)) {}

Result<void> RemoveTransitionCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }

    Track* targetTrack = nullptr;
    for (Track& t : seq->tracks) {
        if (t.id == trackId_) {
            targetTrack = &t;
            break;
        }
    }
    if (targetTrack == nullptr) {
        return Err(ErrorCode::NotFound, "Track '" + trackId_.value() + "' not found");
    }
    if (targetTrack->locked) {
        return Err(ErrorCode::InvalidState, "Cannot remove transition on locked track");
    }

    const std::vector<Track> beforeTracks = seq->tracks;
    const auto erased = std::erase_if(targetTrack->transitions, [&](const Transition& tr) {
        return tr.id == transitionId_;
    });
    if (erased == 0) {
        return Err(ErrorCode::NotFound,
                   "Transition '" + transitionId_.value() + "' not found on track");
    }

    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> RemoveTransitionCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string RemoveTransitionCommand::description() const {
    return "Remove Transition";
}

// ---- SetClipSpeedCommand ----

SetClipSpeedCommand::SetClipSpeedCommand(SequenceId sequenceId,
                                         ClipId clipId,
                                         double newRate,
                                         SetClipSpeedOptions options,
                                         std::string mergeKey)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      newRate_(newRate),
      options_(options),
      mergeKey_(std::move(mergeKey)) {}

Result<void> SetClipSpeedCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }

    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = setClipSpeed(project, sequenceId_, clipId_, newRate_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }

    appliedDuration_ = res.value();
    // Store all tracks so `tryMergeWith` can cleanly merge multi-step slider drags even when
    // different speed steps shift different downstream/sync-locked tracks!
    deltas_.clear();
    deltas_.reserve(beforeTracks.size());
    for (std::size_t i = 0; i < beforeTracks.size(); ++i) {
        deltas_.push_back(TrackStateDelta{i, beforeTracks[i], seq->tracks[i]});
    }
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SetClipSpeedCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string SetClipSpeedCommand::description() const {
    return "Set Clip Speed";
}

bool SetClipSpeedCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetClipSpeedCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_ || other->deltas_.size() != deltas_.size()) {
        return false;
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        if (deltas_[i].trackIndex != other->deltas_[i].trackIndex) {
            return false;
        }
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        deltas_[i].after = other->deltas_[i].after;
    }
    newRate_ = other->newRate_;
    options_ = other->options_;
    appliedDuration_ = other->appliedDuration_;
    return true;
}

// ---- SetTimeRemapRampCommand ----

SetTimeRemapRampCommand::SetTimeRemapRampCommand(SequenceId sequenceId,
                                                 ClipId clipId,
                                                 TimeRemap desiredRemap,
                                                 SetTimeRemapOptions options,
                                                 std::string mergeKey,
                                                 RationalTime* outAppliedDuration)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      desiredRemap_(std::move(desiredRemap)),
      options_(options),
      mergeKey_(std::move(mergeKey)),
      outAppliedDuration_(outAppliedDuration) {}

Result<void> SetTimeRemapRampCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }

    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = setClipTimeRemap(project, sequenceId_, clipId_, desiredRemap_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }

    appliedDuration_ = res.value();
    if (outAppliedDuration_ != nullptr) {
        *outAppliedDuration_ = appliedDuration_;
        outAppliedDuration_ = nullptr;
    }

    deltas_.clear();
    deltas_.reserve(beforeTracks.size());
    for (std::size_t i = 0; i < beforeTracks.size(); ++i) {
        deltas_.push_back(TrackStateDelta{i, beforeTracks[i], seq->tracks[i]});
    }
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SetTimeRemapRampCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string SetTimeRemapRampCommand::description() const {
    return (desiredRemap_.mode == TimeRemapMode::SpeedRampCurve) ? "Edit Speed Ramp"
                                                                 : "Reset Speed Ramp";
}

bool SetTimeRemapRampCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetTimeRemapRampCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_ || other->deltas_.size() != deltas_.size()) {
        return false;
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        if (deltas_[i].trackIndex != other->deltas_[i].trackIndex) {
            return false;
        }
    }
    for (std::size_t i = 0; i < deltas_.size(); ++i) {
        deltas_[i].after = other->deltas_[i].after;
    }
    desiredRemap_ = other->desiredRemap_;
    options_ = other->options_;
    appliedDuration_ = other->appliedDuration_;
    return true;
}

// ---- SetClipReverseCommand ----

SetClipReverseCommand::SetClipReverseCommand(SequenceId sequenceId,
                                             ClipId clipId,
                                             bool reverse,
                                             SetClipReverseOptions options)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      reverse_(reverse),
      options_(options) {}

Result<void> SetClipReverseCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }

    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = setClipReverse(project, sequenceId_, clipId_, reverse_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return res;
    }
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SetClipReverseCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string SetClipReverseCommand::description() const {
    return reverse_ ? "Reverse Clip" : "Unreverse Clip";
}

// ---- InsertFreezeFrameCommand ----

InsertFreezeFrameCommand::InsertFreezeFrameCommand(SequenceId sequenceId,
                                                   ClipId clipId,
                                                   RationalTime playheadTimelineTime,
                                                   RationalTime holdDuration,
                                                   InsertFreezeFrameOptions options)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      playheadTimelineTime_(playheadTimelineTime),
      holdDuration_(holdDuration),
      options_(std::move(options)) {}

Result<void> InsertFreezeFrameCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfterDeltas(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSequence(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }

    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = insertFreezeFrame(
        project, sequenceId_, clipId_, playheadTimelineTime_, holdDuration_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }

    createdFreezeClipId_ = res->createdFreezeClipId;
    frozenSourceTime_ = res->frozenSourceTime;
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> InsertFreezeFrameCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string InsertFreezeFrameCommand::description() const {
    return "Insert Freeze Frame";
}

} // namespace cutpro::core
