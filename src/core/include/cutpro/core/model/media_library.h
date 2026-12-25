#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace cutpro::core {

// ---- Folders of the media panel ---------------------------------------------------------------

inline constexpr std::size_t kMaxMediaFolders = 500;
inline constexpr std::size_t kMaxMediaFolderDepth = 8;
inline constexpr std::size_t kMaxMediaFolderName = 100; // Bytes of UTF-8

[[nodiscard]] const MediaFolder* findMediaFolder(const Project& project, const MediaFolderId& id);

// The folders from the top down to `id`. Empty for the top itself.
[[nodiscard]] std::vector<MediaFolderId> mediaFolderPath(const Project& project, const MediaFolderId& id);

// `id` and everything below it
[[nodiscard]] std::set<MediaFolderId> mediaFolderTree(const Project& project, const MediaFolderId& id);

[[nodiscard]] Result<void> addMediaFolder(Project& project, const MediaFolder& folder);
[[nodiscard]] Result<void> renameMediaFolder(Project& project, const MediaFolderId& id, std::string name);
// What is in the folder goes one level up, so no file is lost
[[nodiscard]] Result<void> dissolveMediaFolder(Project& project, const MediaFolderId& id);
// Files and folders go into `target`, or to the top when that is empty
[[nodiscard]] Result<void> moveToMediaFolder(Project& project,
                                             const std::set<AssetId>& assets,
                                             const std::set<MediaFolderId>& folders,
                                             const MediaFolderId& target);

// Files saved by hand or by another program can have folders that do not exist or that contain
// themselves. Those go to the top.
void repairMediaFolders(Project& project);

// ---- Use of the files -------------------------------------------------------------------------

struct AssetUse {
    std::set<AssetId> assets; // The asked ones and the pictures that were edited from them
    std::size_t clips = 0;    // In all sequences
    std::size_t lockedClips = 0;
    std::size_t editedPictures = 0;
    std::size_t multicams = 0;
};

[[nodiscard]] AssetUse findAssetUse(const Project& project, const std::set<AssetId>& assets);

// Files that no clip, no multi-camera recording and no edited picture needs
[[nodiscard]] std::set<AssetId> unusedAssets(const Project& project);

// Removes the files together with everything that `findAssetUse` counts. Fails without a change when
// a clip is on a locked track.
[[nodiscard]] Result<void> removeAssets(Project& project, const std::set<AssetId>& assets);

// How much of the file the clips show, counted from its start
[[nodiscard]] double usedSeconds(const Project& project, const AssetId& id);

// ---- Files on the disk ------------------------------------------------------------------------

enum class ProjectFileKind : std::uint8_t {
    Media = 0,
    Lut = 1,
    Sticker = 2,
    TransitionShape = 3,
    Picture = 4, // Behind a cut-out picture
    Cutout = 5,  // Finished background removal of a clip
    Model = 6,   // Chosen by the user
};

struct ProjectFile {
    std::filesystem::path path;
    ProjectFileKind kind = ProjectFileKind::Media;
    std::vector<AssetId> assets; // Empty unless `kind` is `Media`
};

// Every file outside the project that it needs, each once. Small copies for playback are left out:
// they are made again when they are gone.
[[nodiscard]] std::vector<ProjectFile> projectFiles(const Project& project);

// The font families that the titles and captions use
[[nodiscard]] std::set<std::string> projectFonts(const Project& project);

using FileMap = std::map<std::filesystem::path, std::filesystem::path>;

// Uses other files instead. Gives the number of places that changed.
std::size_t replaceProjectFiles(Project& project, const FileMap& files);

// Results that were calculated from a media file are only valid for exactly that file, which is told
// by its size and time. A copy can have another time; this keeps the results of files that have the
// same size. Without `oldTicks` every time is accepted.
void adoptFileTime(Project& project, const AssetId& id, std::uint64_t size, std::int64_t newTicks,
                   const std::int64_t* oldTicks = nullptr);

// For a project that was saved in `from` and is now in `to`: files that moved along with it are used
// from there. Looks at the disk.
void followMovedFolder(Project& project, const std::filesystem::path& from, const std::filesystem::path& to);

// The part of `file` below `folder`, or empty when it is elsewhere. Upper and lower case are the same.
[[nodiscard]] std::filesystem::path pathBelow(const std::filesystem::path& file, const std::filesystem::path& folder);

} // namespace cutpro::core
