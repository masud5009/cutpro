#include <cutpro/core/model/media_library.h>

#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <optional>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>

namespace cutpro::core {

namespace fs = std::filesystem;

// ---- Folders ----------------------------------------------------------------------------------

namespace {

[[nodiscard]] MediaFolder* folderOf(Project& project, const MediaFolderId& id) {
    const auto it = std::find_if(project.mediaFolders.begin(), project.mediaFolders.end(),
                                 [&](const MediaFolder& f) { return f.id == id; });
    return it != project.mediaFolders.end() ? &*it : nullptr;
}

[[nodiscard]] Result<std::string> checkedName(std::string name) {
    const auto first = name.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return Err(ErrorCode::InvalidArgument, "A folder needs a name");
    }
    name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
    if (name.size() > kMaxMediaFolderName) {
        std::size_t end = kMaxMediaFolderName;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0U) == 0x80U) --end; // Not inside a letter
        name.resize(end);
    }
    return name;
}

// Levels from `id` down to its deepest folder, itself included
[[nodiscard]] std::size_t heightOf(const Project& project, const MediaFolderId& id) {
    std::size_t height = 0;
    for (const MediaFolderId& inside : mediaFolderTree(project, id)) {
        const auto path = mediaFolderPath(project, inside);
        const auto at = std::find(path.begin(), path.end(), id);
        height = std::max(height, static_cast<std::size_t>(path.end() - at));
    }
    return height;
}

} // namespace

const MediaFolder* findMediaFolder(const Project& project, const MediaFolderId& id) {
    return folderOf(const_cast<Project&>(project), id); // Only reads
}

std::vector<MediaFolderId> mediaFolderPath(const Project& project, const MediaFolderId& id) {
    std::vector<MediaFolderId> path;
    for (const MediaFolder* f = findMediaFolder(project, id); f != nullptr && path.size() <= kMaxMediaFolders;
         f = f->parentId.empty() ? nullptr : findMediaFolder(project, f->parentId)) {
        path.push_back(f->id);
    }
    std::reverse(path.begin(), path.end());
    return path;
}

std::set<MediaFolderId> mediaFolderTree(const Project& project, const MediaFolderId& id) {
    std::set<MediaFolderId> tree{id};
    for (bool grew = true; grew;) {
        grew = false;
        for (const MediaFolder& f : project.mediaFolders) {
            if (tree.contains(f.parentId) && !f.parentId.empty() && tree.insert(f.id).second) grew = true;
        }
    }
    return tree;
}

Result<void> addMediaFolder(Project& project, const MediaFolder& folder) {
    if (folder.id.empty() || findMediaFolder(project, folder.id) != nullptr) {
        return Err(ErrorCode::AlreadyExists, "The folder exists already");
    }
    if (project.mediaFolders.size() >= kMaxMediaFolders) {
        return Err(ErrorCode::OutOfRange, "A project can have " + std::to_string(kMaxMediaFolders) + " folders at most");
    }
    if (!folder.parentId.empty() && findMediaFolder(project, folder.parentId) == nullptr) {
        return Err(ErrorCode::NotFound, "The folder around it does not exist any more");
    }
    if (mediaFolderPath(project, folder.parentId).size() >= kMaxMediaFolderDepth) {
        return Err(ErrorCode::OutOfRange, "Folders can be " + std::to_string(kMaxMediaFolderDepth) + " levels deep at most");
    }
    auto name = checkedName(folder.name);
    if (!name) return Err(name.error().code, name.error().message);
    project.mediaFolders.push_back({folder.id, std::move(name.value()), folder.parentId});
    return Result<void>::ok();
}

Result<void> renameMediaFolder(Project& project, const MediaFolderId& id, std::string name) {
    MediaFolder* folder = folderOf(project, id);
    if (folder == nullptr) return Err(ErrorCode::NotFound, "The folder does not exist any more");
    auto checked = checkedName(std::move(name));
    if (!checked) return Err(checked.error().code, checked.error().message);
    folder->name = std::move(checked.value());
    return Result<void>::ok();
}

