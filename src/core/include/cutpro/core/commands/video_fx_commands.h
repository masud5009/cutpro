#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/video_fx_catalog.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

class AddVideoFxCommand final : public ICommand {
public:
    AddVideoFxCommand(SequenceId sequenceId,
                      ClipId clipId,
                      std::string fxId,
                      EffectId* outCreatedInstanceId = nullptr);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] const EffectId& createdInstanceId() const noexcept { return assignedId_; }

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    std::string fxId_;
    EffectId* outCreatedInstanceId_ = nullptr;

    EffectId assignedId_;
    std::optional<std::vector<EffectInstance>> previousEffects_;
};

class RemoveVideoFxCommand final : public ICommand {
public:
    RemoveVideoFxCommand(SequenceId sequenceId, ClipId clipId, EffectId instanceId);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    EffectId instanceId_;
    std::optional<std::vector<EffectInstance>> previousEffects_;
};

class UpdateVideoFxCommand final : public ICommand {
public:
    UpdateVideoFxCommand(SequenceId sequenceId,
                         ClipId clipId,
                         VideoFxInstanceSettings settings,
                         std::string mergeKey = {},
                         std::string desc = "Update Video FX");

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    VideoFxInstanceSettings nextSettings_;
    std::optional<std::vector<EffectInstance>> previousEffects_;
    std::string mergeKey_;
    std::string description_;
};

class ReorderVideoFxCommand final : public ICommand {
public:
    ReorderVideoFxCommand(SequenceId sequenceId,
                          ClipId clipId,
                          EffectId instanceId,
                          std::size_t targetStackIndex);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    EffectId instanceId_;
    std::size_t targetStackIndex_ = 0;
    std::optional<std::vector<EffectInstance>> previousEffects_;
};

} // namespace cutpro::core
