#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

struct ClipboardClipEntry {
    Clip clip;
    TrackType trackType = TrackType::Video;
    std::size_t sourceTrackIndex = 0;
    std::size_t relativeTrackOrder = 0;
    RationalTime relativeStartOffset{0, kRate30};
};

struct ClipboardClipBundle {
    Rational sourceFrameRate = kRate30;
    RationalTime anchorStart{0, kRate30};
    RationalTime totalSpanDuration{0, kRate30};
    std::vector<ClipboardClipEntry> entries;
    std::vector<Transition> internalTransitions;

    [[nodiscard]] bool empty() const noexcept { return entries.empty(); }
};

// Copies selected clips (and optionally their linked/grouped partners) into an immutable,
// self-contained `ClipboardClipBundle` preserving keyframes, speed ramps, masks, color grades,
// internal transitions, and multi-track ordering.
[[nodiscard]] Result<ClipboardClipBundle> copyClipsToClipboard(
    const Project& project,
    const SequenceId& sequenceId,
    const std::vector<ClipId>& selectedClipIds,
    bool includeLinked = true);

struct PasteClipsOptions {
    std::optional<TrackId> preferredVideoTrackId;
    std::optional<TrackId> preferredAudioTrackId;
    bool createNewTracksIfOccupied = true;
};

// Pastes a `ClipboardClipBundle` at `pasteTimelineStart`, re-basing all `ClipId`, `MaskId`,
// `EffectId`, `TransitionId`, and internal `LinkGroupId`s cleanly without colliding with
// existing clips. Single-step reversible via `undo()`.
class PasteClipsCommand final : public ICommand {
public:
    PasteClipsCommand(SequenceId sequenceId,
                      ClipboardClipBundle bundle,
                      RationalTime pasteTimelineStart,
                      PasteClipsOptions options = {},
                      std::vector<ClipId>* outPastedClipIds = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const std::vector<ClipId>& pastedClipIds() const noexcept {
        return pastedClipIds_;
    }

private:
    SequenceId sequenceId_;
    ClipboardClipBundle bundle_;
    RationalTime pasteTimelineStart_;
    PasteClipsOptions options_;
    std::vector<ClipId>* outPastedClipIds_ = nullptr;

    std::vector<Track> previousTracks_;
    std::vector<Track> nextTracks_;
    std::vector<ClipId> pastedClipIds_;
    bool builtOnce_ = false;
};

// Duplicates selected clip(s) (`Ctrl+D`) immediately after the original selection span on the
// same track(s) if free, or onto the next compatible unlocked track(s) (creating one if needed),
// preserving linked A/V groups, keyframes, masks, color grades, and transitions with fresh IDs.
class DuplicateClipsCommand final : public ICommand {
public:
    DuplicateClipsCommand(SequenceId sequenceId,
                          std::vector<ClipId> selectedClipIds,
                          bool includeLinked = true,
                          std::vector<ClipId>* outDuplicatedClipIds = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const std::vector<ClipId>& duplicatedClipIds() const noexcept {
        return duplicatedClipIds_;
    }

private:
    SequenceId sequenceId_;
    std::vector<ClipId> selectedClipIds_;
    bool includeLinked_ = true;
    std::vector<ClipId>* outDuplicatedClipIds_ = nullptr;

    std::vector<Track> previousTracks_;
    std::vector<Track> nextTracks_;
    std::vector<ClipId> duplicatedClipIds_;
    bool builtOnce_ = false;
};

// Groups 2 or more clips into a synchronized `LinkGroupId` ("Merge / Group Clips") so they
// select, move, split, and trim together as one unit without collapsing into a nested sequence.
class GroupClipsCommand final : public ICommand {
public:
    GroupClipsCommand(SequenceId sequenceId,
                      std::vector<ClipId> clipIds,
                      bool expandExistingLinks = true,
                      LinkGroupId* outGroupId = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const LinkGroupId& assignedGroupId() const noexcept { return assignedGroupId_; }

private:
    struct SavedClipLink {
        ClipId clipId;
        std::optional<LinkGroupId> previousGroup;
    };

    SequenceId sequenceId_;
    std::vector<ClipId> requestedClipIds_;
    bool expandExistingLinks_ = true;
    LinkGroupId* outGroupId_ = nullptr;

    LinkGroupId assignedGroupId_;
    std::vector<SavedClipLink> savedLinks_;
    bool builtOnce_ = false;
};

// Ungroups clips from their `LinkGroupId`, cleaning up any singleton remnants cleanly.
class UngroupClipsCommand final : public ICommand {
public:
    UngroupClipsCommand(SequenceId sequenceId,
                        std::vector<ClipId> clipIds,
                        bool ungroupEntireGroup = true);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    struct SavedClipLink {
        ClipId clipId;
        std::optional<LinkGroupId> previousGroup;
    };

    SequenceId sequenceId_;
    std::vector<ClipId> requestedClipIds_;
    bool ungroupEntireGroup_ = true;
    std::vector<SavedClipLink> savedLinks_;
    bool builtOnce_ = false;
};

} // namespace cutpro::core
