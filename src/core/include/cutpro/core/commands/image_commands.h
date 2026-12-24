#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

// Shows another version of the picture in a clip, normally the result of an `ImageEdit`. Edited
// versions that no clip shows any more leave the project; undo brings them back.
class SetClipPictureCommand final : public ICommand {
public:
    // `picture` is added unless the project has an asset with that id
    SetClipPictureCommand(SequenceId sequenceId, ClipId clipId, MediaAsset picture, std::string mergeKey, std::string description);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }
    [[nodiscard]] bool tryMergeWith(const ICommand& incoming) override;

private:
    SequenceId sequenceId_;
    ClipId clipId_;
    MediaAsset picture_;
    std::string mergeKey_;
    std::string description_;
    std::optional<Clip> before_;
    std::optional<AssetId> added_;
    std::vector<MediaAsset> dropped_;
};

// Whether a clip shows the asset, or an edited picture is made from it.
[[nodiscard]] bool isAssetInUse(const Project& project, const AssetId& id);

} // namespace cutpro::core
