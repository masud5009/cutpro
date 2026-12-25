#include <cutpro/core/commands/media_library_commands.h>

#include <algorithm>
#include <utility>

namespace cutpro::core {

namespace {

// Only the sequences that `change` touches are kept for undo
[[nodiscard]] std::vector<Sequence> changedSequences(const SequenceMap& before, const SequenceMap& after) {
    std::vector<Sequence> changed;
    for (const auto& [id, seq] : before) {
        const auto now = after.find(id);
        if (now == after.end() || !(now->second == seq)) changed.push_back(seq);
    }
    return changed;
}

void putBack(Project& project, const std::vector<Sequence>& sequences) {
    for (const Sequence& seq : sequences) project.sequences.insert_or_assign(seq.id, seq);
}

[[nodiscard]] std::string count(std::size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

} // namespace

// ---- Folders ----------------------------------------------------------------------------------

ChangeMediaFoldersCommand::ChangeMediaFoldersCommand(Change change, std::string description)
    : change_(std::move(change)), description_(std::move(description)) {}

Result<void> ChangeMediaFoldersCommand::execute(Project& project) {
    foldersBefore_ = project.mediaFolders;
    placesBefore_.clear();
    for (const auto& [id, asset] : project.assets) placesBefore_.emplace(id, asset.folderId);
    return change_(project);
}

Result<void> ChangeMediaFoldersCommand::undo(Project& project) {
    project.mediaFolders = foldersBefore_;
    for (const auto& [id, folder] : placesBefore_) {
        if (const auto it = project.assets.find(id); it != project.assets.end()) it->second.folderId = folder;
    }
    return Result<void>::ok();
}

// ---- Removing ---------------------------------------------------------------------------------

Result<void> RemoveAssetsCommand::execute(Project& project) {
    Project changed = project;
    if (auto done = removeAssets(changed, assets_); !done) return done;
    removed_.clear();
    for (const auto& [id, asset] : project.assets) {
        if (!changed.assets.contains(id)) removed_.push_back(asset);
    }
    sequencesBefore_ = changedSequences(project.sequences, changed.sequences);
    multicamsBefore_ = project.multicams;
    project = std::move(changed);
    return Result<void>::ok();
}

Result<void> RemoveAssetsCommand::undo(Project& project) {
    for (const MediaAsset& asset : removed_) project.assets.insert_or_assign(asset.id, asset);
    putBack(project, sequencesBefore_);
    project.multicams = multicamsBefore_;
    return Result<void>::ok();
}

std::string RemoveAssetsCommand::description() const {
    return "Remove " + count(removed_.empty() ? assets_.size() : removed_.size(), "File", "Files") + " from Project";
}

// ---- Relinking --------------------------------------------------------------------------------

RelinkFilesCommand::RelinkFilesCommand(std::vector<FoundMedia> media, FileMap others)
    : media_(std::move(media)), others_(std::move(others)) {}

Result<void> RelinkFilesCommand::execute(Project& project) {
    for (const FoundMedia& found : media_) {
        if (!project.assets.contains(found.id)) {
            return Err(ErrorCode::NotFound, "The file is not in the project any more");
        }
    }
    const SequenceMap sequences = project.sequences;
    const AssetLibrary assets = project.assets;
    replaceProjectFiles(project, others_);
    for (const FoundMedia& found : media_) {
        MediaAsset& asset = project.assets.at(found.id);
        if (asset.name == [&] { const auto n = asset.filePath.filename().u8string(); return std::string(n.begin(), n.end()); }()) {
            asset.name = found.file.name;
        }
        asset.filePath = found.file.filePath;
        asset.duration = found.file.duration;
        asset.video = found.file.video;
        asset.audio = found.file.audio;
        asset.proxy = ProxyInfo{}; // Belongs to the other path
        adoptFileTime(project, found.id, found.size, found.ticks);
    }
    assetsBefore_.clear();
    for (const auto& [id, asset] : assets) {
        if (!(project.assets.at(id) == asset)) assetsBefore_.push_back(asset);
    }
    sequencesBefore_ = changedSequences(sequences, project.sequences);
    return Result<void>::ok();
}

Result<void> RelinkFilesCommand::undo(Project& project) {
    for (const MediaAsset& before : assetsBefore_) {
        MediaAsset asset = before;
        if (asset.proxy.status != ProxyStatus::Ready) asset.proxy = ProxyInfo{}; // Nobody is making it now
        project.assets.insert_or_assign(asset.id, std::move(asset));
    }
    putBack(project, sequencesBefore_);
    return Result<void>::ok();
}

std::string RelinkFilesCommand::description() const {
    return "Link " + count(media_.size() + others_.size(), "File", "Files");
}

} // namespace cutpro::core
