#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/mask.h>

#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// Undoable command updating a clip's `MaskList` (or a specific `EffectInstance::masks` when
// `targetEffectId` is non-empty) and optionally updating an attached timeline clip's `Transform2D`
// in the exact same atomic Undo/Redo step (used when baking motion-tracking keyframes onto an
// attached Text/Sticker/Media overlay clip). Supports `mergeKey` drag coalescing.
class EditClipMasksCommand final : public ICommand {
public:
    EditClipMasksCommand(SequenceId sequenceId,
                         ClipId clipId,
                         std::vector<Mask> updatedMasks,
                         std::string mergeKey = {},
                         std::string customDescription = "Edit Clip Masks",
                         EffectId targetEffectId = {},
                         std::optional<ClipId> attachedClipId = std::nullopt,
                         std::optional<Transform2D> updatedAttachedTransform = std::nullopt);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    EffectId targetEffectId_;
    std::vector<Mask> beforeMasks_;
    std::vector<Mask> afterMasks_;

    std::optional<ClipId> attachedClipId_;
    std::optional<Transform2D> beforeAttachedTransform_;
    std::optional<Transform2D> afterAttachedTransform_;

    std::string mergeKey_;
    std::string description_;
    bool capturedBefore_ = false;
};

} // namespace cutpro::core