Result<void> dissolveMediaFolder(Project& project, const MediaFolderId& id) {
    const MediaFolder* folder = findMediaFolder(project, id);
    if (folder == nullptr) return Err(ErrorCode::NotFound, "The folder does not exist any more");
    const MediaFolderId parent = folder->parentId;
    for (MediaFolder& f : project.mediaFolders) {
        if (f.parentId == id) f.parentId = parent;
    }
    for (auto& [_, asset] : project.assets) {
        if (asset.folderId == id) asset.folderId = parent;
    }
    std::erase_if(project.mediaFolders, [&](const MediaFolder& f) { return f.id == id; });
    return Result<void>::ok();
}

Result<void> moveToMediaFolder(Project& project,
                               const std::set<AssetId>& assets,
                               const std::set<MediaFolderId>& folders,
                               const MediaFolderId& target) {
    if (!target.empty() && findMediaFolder(project, target) == nullptr) {
        return Err(ErrorCode::NotFound, "The folder does not exist any more");
    }
    const std::size_t depth = mediaFolderPath(project, target).size();
    for (const MediaFolderId& id : folders) {
        if (findMediaFolder(project, id) == nullptr) {
            return Err(ErrorCode::NotFound, "The folder does not exist any more");
        }
        if (!target.empty() && mediaFolderTree(project, id).contains(target)) {
            return Err(ErrorCode::CycleDetected, "A folder cannot go into itself");
        }
        if (depth + heightOf(project, id) > kMaxMediaFolderDepth) {
            return Err(ErrorCode::OutOfRange,
                       "Folders can be " + std::to_string(kMaxMediaFolderDepth) + " levels deep at most");
        }
    }
    for (const AssetId& id : assets) {
        if (!project.assets.contains(id)) return Err(ErrorCode::NotFound, "The file is not in the project any more");
    }
    for (const MediaFolderId& id : folders) folderOf(project, id)->parentId = target;
    for (const AssetId& id : assets) project.assets.at(id).folderId = target;
    return Result<void>::ok();
}

void repairMediaFolders(Project& project) {
    std::set<MediaFolderId> known;
    std::erase_if(project.mediaFolders, [&](const MediaFolder& f) { return f.id.empty() || !known.insert(f.id).second; });
    if (project.mediaFolders.size() > kMaxMediaFolders) {
        project.mediaFolders.resize(kMaxMediaFolders);
        known.clear();
        for (const MediaFolder& f : project.mediaFolders) known.insert(f.id);
    }
    for (MediaFolder& f : project.mediaFolders) {
        if (!known.contains(f.parentId)) f.parentId = MediaFolderId{};
    }
    for (MediaFolder& f : project.mediaFolders) {
        std::size_t up = 0;
        for (const MediaFolder* at = &f; at != nullptr && up <= kMaxMediaFolderDepth; ++up) {
            at = at->parentId.empty() ? nullptr : findMediaFolder(project, at->parentId);
        }
        if (up > kMaxMediaFolderDepth) f.parentId = MediaFolderId{};
        if (auto name = checkedName(f.name)) {
            f.name = std::move(name.value());
        } else {
            f.name = "Folder";
        }
    }
    for (auto& [_, asset] : project.assets) {
        if (!known.contains(asset.folderId)) asset.folderId = MediaFolderId{};
    }
}

// ---- Use --------------------------------------------------------------------------------------

namespace {

[[nodiscard]] const AssetId* assetOf(const Clip& clip) {
    if (const auto* media = std::get_if<MediaClipSource>(&clip.source)) return &media->assetId;
    if (const auto* sticker = std::get_if<StickerClipSource>(&clip.source)) {
        return sticker->stickerAssetId.empty() ? nullptr : &sticker->stickerAssetId;
    }
    return nullptr;
}

} // namespace

