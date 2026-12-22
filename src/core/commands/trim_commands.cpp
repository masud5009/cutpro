#include <cutpro/core/commands/trim_commands.h>

#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] Sequence* requireSeq(Project& project, const SequenceId& seqId) noexcept {
    const auto it = project.sequences.find(seqId);
    return (it != project.sequences.end()) ? &(it->second) : nullptr;
}

[[nodiscard]] std::vector<TrackStateDelta> snapshotAllTracks(
    const std::vector<Track>& beforeTracks,
    const std::vector<Track>& afterTracks) {
    std::vector<TrackStateDelta> deltas;
    const std::size_t n = std::min(beforeTracks.size(), afterTracks.size());
    deltas.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        deltas.push_back(TrackStateDelta{i, beforeTracks[i], afterTracks[i]});
    }
    return deltas;
}

[[nodiscard]] Result<void> applyAfter(Project& project,
                                      const SequenceId& seqId,
                                      const std::vector<TrackStateDelta>& deltas) {
    Sequence* seq = requireSeq(project, seqId);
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

[[nodiscard]] Result<void> applyBefore(Project& project,
                                       const SequenceId& seqId,
                                       const std::vector<TrackStateDelta>& deltas) {
    Sequence* seq = requireSeq(project, seqId);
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

[[nodiscard]] bool mergeTrackDeltas(std::vector<TrackStateDelta>& base,
                                    const std::vector<TrackStateDelta>& next) {
    if (base.size() != next.size()) {
        return false;
    }
    for (std::size_t i = 0; i < base.size(); ++i) {
        if (base[i].trackIndex != next[i].trackIndex) {
            return false;
        }
    }
    for (std::size_t i = 0; i < base.size(); ++i) {
        base[i].after = next[i].after;
    }
    return true;
}

} // namespace

// ---- RippleTrimCommand ----

RippleTrimCommand::RippleTrimCommand(SequenceId sequenceId,
                                     ClipId clipId,
                                     TrimEdge edge,
                                     RationalTime requestedDelta,
                                     RippleTrimOptions options,
                                     std::string mergeKey,
                                     TrimToolResult* outResult)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      edge_(edge),
      requestedDelta_(requestedDelta),
      options_(options),
      mergeKey_(std::move(mergeKey)),
      outResult_(outResult) {}

Result<void> RippleTrimCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfter(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSeq(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res =
        rippleTrimClip(project, sequenceId_, clipId_, edge_, requestedDelta_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }
    appliedDelta_ = res->appliedDelta;
    bounds_ = res->bounds;
    if (outResult_ != nullptr) {
        *outResult_ = *res;
        outResult_ = nullptr;
    }
    deltas_ = snapshotAllTracks(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> RippleTrimCommand::undo(Project& project) {
    return applyBefore(project, sequenceId_, deltas_);
}

std::string RippleTrimCommand::description() const {
    return std::string(edge_ == TrimEdge::In ? "Ripple Trim In: " : "Ripple Trim Out: ") +
           clipId_.value();
}

bool RippleTrimCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const RippleTrimCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->edge_ != edge_ || other->mergeKey_ != mergeKey_) {
        return false;
    }
    if (!mergeTrackDeltas(deltas_, other->deltas_)) {
        return false;
    }
    appliedDelta_ = (appliedDelta_ + other->appliedDelta_).rescaledTo(appliedDelta_.rate());
    bounds_ = other->bounds_;
    return true;
}

// ---- RollTrimCommand ----

RollTrimCommand::RollTrimCommand(SequenceId sequenceId,
                                 ClipId leftClipId,
                                 ClipId rightClipId,
                                 RationalTime requestedDelta,
                                 RollTrimOptions options,
                                 std::string mergeKey,
                                 TrimToolResult* outResult)
    : sequenceId_(std::move(sequenceId)),
      leftClipId_(std::move(leftClipId)),
      rightClipId_(std::move(rightClipId)),
      requestedDelta_(requestedDelta),
      options_(options),
      mergeKey_(std::move(mergeKey)),
      outResult_(outResult) {}

Result<void> RollTrimCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfter(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSeq(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res =
        rollTrimCut(project, sequenceId_, leftClipId_, rightClipId_, requestedDelta_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }
    appliedDelta_ = res->appliedDelta;
    bounds_ = res->bounds;
    if (outResult_ != nullptr) {
        *outResult_ = *res;
        outResult_ = nullptr;
    }
    deltas_ = snapshotAllTracks(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> RollTrimCommand::undo(Project& project) {
    return applyBefore(project, sequenceId_, deltas_);
}

std::string RollTrimCommand::description() const {
    return "Roll Trim: " + leftClipId_.value() + " | " + rightClipId_.value();
}

bool RollTrimCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const RollTrimCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ ||
        other->leftClipId_ != leftClipId_ || other->rightClipId_ != rightClipId_ ||
        other->mergeKey_ != mergeKey_) {
        return false;
    }
    if (!mergeTrackDeltas(deltas_, other->deltas_)) {
        return false;
    }
    appliedDelta_ = (appliedDelta_ + other->appliedDelta_).rescaledTo(appliedDelta_.rate());
    bounds_ = other->bounds_;
    return true;
}

// ---- SlipClipCommand ----

SlipClipCommand::SlipClipCommand(SequenceId sequenceId,
                                 ClipId clipId,
                                 RationalTime requestedDelta,
                                 SlipClipOptions options,
                                 std::string mergeKey,
                                 TrimToolResult* outResult)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      requestedDelta_(requestedDelta),
      options_(options),
      mergeKey_(std::move(mergeKey)),
      outResult_(outResult) {}

Result<void> SlipClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfter(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSeq(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = slipClip(project, sequenceId_, clipId_, requestedDelta_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }
    appliedDelta_ = res->appliedDelta;
    bounds_ = res->bounds;
    if (outResult_ != nullptr) {
        *outResult_ = *res;
        outResult_ = nullptr;
    }
    deltas_ = snapshotAllTracks(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SlipClipCommand::undo(Project& project) {
    return applyBefore(project, sequenceId_, deltas_);
}

std::string SlipClipCommand::description() const {
    return "Slip Clip: " + clipId_.value();
}

bool SlipClipCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SlipClipCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_) {
        return false;
    }
    if (!mergeTrackDeltas(deltas_, other->deltas_)) {
        return false;
    }
    appliedDelta_ = (appliedDelta_ + other->appliedDelta_).rescaledTo(appliedDelta_.rate());
    bounds_ = other->bounds_;
    return true;
}

// ---- SlideClipCommand ----

SlideClipCommand::SlideClipCommand(SequenceId sequenceId,
                                   ClipId clipId,
                                   RationalTime requestedDelta,
                                   SlideClipOptions options,
                                   std::string mergeKey,
                                   TrimToolResult* outResult)
    : sequenceId_(std::move(sequenceId)),
      clipId_(std::move(clipId)),
      requestedDelta_(requestedDelta),
      options_(options),
      mergeKey_(std::move(mergeKey)),
      outResult_(outResult) {}

Result<void> SlideClipCommand::execute(Project& project) {
    if (executedOnce_) {
        return applyAfter(project, sequenceId_, deltas_);
    }
    Sequence* seq = requireSeq(project, sequenceId_);
    if (seq == nullptr) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    std::vector<Track> beforeTracks = seq->tracks;
    const auto res = slideClip(project, sequenceId_, clipId_, requestedDelta_, options_);
    if (!res) {
        seq->tracks = std::move(beforeTracks);
        return Err(res.error().code, res.error().message);
    }
    appliedDelta_ = res->appliedDelta;
    bounds_ = res->bounds;
    if (outResult_ != nullptr) {
        *outResult_ = *res;
        outResult_ = nullptr;
    }
    deltas_ = snapshotAllTracks(beforeTracks, seq->tracks);
    executedOnce_ = true;
    return Result<void>::ok();
}

Result<void> SlideClipCommand::undo(Project& project) {
    return applyBefore(project, sequenceId_, deltas_);
}

std::string SlideClipCommand::description() const {
    return "Slide Clip: " + clipId_.value();
}

bool SlideClipCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SlideClipCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->clipId_ != clipId_ ||
        other->mergeKey_ != mergeKey_) {
        return false;
    }
    if (!mergeTrackDeltas(deltas_, other->deltas_)) {
        return false;
    }
    appliedDelta_ = (appliedDelta_ + other->appliedDelta_).rescaledTo(appliedDelta_.rate());
    bounds_ = other->bounds_;
    return true;
}

} // namespace cutpro::core
