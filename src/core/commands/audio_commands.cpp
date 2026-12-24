#include <cutpro/core/commands/audio_commands.h>

#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] Track* findTrackMut(Sequence& seq, const TrackId& tid) noexcept {
    for (Track& t : seq.tracks) {
        if (t.id == tid) {
            return &t;
        }
    }
    return nullptr;
}

} // namespace

SetAudioChannelStripCommand::SetAudioChannelStripCommand(SequenceId sequenceId,
                                                         std::optional<TrackId> targetTrackId,
                                                         AudioChannelStrip updatedStrip,
                                                         std::string mergeKey,
                                                         std::string customDescription,
                                                         std::optional<bool> updatedTrackMuted,
                                                         std::optional<bool> updatedTrackSolo)
    : sequenceId_(std::move(sequenceId)),
      targetTrackId_(std::move(targetTrackId)),
      afterStrip_(std::move(updatedStrip)),
      afterTrackMuted_(updatedTrackMuted),
      afterTrackSolo_(updatedTrackSolo),
      mergeKey_(std::move(mergeKey)),
      description_(customDescription.empty() ? "Edit Audio Channel Strip"
                                             : std::move(customDescription)) {}

Result<void> SetAudioChannelStripCommand::execute(Project& project) {
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() +
                       "' not found for SetAudioChannelStripCommand");
    }
    Sequence& seq = seqIt->second;

    if (targetTrackId_.has_value() && !targetTrackId_->empty()) {
        Track* track = findTrackMut(seq, *targetTrackId_);
        if (track == nullptr) {
            return Err(ErrorCode::NotFound,
                       "Track '" + targetTrackId_->value() +
                           "' not found for SetAudioChannelStripCommand");
        }
        if (track->locked) {
            return Err(ErrorCode::InvalidState,
                       "Cannot edit audio channel strip on locked track '" + track->name + "'");
        }
        if (!capturedBefore_) {
            beforeStrip_ = track->channelStrip;
            beforeTrackMuted_ = track->muted;
            beforeTrackSolo_ = track->solo;
            capturedBefore_ = true;
        }
        track->channelStrip = afterStrip_;
        if (afterTrackMuted_.has_value()) {
            track->muted = *afterTrackMuted_;
        }
        if (afterTrackSolo_.has_value()) {
            track->solo = *afterTrackSolo_;
        }
        return Result<void>::ok();
    }

    // Master Bus (`targetTrackId_ == std::nullopt`)
    if (!capturedBefore_) {
        beforeStrip_ = seq.masterBus;
        capturedBefore_ = true;
    }
    seq.masterBus = afterStrip_;
    return Result<void>::ok();
}

Result<void> SetAudioChannelStripCommand::undo(Project& project) {
    if (!capturedBefore_) {
        return Err(ErrorCode::InvalidState, "SetAudioChannelStripCommand was never executed");
    }
    const auto seqIt = project.sequences.find(sequenceId_);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence missing during SetAudioChannelStripCommand undo");
    }
    Sequence& seq = seqIt->second;

    if (targetTrackId_.has_value() && !targetTrackId_->empty()) {
        Track* track = findTrackMut(seq, *targetTrackId_);
        if (track == nullptr) {
            return Err(ErrorCode::NotFound,
                       "Track missing during SetAudioChannelStripCommand undo");
        }
        track->channelStrip = beforeStrip_;
        track->muted = beforeTrackMuted_;
        track->solo = beforeTrackSolo_;
        return Result<void>::ok();
    }

    seq.masterBus = beforeStrip_;
    return Result<void>::ok();
}

std::string SetAudioChannelStripCommand::description() const {
    return description_;
}

bool SetAudioChannelStripCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const SetAudioChannelStripCommand*>(&incoming);
    if (other == nullptr || other->mergeKey_ != mergeKey_ ||
        other->sequenceId_ != sequenceId_ || other->targetTrackId_ != targetTrackId_) {
        return false;
    }
    afterStrip_ = other->afterStrip_;
    if (other->afterTrackMuted_.has_value()) {
        afterTrackMuted_ = other->afterTrackMuted_;
    }
    if (other->afterTrackSolo_.has_value()) {
        afterTrackSolo_ = other->afterTrackSolo_;
    }
    return true;
}

} // namespace cutpro::core
