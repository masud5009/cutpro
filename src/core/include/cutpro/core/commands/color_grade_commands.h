#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/model/ids.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cutpro::core {

// Undoable command updating `Clip::colorGrade` on `(sequenceId, clipId)`.
// - Rejects edits on locked tracks with `ErrorCode::InvalidState`.
// - Supports `mergeKey` drag coalescing so dragging a Color Wheel puck, Basic slider,
//   Curve spline point, or LUT intensity slider collapses into a single `Ctrl+Z` step.
class SetColorGradeCommand final : public ICommand {
public:
    SetColorGradeCommand(SequenceId sequenceId,
                         ClipId clipId,
                         ColorGrade newGrade,
                         std::string mergeKey = {},
                         std::string customDescription = "Adjust Color Grade");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    ColorGrade newGrade_;
    ColorGrade previousGrade_;
    std::string mergeKey_;
    std::string description_;
    bool capturedPrevious_ = false;
};

// Sets `MediaAsset::inputColorProfile` on one or multiple media files as a single undo step.
class SetAssetsInputColorCommand final : public ICommand {
public:
    SetAssetsInputColorCommand(std::vector<AssetId> assetIds,
                               InputColorProfile newProfile,
                               std::string customDescription = {});

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    std::vector<AssetId> assetIds_;
    InputColorProfile newProfile_ = InputColorProfile::Auto;
    std::vector<std::pair<AssetId, InputColorProfile>> previous_;
    std::string description_;
    bool capturedPrevious_ = false;
};

// Partial patch applied to `Clip::inputColor` across one or multiple selected clips.
struct ClipInputColorPatch {
    std::optional<bool> enabled;
    bool setProfileOverride = false;
    std::optional<InputColorProfile> profileOverride;
    std::optional<float> exposureEv;
};

// Updates `Clip::inputColor` on one or multiple clips in `sequenceId` as a single undo step
// (supporting `mergeKey` drag coalescing for the pre-conversion exposure slider).
class SetClipsInputColorCommand final : public ICommand {
public:
    SetClipsInputColorCommand(SequenceId sequenceId,
                              std::vector<ClipId> clipIds,
                              ClipInputColorPatch patch,
                              std::string mergeKey = {},
                              std::string customDescription = "Set Input Color");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    std::vector<ClipId> clipIds_;
    ClipInputColorPatch patch_;
    std::vector<std::pair<ClipId, ClipInputColorSettings>> previous_;
    std::string mergeKey_;
    std::string description_;
    bool capturedPrevious_ = false;
};

} // namespace cutpro::core