AssetUse findAssetUse(const Project& project, const std::set<AssetId>& assets) {
    AssetUse use;
    for (const AssetId& id : assets) {
        if (project.assets.contains(id)) use.assets.insert(id);
    }
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& [id, asset] : project.assets) {
            if (asset.imageEdit.has_value() && use.assets.contains(asset.imageEdit->sourceAssetId) &&
                use.assets.insert(id).second) {
                grew = true;
                ++use.editedPictures;
            }
        }
    }
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& track : seq.tracks) {
            for (const Clip& clip : track.clips) {
                if (const AssetId* id = assetOf(clip); id != nullptr && use.assets.contains(*id)) {
                    ++use.clips;
                    use.lockedClips += track.locked ? 1U : 0U;
                }
            }
        }
    }
    for (const MulticamGroup& group : project.multicams) {
        use.multicams += std::any_of(group.angles.begin(), group.angles.end(),
                                     [&](const MulticamAngle& a) { return use.assets.contains(a.assetId); })
                             ? 1U
                             : 0U;
    }
    return use;
}

std::set<AssetId> unusedAssets(const Project& project) {
    std::set<AssetId> used;
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& track : seq.tracks) {
            for (const Clip& clip : track.clips) {
                if (const AssetId* id = assetOf(clip)) used.insert(*id);
            }
        }
    }
    for (const MulticamGroup& group : project.multicams) {
        for (const MulticamAngle& angle : group.angles) used.insert(angle.assetId);
    }
    for (bool grew = true; grew;) { // The originals of edited pictures
        grew = false;
        for (const auto& [id, asset] : project.assets) {
            if (asset.imageEdit.has_value() && used.contains(id) && used.insert(asset.imageEdit->sourceAssetId).second) {
                grew = true;
            }
        }
    }
    std::set<AssetId> unused;
    for (const auto& [id, asset] : project.assets) {
        if (!asset.filePath.empty() && !used.contains(id)) unused.insert(id); // Without a file: a place in a template
    }
    return unused;
}

Result<void> removeAssets(Project& project, const std::set<AssetId>& assets) {
    const AssetUse use = findAssetUse(project, assets);
    if (use.assets.empty()) {
        return Err(ErrorCode::NotFound, "The file is not in the project any more");
    }
    if (use.lockedClips > 0) {
        return Err(ErrorCode::InvalidState, "A clip of this file is on a locked track. Unlock the track first.");
    }
    DeleteClipOptions leaveGap;
    leaveGap.ripplePolicy = RipplePolicy::ForceFree;
    leaveGap.deleteLinkedClips = false;
    std::vector<std::pair<SequenceId, ClipId>> clips;
    for (const auto& [sequenceId, seq] : project.sequences) {
        for (const Track& track : seq.tracks) {
            for (const Clip& clip : track.clips) {
                if (const AssetId* id = assetOf(clip); id != nullptr && use.assets.contains(*id)) {
                    clips.emplace_back(sequenceId, clip.id);
                }
            }
        }
    }
    for (const auto& [sequenceId, clipId] : clips) {
        if (auto done = deleteClip(project, sequenceId, clipId, leaveGap); !done) return done;
    }

    // The cameras behind a removed one get another number
    for (MulticamGroup& group : project.multicams) {
        std::vector<std::optional<std::uint32_t>> now;
        std::vector<MulticamAngle> kept;
        for (const MulticamAngle& angle : group.angles) {
            if (use.assets.contains(angle.assetId)) {
                now.emplace_back();
            } else {
                now.emplace_back(static_cast<std::uint32_t>(kept.size()));
                kept.push_back(angle);
            }
        }
        if (kept.size() == group.angles.size()) continue;
        group.angles = std::move(kept);
        for (auto& [_, seq] : project.sequences) {
            for (Track& track : seq.tracks) {
                for (Clip& clip : track.clips) {
                    if (!clip.multicam.has_value() || clip.multicam->groupId != group.id) continue;
                    const std::size_t old = clip.multicam->angle;
                    if (group.angles.size() < 2 || old >= now.size() || !now[old].has_value()) {
                        clip.multicam.reset(); // An ordinary clip from now on
                    } else {
                        clip.multicam->angle = *now[old];
                    }
                }
            }
        }
    }
    std::erase_if(project.multicams, [](const MulticamGroup& g) { return g.angles.size() < 2; });
    for (const AssetId& id : use.assets) project.assets.erase(id);
    return Result<void>::ok();
}

