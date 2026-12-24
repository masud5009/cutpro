#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/model/ids.h>

#include <string>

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

} // namespace cutpro::core
