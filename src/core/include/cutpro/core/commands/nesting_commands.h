#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>

#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// Returns true if any `SequenceClipSource` anywhere in `project.sequences` references `targetSeqId`.
[[nodiscard]] bool isSequenceReferencedInProject(const Project& project,
                                                 const SequenceId& targetSeqId) noexcept;

// Undoable creation of a new `Sequence` inside `Project::sequences`.
class CreateSequenceCommand final : public ICommand {
public:
    CreateSequenceCommand(Sequence newSequence, bool makeActive = true);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    Sequence newSequence_;
    bool makeActive_ = true;
    std::optional<SequenceId> previousActiveId_;
    bool executed_ = false;
};

// Undoable deletion of an unreferenced `Sequence` from `Project::sequences`.
// Strictly refuses deleting the last remaining sequence OR any sequence referenced by a
// `SequenceClipSource` in any sequence (`ErrorCode::InvalidState`).
class DeleteSequenceCommand final : public ICommand {
public:
    explicit DeleteSequenceCommand(SequenceId sequenceId);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    std::optional<Sequence> deletedSequence_;
    std::optional<SequenceId> previousActiveId_;
};

struct InsertAdjustmentLayerOptions {
    std::string clipName = "Adjustment Layer";
    std::optional<TrackId> preferredTrackId;
    std::optional<ClipId> forcedClipId;
};

// Inserts an `AdjustmentLayerSource` clip (default `5.0s`) onto an unlocked overlay video track
// strictly above primary `V1` (creating a new overlay video track if all existing ones overlap).
class InsertAdjustmentLayerCommand final : public ICommand {
public:
    InsertAdjustmentLayerCommand(SequenceId sequenceId,
                                 RationalTime timelineStart,
                                 RationalTime duration,
                                 InsertAdjustmentLayerOptions options = {},
                                 ClipId* outCreatedClipId = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const ClipId& createdClipId() const noexcept { return createdClipId_; }

private:
    SequenceId sequenceId_;
    RationalTime timelineStart_;
    RationalTime duration_;
    InsertAdjustmentLayerOptions options_;
    ClipId* outCreatedClipId_ = nullptr;
    ClipId createdClipId_;
    std::vector<Track> previousTracks_;
    bool capturedBefore_ = false;
};

struct NestClipsOptions {
    std::string nestedSequenceName = "Nested Sequence";
    std::optional<SequenceId> forcedNestedSequenceId;
    std::optional<ClipId> forcedParentVideoClipId;
    std::optional<ClipId> forcedParentAudioClipId;
    bool includeLinkedClips = true;
};

// Packages selected clips (and optionally their linked A/V partners) across tracks into a new
// child `Sequence` re-based to `t = 0` (preserving transitions, keyframes, filters, color grades,
// mattes, text/stickers, speed ramps, and track ordering), validates DAG acyclicity, and replaces
// the selection in `hostSequenceId` with a `SequenceClipSource` clip (+ linked audio clip if audio
// was included). Restores 100% structural equality on single-step `undo()`.
class NestClipsIntoSequenceCommand final : public ICommand {
public:
    NestClipsIntoSequenceCommand(SequenceId hostSequenceId,
                                 std::vector<ClipId> selectedClipIds,
                                 NestClipsOptions options = {},
                                 SequenceId* outNestedSequenceId = nullptr,
                                 ClipId* outNestedVideoClipId = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const SequenceId& createdSequenceId() const noexcept {
        return createdSequenceId_;
    }
    [[nodiscard]] const ClipId& createdVideoClipId() const noexcept {
        return createdVideoClipId_;
    }

private:
    SequenceId hostSequenceId_;
    std::vector<ClipId> selectedClipIds_;
    NestClipsOptions options_;
    SequenceId* outNestedSequenceId_ = nullptr;
    ClipId* outNestedVideoClipId_ = nullptr;

    SequenceId createdSequenceId_;
    ClipId createdVideoClipId_;
    Sequence builtChildSequence_;
    std::vector<Track> previousHostTracks_;
    std::vector<Track> nextHostTracks_;
    bool builtOnce_ = false;
};

} // namespace cutpro::core
