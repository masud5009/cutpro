#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/audio_model.h>
#include <cutpro/core/model/ids.h>

#include <optional>
#include <string>

namespace cutpro::core {

// Undoable command updating an `AudioChannelStrip` (plus optional track `muted`/`solo` state)
// on either a specific `TrackId` OR the Sequence Master Bus (`targetTrackId == std::nullopt`).
// - Rejects edits on locked tracks with `ErrorCode::InvalidState`.
// - Supports `mergeKey` drag coalescing via `tryMergeWith` so dragging an EQ node, Q slider,
//   compressor threshold, denoiser strength, or channel fader = 1 `Ctrl+Z` step.
class SetAudioChannelStripCommand final : public ICommand {
public:
    SetAudioChannelStripCommand(SequenceId sequenceId,
                                std::optional<TrackId> targetTrackId,
                                AudioChannelStrip updatedStrip,
                                std::string mergeKey = {},
                                std::string customDescription = "Edit Audio Channel Strip",
                                std::optional<bool> updatedTrackMuted = std::nullopt,
                                std::optional<bool> updatedTrackSolo = std::nullopt);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    std::optional<TrackId> targetTrackId_;
    AudioChannelStrip afterStrip_;
    AudioChannelStrip beforeStrip_;

    std::optional<bool> afterTrackMuted_;
    std::optional<bool> afterTrackSolo_;
    bool beforeTrackMuted_ = false;
    bool beforeTrackSolo_ = false;

    std::string mergeKey_;
    std::string description_;
    bool capturedBefore_ = false;
};

} // namespace cutpro::core