double usedSeconds(const Project& project, const AssetId& id) {
    double end = 0.0;
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& track : seq.tracks) {
            for (const Clip& clip : track.clips) {
                if (const AssetId* shown = assetOf(clip); shown != nullptr && *shown == id) {
                    end = std::max(end, computeRequiredMatteSourceSpan(clip).end().toSecondsDouble());
                }
            }
        }
    }
    return end;
}

// ---- Files ------------------------------------------------------------------------------------

namespace {

[[nodiscard]] fs::path fromUtf8(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

[[nodiscard]] std::string toUtf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// Calls `visit(kind, path, asset)` for every path in the project. What it returns takes the place of
// the path when `ProjectType` is not const.
template <typename ProjectType, typename Visitor>
void visitFiles(ProjectType& project, const Visitor& visit) {
    constexpr bool kWrites = !std::is_const_v<ProjectType>;
    const auto one = [&](ProjectFileKind kind, auto& path, const MediaAsset* asset) {
        if (path.empty()) return;
        [[maybe_unused]] const std::optional<fs::path> other = visit(kind, path, asset);
        if constexpr (kWrites) {
            if (other.has_value()) path = *other;
        }
    };
    for (auto& [_, asset] : project.assets) {
        one(ProjectFileKind::Media, asset.filePath, &asset);
        if (asset.imageEdit.has_value()) one(ProjectFileKind::Picture, asset.imageEdit->background.picture, nullptr);
    }
    for (auto& [_, seq] : project.sequences) {
        one(ProjectFileKind::Model, seq.masterBus.denoise.modelPath, nullptr);
        for (auto& track : seq.tracks) {
            one(ProjectFileKind::Model, track.channelStrip.denoise.modelPath, nullptr);
            for (auto& transition : track.transitions) {
                const fs::path shape = fromUtf8(TransitionCatalog::readLumaMattePath(transition));
                if (shape.empty()) continue;
                [[maybe_unused]] const std::optional<fs::path> other = visit(ProjectFileKind::TransitionShape, shape, nullptr);
                if constexpr (kWrites) {
                    if (other.has_value()) TransitionCatalog::writeLumaMattePath(transition, toUtf8(*other));
                }
            }
            for (auto& clip : track.clips) {
                one(ProjectFileKind::Model, clip.audioSettings.denoise.modelPath, nullptr);
                one(ProjectFileKind::Model, clip.backgroundRemoval.modelPath, nullptr);
                one(ProjectFileKind::Cutout, clip.backgroundRemoval.matteCachePath, nullptr);
                one(ProjectFileKind::Lut, clip.colorGrade.lut.lutPath, nullptr);
                if (auto* sticker = std::get_if<StickerClipSource>(&clip.source)) {
                    one(ProjectFileKind::Sticker, sticker->filePath, nullptr);
                }
            }
        }
    }
}

[[nodiscard]] bool samePart(const fs::path& a, const fs::path& b) {
    const auto& x = a.native();
    const auto& y = b.native();
    const auto plain = [](auto c) { return c >= 'A' && c <= 'Z' ? static_cast<decltype(c)>(c + ('a' - 'A')) : c; };
    return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [&](auto c, auto d) { return plain(c) == plain(d); });
}

} // namespace

