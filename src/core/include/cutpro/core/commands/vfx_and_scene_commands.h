#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/vfx_effects.h>

#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace cutpro::core {

// Automatically splits a timeline `Clip` (and linked A/V partner clips when `splitLinkedClips`
// is true) across all detected scene-change timeline timestamps in a single reversible `Ctrl+Z`
// command.
class AutoSplitScenesCommand final : public ICommand {
public:
    AutoSplitScenesCommand(SequenceId sequenceId,
                           ClipId clipId,
                           std::vector<RationalTime> timelineCutPoints,
                           bool splitLinkedClips = true,
                           std::size_t* outAppliedCutCount = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] std::size_t appliedCutCount() const noexcept { return appliedCutCount_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    std::vector<RationalTime> timelineCutPoints_;
    bool splitLinkedClips_ = true;
    std::size_t* outAppliedCutCount_ = nullptr;

    std::size_t appliedCutCount_ = 0;
    std::vector<Track> previousTracks_;
    std::vector<Track> nextTracks_;
    bool builtOnce_ = false;
};

// Undoable command updating a clip's `StabilizationSettings` (supports `mergeKey` drag coalescing
// for instant Smoothness & Max Auto-Crop slider edits).
class SetClipStabilizationCommand final : public ICommand {
public:
    SetClipStabilizationCommand(SequenceId sequenceId,
                                ClipId clipId,
                                StabilizationSettings settings,
                                std::string mergeKey = {},
                                std::string desc = "Stabilize Clip");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    StabilizationSettings nextSettings_;
    std::optional<StabilizationSettings> previousSettings_;
    std::string mergeKey_;
    std::string description_;
};

// Sets the camera (auto reframe), flicker and noise clean-up, or object removal of one clip.
class SetClipSmartVideoCommand final : public ICommand {
public:
    using Settings = std::variant<ReframeSettings,
                                  VideoCleanupSettings,
                                  ObjectRemovalSettings,
                                  VideoBeautySettings,
                                  VideoRelightSettings>;

    SetClipSmartVideoCommand(SequenceId sequenceId,
                             ClipId clipId,
                             Settings settings,
                             std::string mergeKey,
                             std::string description);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    [[nodiscard]] Result<void> apply(Project& project, const Settings& settings);

    SequenceId sequenceId_;
    ClipId clipId_;
    Settings next_;
    std::optional<Settings> previous_;
    std::string mergeKey_;
    std::string description_;
};

} // namespace cutpro::core
