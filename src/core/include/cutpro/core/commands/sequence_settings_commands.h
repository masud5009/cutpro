#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/sequence.h>

#include <cstdint>
#include <optional>
#include <string>

namespace cutpro::core {

struct SequenceSettingsPatch {
    std::optional<std::uint32_t> width;
    std::optional<std::uint32_t> height;
    std::optional<std::string> aspectLabel;
    std::optional<Rational> frameRate;
    std::optional<CanvasFitMode> defaultScalingMode;
    std::optional<CanvasBackgroundSettings> background;
    bool updateCoverFrame = false;
    std::optional<RationalTime> coverFrameTimestamp;
};

class ModifySequenceSettingsCommand final : public ICommand {
public:
    ModifySequenceSettingsCommand(SequenceId sequenceId,
                                  SequenceSettingsPatch patch,
                                  std::string mergeKey = {},
                                  std::string desc = "Modify Sequence Settings");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    struct SavedState {
        std::uint32_t width = 1920;
        std::uint32_t height = 1080;
        std::string aspectLabel = "16:9";
        Rational frameRate = kRate30;
        CanvasFitMode defaultScalingMode = CanvasFitMode::Fit;
        CanvasBackgroundSettings background{};
        std::optional<RationalTime> coverFrameTimestamp{};
    };

    SequenceId sequenceId_;
    SequenceSettingsPatch patch_;
    std::optional<SavedState> before_;
    std::string mergeKey_;
    std::string description_;
};

} // namespace cutpro::core
