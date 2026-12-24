#include <cutpro/core/commands/sequence_settings_commands.h>

#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/model/project.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

ModifySequenceSettingsCommand::ModifySequenceSettingsCommand(SequenceId sequenceId,
                                                             SequenceSettingsPatch patch,
                                                             std::string mergeKey,
                                                             std::string desc)
    : sequenceId_(std::move(sequenceId)),
      patch_(std::move(patch)),
      mergeKey_(std::move(mergeKey)),
      description_(std::move(desc)) {}

Result<void> ModifySequenceSettingsCommand::execute(Project& project) {
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' not found for ModifySequenceSettings");
    }
    Sequence& seq = it->second;

    const std::uint32_t nextW = patch_.width.value_or(seq.width);
    const std::uint32_t nextH = patch_.height.value_or(seq.height);
    if (nextW < 16 || nextW > 7680 || nextH < 16 || nextH > 7680) {
        return Err(ErrorCode::InvalidArgument,
                   "Sequence canvas dimensions must be between 16 and 7680 px");
    }
    if ((nextW % 2U) != 0U || (nextH % 2U) != 0U) {
        return Err(ErrorCode::InvalidArgument,
                   "Sequence canvas width and height must be even numbers");
    }

    if (patch_.frameRate.has_value()) {
        if (!patch_.frameRate->isValid() || patch_.frameRate->num <= 0 ||
            patch_.frameRate->den <= 0) {
            return Err(ErrorCode::InvalidArgument, "Sequence frameRate must be strictly positive");
        }
    }

    if (patch_.updateCoverFrame && patch_.coverFrameTimestamp.has_value()) {
        if (!patch_.coverFrameTimestamp->isValid() || patch_.coverFrameTimestamp->isNegative()) {
            return Err(ErrorCode::InvalidArgument,
                       "Sequence coverFrameTimestamp must be valid and non-negative");
        }
    }

    if (!before_.has_value()) {
        before_ = SavedState{
            seq.width,
            seq.height,
            seq.aspectLabel,
            seq.frameRate,
            seq.defaultScalingMode,
            seq.background,
            seq.coverFrameTimestamp,
        };
    }

    seq.width = nextW;
    seq.height = nextH;
    if (patch_.aspectLabel.has_value() && !patch_.aspectLabel->empty()) {
        seq.aspectLabel = *patch_.aspectLabel;
    } else if (patch_.width.has_value() || patch_.height.has_value()) {
        seq.aspectLabel = CanvasPresetCatalog::inferAspectLabel(nextW, nextH);
    }

    if (patch_.frameRate.has_value()) {
        seq.frameRate = *patch_.frameRate;
    }
    if (patch_.defaultScalingMode.has_value()) {
        seq.defaultScalingMode = *patch_.defaultScalingMode;
    }
    if (patch_.background.has_value()) {
        CanvasBackgroundSettings bg = *patch_.background;
        bg.solidColor.r = std::clamp(bg.solidColor.r, 0.0f, 1.0f);
        bg.solidColor.g = std::clamp(bg.solidColor.g, 0.0f, 1.0f);
        bg.solidColor.b = std::clamp(bg.solidColor.b, 0.0f, 1.0f);
        bg.solidColor.a = 1.0f;
        bg.blurStrength = std::clamp(bg.blurStrength, 0.0f, 1.0f);
        bg.backdropDarken = std::clamp(bg.backdropDarken, 0.0f, 0.85f);
        seq.background = bg;
    }
    if (patch_.updateCoverFrame) {
        seq.coverFrameTimestamp = patch_.coverFrameTimestamp;
    }

    return Result<void>::ok();
}

Result<void> ModifySequenceSettingsCommand::undo(Project& project) {
    if (!before_.has_value()) {
        return Err(ErrorCode::InvalidState,
                   "Cannot undo ModifySequenceSettingsCommand before execute()");
    }
    const auto it = project.sequences.find(sequenceId_);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound,
                   "Sequence '" + sequenceId_.value() + "' not found during undo");
    }

    Sequence& seq = it->second;
    seq.width = before_->width;
    seq.height = before_->height;
    seq.aspectLabel = before_->aspectLabel;
    seq.frameRate = before_->frameRate;
    seq.defaultScalingMode = before_->defaultScalingMode;
    seq.background = before_->background;
    seq.coverFrameTimestamp = before_->coverFrameTimestamp;
    return Result<void>::ok();
}

std::string ModifySequenceSettingsCommand::description() const {
    return description_;
}

bool ModifySequenceSettingsCommand::tryMergeWith(const ICommand& incoming) {
    if (mergeKey_.empty()) {
        return false;
    }
    const auto* other = dynamic_cast<const ModifySequenceSettingsCommand*>(&incoming);
    if (other == nullptr || other->sequenceId_ != sequenceId_ || other->mergeKey_ != mergeKey_) {
        return false;
    }

    if (other->patch_.width.has_value()) patch_.width = other->patch_.width;
    if (other->patch_.height.has_value()) patch_.height = other->patch_.height;
    if (other->patch_.aspectLabel.has_value()) patch_.aspectLabel = other->patch_.aspectLabel;
    if (other->patch_.frameRate.has_value()) patch_.frameRate = other->patch_.frameRate;
    if (other->patch_.defaultScalingMode.has_value()) {
        patch_.defaultScalingMode = other->patch_.defaultScalingMode;
    }
    if (other->patch_.background.has_value()) patch_.background = other->patch_.background;
    if (other->patch_.updateCoverFrame) {
        patch_.updateCoverFrame = true;
        patch_.coverFrameTimestamp = other->patch_.coverFrameTimestamp;
    }
    return true;
}

} // namespace cutpro::core
