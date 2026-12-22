#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/clip.h>

#include <optional>
#include <string>

namespace cutpro::core {

// Reversible, drag-coalesceable undo command for clip keyframe and Bezier tangent edits.
// Respects `Track::locked` (`ErrorCode::TrackLocked`) and preserves clip placement invariants
// (`id`, `timelineStart`, `duration`, `sourceIn`).
class EditClipKeyframesCommand final : public ICommand {
public:
    EditClipKeyframesCommand(SequenceId sequenceId,
                             ClipId clipId,
                             Clip updatedClip,
                             std::string mergeKey,
                             std::string description);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    Clip updatedClip_;
    std::optional<Clip> previousClip_;
    std::string mergeKey_;
    std::string description_;
};

} // namespace cutpro::core
