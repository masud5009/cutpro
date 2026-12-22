#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/model/track.h>

#include <optional>
#include <string>

namespace cutpro::core {

class AddAssetCommand final : public ICommand {
public:
    explicit AddAssetCommand(MediaAsset asset);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    MediaAsset asset_;
};

class RenameSequenceCommand final : public ICommand {
public:
    RenameSequenceCommand(SequenceId sequenceId, std::string newName, bool mergeable = true);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    std::string newName_;
    std::string previousName_;
    bool mergeable_ = true;
};

class ModifyClipPropertiesCommand final : public ICommand {
public:
    ModifyClipPropertiesCommand(SequenceId sequenceId,
                                ClipId clipId,
                                Clip updatedClip,
                                std::string mergeKey,
                                std::string desc);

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

struct TrackFlagsPatch {
    std::optional<bool> muted;
    std::optional<bool> solo;
    std::optional<bool> locked;
    std::optional<bool> syncLock;
    std::optional<bool> magnetic;
    std::optional<bool> visible;
};

class ModifyTrackStateCommand final : public ICommand {
public:
    ModifyTrackStateCommand(SequenceId sequenceId,
                            TrackId trackId,
                            TrackFlagsPatch patch,
                            std::string desc);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    TrackId trackId_;
    TrackFlagsPatch patch_;
    TrackFlagsPatch before_{};
    std::string description_;
};

class AddTrackCommand final : public ICommand {
public:
    AddTrackCommand(SequenceId sequenceId,
                    Track newTrack,
                    std::optional<std::size_t> insertIndex = std::nullopt);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    SequenceId sequenceId_;
    Track track_;
    std::optional<std::size_t> requestedIndex_;
    std::size_t actualInsertedIndex_ = 0;
};

} // namespace cutpro::core