std::vector<ProjectFile> projectFiles(const Project& project) {
    std::map<fs::path, ProjectFile> files;
    visitFiles(project, [&](ProjectFileKind kind, const fs::path& path, const MediaAsset* asset) -> std::optional<fs::path> {
        ProjectFile& file = files.try_emplace(path, ProjectFile{path, kind, {}}).first->second;
        if (asset != nullptr) {
            file.kind = ProjectFileKind::Media;
            file.assets.push_back(asset->id);
        }
        return std::nullopt;
    });
    std::vector<ProjectFile> out;
    out.reserve(files.size());
    for (auto& [_, file] : files) out.push_back(std::move(file));
    return out;
}

std::set<std::string> projectFonts(const Project& project) {
    std::set<std::string> fonts;
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& track : seq.tracks) {
            for (const Clip& clip : track.clips) {
                const auto* text = std::get_if<TextClipSource>(&clip.source);
                if (text == nullptr) continue;
                fonts.insert(text->style.fontFamily);
                if (text->captionData.has_value()) fonts.insert(text->captionData->style.fontFamily);
            }
        }
    }
    fonts.erase(std::string());
    return fonts;
}

std::size_t replaceProjectFiles(Project& project, const FileMap& files) {
    std::size_t changed = 0;
    if (!files.empty()) {
        visitFiles(project, [&](ProjectFileKind, const fs::path& path, const MediaAsset*) -> std::optional<fs::path> {
            const auto it = files.find(path);
            if (it == files.end() || it->second == path) return std::nullopt;
            ++changed;
            return it->second;
        });
    }
    return changed;
}

void adoptFileTime(Project& project, const AssetId& id, std::uint64_t size, std::int64_t newTicks, const std::int64_t* oldTicks) {
    const auto adopt = [&](auto& result) {
        if (size != 0 && result.sourceFileSizeSnapshot == size &&
            (oldTicks == nullptr || result.sourceLastWriteTicksSnapshot == *oldTicks)) {
            result.sourceLastWriteTicksSnapshot = newTicks;
        }
    };
    for (auto& [_, seq] : project.sequences) {
        for (Track& track : seq.tracks) {
            for (Clip& clip : track.clips) {
                if (const AssetId* shown = assetOf(clip); shown != nullptr && *shown == id) {
                    adopt(clip.backgroundRemoval);
                    adopt(clip.stabilization);
                    adopt(clip.reframe);
                    adopt(clip.cleanup);
                    adopt(clip.objectRemoval);
                    adopt(clip.beauty);
                }
            }
        }
    }
}

fs::path pathBelow(const fs::path& file, const fs::path& folder) {
    const fs::path inside = file.lexically_normal();
    fs::path outside = folder.lexically_normal();
    if (!outside.has_filename()) outside = outside.parent_path(); // "C:/a/" is "C:/a"
    if (outside.empty()) return {};
    auto at = inside.begin();
    for (const fs::path& part : outside) {
        if (at == inside.end()) return {};
        const bool separators = part.native().find_first_not_of(fs::path("/\\").native()) == fs::path::string_type::npos;
        if (!separators && !samePart(*at, part)) return {};
        ++at;
    }
    fs::path rest;
    for (; at != inside.end(); ++at) rest /= *at;
    return rest;
}

void followMovedFolder(Project& project, const fs::path& from, const fs::path& to) {
    if (from.empty() || to.empty() || from.lexically_normal() == to.lexically_normal()) return;
    FileMap moved;
    for (const ProjectFile& file : projectFiles(project)) {
        const fs::path rest = pathBelow(file.path, from);
        std::error_code ec;
        if (!rest.empty() && fs::exists(to / rest, ec)) {
            moved.emplace(file.path, (to / rest).lexically_normal());
        }
    }
    replaceProjectFiles(project, moved);
}

} // namespace cutpro::core
