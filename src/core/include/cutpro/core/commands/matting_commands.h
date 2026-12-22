#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/project.h>

#include <optional>
#include <string>

namespace cutpro::core {

// Undoable command applying or updating `BackgroundRemovalSettings` on a timeline video clip
// (supports optional `mergeKey` coalescing for feather / edgeExpand slider drags).
class SetBackgroundRemovalCommand final : public ICommand {
public:
    SetBackgroundRemovalCommand(SequenceId sequenceId,
                                ClipId clipId,
                                BackgroundRemovalSettings settings,
                                std::string mergeKey = {},
                                std::string description = "Update Background Removal");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& next) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    BackgroundRemovalSettings updated_;
    std::optional<BackgroundRemovalSettings> previous_;
    std::string mergeKey_;
    std::string description_;
};

} // namespace cutpro::core
