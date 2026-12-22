#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/model/project.h>

#include <optional>
#include <string>

namespace cutpro::core {

// Undoable command replacing a `PlaceholderSlot`'s `MediaClipSource` (and linked A/V clips)
// while strictly preserving `timelineRange`, `Transform2D`, `Crop`, `opacity`, `blendMode`,
// `Transition`s (re-validated), `EffectInstance`s / filters, `ColorGrade`, `Mask`s, `TimeRemap`,
// `AnimatableProperty` keyframes, and `AudioClipSettings`.
class ReplacePlaceholderMediaCommand final : public ICommand {
public:
    // Swap using an asset already present in `Project::assets`
    ReplacePlaceholderMediaCommand(
        PlaceholderId slotId,
        AssetId existingAssetId,
        PlaceholderDurationPolicy durationPolicy = PlaceholderDurationPolicy::TrimToSlot);

    // Swap providing a `MediaAsset` directly (inserts into `Project::assets` if not yet present)
    ReplacePlaceholderMediaCommand(
        PlaceholderId slotId,
        MediaAsset replacementAsset,
        PlaceholderDurationPolicy durationPolicy = PlaceholderDurationPolicy::TrimToSlot);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] bool hasInsufficientDurationWarning() const noexcept {
        return insufficientDurationWarning_;
    }
    [[nodiscard]] const std::string& warningMessage() const noexcept {
        return warningMessage_;
    }
    [[nodiscard]] double appliedSpeedRate() const noexcept { return appliedSpeedRate_; }

private:
    PlaceholderId slotId_;
    AssetId targetAssetId_;
    std::optional<MediaAsset> inlineAsset_;
    PlaceholderDurationPolicy durationPolicy_ = PlaceholderDurationPolicy::TrimToSlot;

    bool executedOnce_ = false;
    bool insufficientDurationWarning_ = false;
    std::string warningMessage_;
    double appliedSpeedRate_ = 1.0;

    std::optional<Project> beforeProject_;
    std::optional<Project> afterProject_;
};

} // namespace cutpro::core
