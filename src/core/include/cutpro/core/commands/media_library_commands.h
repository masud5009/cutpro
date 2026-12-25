#pragma once

#include <cutpro/core/commands/command.h>
#include <cutpro/core/model/media_library.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace cutpro::core {

// One change to the folders of the media panel: a new one, another name, moving or dissolving.
class ChangeMediaFoldersCommand final : public ICommand {
public:
    using Change = std::function<Result<void>(Project&)>;

    ChangeMediaFoldersCommand(Change change, std::string description);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override { return description_; }

private:
    Change change_;
    std::string description_;
    std::vector<MediaFolder> foldersBefore_;
    std::map<AssetId, MediaFolderId> placesBefore_;
};

// Takes files out of the project, with the clips that show them. The files stay on the disk.
class RemoveAssetsCommand final : public ICommand {
public:
    explicit RemoveAssetsCommand(std::set<AssetId> assets) : assets_(std::move(assets)) {}

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    std::set<AssetId> assets_;
    std::vector<MediaAsset> removed_;
    std::vector<Sequence> sequencesBefore_; // The ones that changed
    std::vector<MulticamGroup> multicamsBefore_;
};

// A file that was found again, or another one in its place
struct FoundMedia {
    AssetId id;
    MediaAsset file; // As read from the disk; only what belongs to the file is taken from it
    std::uint64_t size = 0;
    std::int64_t ticks = 0;
};

class RelinkFilesCommand final : public ICommand {
public:
    // `others`: files that are not media, such as LUTs
    RelinkFilesCommand(std::vector<FoundMedia> media, FileMap others);

    [[nodiscard]] Result<void> execute(Project& project) override;
    [[nodiscard]] Result<void> undo(Project& project) override;
    [[nodiscard]] std::string description() const override;

private:
    std::vector<FoundMedia> media_;
    FileMap others_;
    std::vector<MediaAsset> assetsBefore_;
    std::vector<Sequence> sequencesBefore_;
};

} // namespace cutpro::core
