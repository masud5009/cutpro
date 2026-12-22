#include <cutpro/core/commands/timeline_commands.h>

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
                                 TrimClipOptions options)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      edge_(edge),
      requestedDelta_(requestedDelta),
      options_(options) {}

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
    deltas_ = computeModifiedTrackDeltas(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> TrimClipCommand::undo(Project& project) {
    return applyBeforeDeltas(project, sequenceId_, deltas_);
}

std::string TrimClipCommand::description() const {
    return std::string(edge_ == TrimEdge::In ? "Trim In: " : "Trim Out: ") + clipId_.value();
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

} // namespace cutpro::core
