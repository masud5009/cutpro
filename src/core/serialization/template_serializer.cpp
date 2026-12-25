#include <cutpro/core/serialization/template_serializer.h>

#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/link_group.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace cutpro::core {

namespace {

using Json = nlohmann::json;

struct LocatedClipMut {
    Sequence* sequence = nullptr;
    Track* track = nullptr;
    Clip* clip = nullptr;
};

struct LocatedClipConst {
    const Sequence* sequence = nullptr;
    const Track* track = nullptr;
    const Clip* clip = nullptr;
};

[[nodiscard]] LocatedClipConst findClipAnywhere(const Project& proj,
                                                const ClipId& cid) noexcept {
    if (cid.empty()) {
        return {};
    }
    for (const auto& [_, seq] : proj.sequences) {
        for (const Track& tr : seq.tracks) {
            for (const Clip& c : tr.clips) {
                if (c.id == cid) {
                    return LocatedClipConst{&seq, &tr, &c};
                }
            }
        }
    }
    return {};
}

[[nodiscard]] LocatedClipMut findClipAnywhereMut(Project& proj, const ClipId& cid) noexcept {
    if (cid.empty()) {
        return {};
    }
    for (auto& [_, seq] : proj.sequences) {
        for (Track& tr : seq.tracks) {
            for (Clip& c : tr.clips) {
                if (c.id == cid) {
                    return LocatedClipMut{&seq, &tr, &c};
                }
            }
        }
    }
    return {};
}

[[nodiscard]] std::string slugifyTemplateId(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool prevUnderscore = false;
    for (const char ch : raw) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
            prevUnderscore = false;
        } else if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
            prevUnderscore = false;
        } else if (!prevUnderscore && !out.empty()) {
            out.push_back('_');
            prevUnderscore = true;
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? std::string("custom_template") : out;
}

[[nodiscard]] std::string computeAspectLabel(std::uint32_t w, std::uint32_t h) {
    if (w == 0 || h == 0) {
        return "16:9";
    }
    const auto r = Rational{static_cast<std::int64_t>(w), static_cast<std::int64_t>(h)};
    return std::to_string(r.num) + ":" + std::to_string(r.den);
}

[[nodiscard]] RationalTime computeSequenceTotalDuration(const Sequence& seq) {
    RationalTime maxEnd{0, seq.frameRate};
    for (const Track& tr : seq.tracks) {
        for (const Clip& c : tr.clips) {
            const RationalTime end = c.timelineRange().end();
            if (end > maxEnd) {
                maxEnd = end.rescaledTo(seq.frameRate, RoundingMode::Ceil);
            }
        }
    }
    return maxEnd;
}

} // namespace

Result<void> validateTemplateSlots(const Project& project, const TemplateManifest& manifest) {
    if (const auto dagRes = project.validateSequenceGraph(); !dagRes) {
        return dagRes;
    }

    std::unordered_set<std::string> seenSlotIds;
    std::unordered_set<ClipId> claimedClips;

    for (const PlaceholderSlot& slot : manifest.placeholders) {
        if (slot.id.empty()) {
            return Err(ErrorCode::InvalidArgument, "PlaceholderSlot id cannot be empty");
        }
        if (!seenSlotIds.insert(slot.id.value()).second) {
            return Err(ErrorCode::AlreadyExists,
                       "Duplicate PlaceholderSlot id '" + slot.id.value() + "'");
        }
        if (slot.boundClipId.empty()) {
            return Err(ErrorCode::InvalidArgument,
                       "PlaceholderSlot '" + slot.id.value() + "' has empty boundClipId");
        }

        const auto loc = findClipAnywhere(project, slot.boundClipId);
        if (loc.clip == nullptr) {
            return Err(ErrorCode::NotFound,
                       "PlaceholderSlot '" + slot.id.value() + "' references missing ClipId '" +
                           slot.boundClipId.value() + "'");
        }
        if (!std::holds_alternative<MediaClipSource>(loc.clip->source)) {
            return Err(ErrorCode::InvalidArgument,
                       "PlaceholderSlot '" + slot.id.value() + "' clip '" +
                           slot.boundClipId.value() + "' must use MediaClipSource");
        }
        if (!claimedClips.insert(slot.boundClipId).second) {
            return Err(ErrorCode::AlreadyExists,
                       "ClipId '" + slot.boundClipId.value() +
                           "' is bound to multiple PlaceholderSlots");
        }

        for (const ClipId& lcid : slot.linkedClipIds) {
            const auto lLoc = findClipAnywhere(project, lcid);
            if (lLoc.clip == nullptr) {
                return Err(ErrorCode::NotFound,
                           "PlaceholderSlot '" + slot.id.value() +
                               "' references missing linkedClipId '" + lcid.value() + "'");
            }
            if (!std::holds_alternative<MediaClipSource>(lLoc.clip->source)) {
                return Err(ErrorCode::InvalidArgument,
                           "Linked placeholder clip '" + lcid.value() +
                               "' must use MediaClipSource");
            }
        }
    }

    return Result<void>::ok();
}

Result<TemplatePackage> exportProjectToTemplate(const Project& sourceProject,
                                                TemplateManifest manifest,
                                                const std::vector<ClipId>& placeholderClipIds) {
    if (const auto dagRes = sourceProject.validateSequenceGraph(); !dagRes) {
        return Err(dagRes.error().code, dagRes.error().message);
    }

    Project pkgProj = sourceProject;
    manifest.isTemplate = true;
    if (manifest.templateName.empty()) {
        manifest.templateName =
            pkgProj.name.empty() ? std::string("Untitled Template") : pkgProj.name;
    }
    if (manifest.templateId.empty()) {
        manifest.templateId = slugifyTemplateId(manifest.templateName);
    }
    pkgProj.name = manifest.templateName;

    // Locate active (or first) sequence for aspect & totalDuration metadata
    const Sequence* primarySeq = nullptr;
    if (pkgProj.activeSequenceId.has_value()) {
        const auto it = pkgProj.sequences.find(*pkgProj.activeSequenceId);
        if (it != pkgProj.sequences.end()) {
            primarySeq = &(it->second);
        }
    }
    if (primarySeq == nullptr && !pkgProj.sequences.empty()) {
        primarySeq = &(pkgProj.sequences.begin()->second);
    }

    if (primarySeq != nullptr) {
        manifest.aspectLabel = computeAspectLabel(primarySeq->width, primarySeq->height);
        manifest.totalDuration = computeSequenceTotalDuration(*primarySeq);
    }

    // 1. Auto-generate `PlaceholderSlot`s from `placeholderClipIds` if `manifest.placeholders` is empty
    if (manifest.placeholders.empty() && !placeholderClipIds.empty()) {
        std::unordered_set<ClipId> alreadyAdded;
        std::size_t slotSeq = 1;

        for (const ClipId& cid : placeholderClipIds) {
            if (alreadyAdded.contains(cid)) {
                continue;
            }
            const auto loc = findClipAnywhere(pkgProj, cid);
            if (loc.clip == nullptr) {
                return Err(ErrorCode::NotFound,
                           "Placeholder candidate ClipId '" + cid.value() + "' not found");
            }
            if (!std::holds_alternative<MediaClipSource>(loc.clip->source)) {
                return Err(ErrorCode::InvalidArgument,
                           "Placeholder candidate ClipId '" + cid.value() +
                               "' must be a MediaClipSource clip");
            }

            PlaceholderSlot slot;
            slot.id = PlaceholderId{"slot_" + std::to_string(slotSeq)};
            slot.label = loc.clip->name.empty() ? ("Clip " + std::to_string(slotSeq))
                                                : loc.clip->name;
            slot.boundClipId = cid;
            slot.targetDuration = loc.clip->duration;
            slot.aspectRatioHint =
                (loc.sequence != nullptr && loc.sequence->width > 0 && loc.sequence->height > 0)
                    ? Rational{static_cast<std::int64_t>(loc.sequence->width),
                               static_cast<std::int64_t>(loc.sequence->height)}
                    : Rational{16, 9};
            slot.expectedMediaType =
                (loc.track != nullptr && loc.track->type == TrackType::Audio)
                    ? PlaceholderMediaType::Audio
                    : PlaceholderMediaType::Video;
            slot.filled = false;

            alreadyAdded.insert(cid);

            if (loc.clip->linkGroupId.has_value() && loc.sequence != nullptr) {
                const auto groupMembers =
                    findClipsInLinkGroup(*loc.sequence, *loc.clip->linkGroupId);
                for (const ClipLocation& member : groupMembers) {
                    if (member.clipId != cid) {
                        const auto mLoc = findClipAnywhere(pkgProj, member.clipId);
                        if (mLoc.clip != nullptr &&
                            std::holds_alternative<MediaClipSource>(mLoc.clip->source)) {
                            slot.linkedClipIds.push_back(member.clipId);
                            alreadyAdded.insert(member.clipId);
                        }
                    }
                }
            }

            manifest.placeholders.push_back(std::move(slot));
            ++slotSeq;
        }
    } else {
        // Normalize caller-provided slots (`filled = false`, auto-discover linked partners if omitted)
        for (PlaceholderSlot& slot : manifest.placeholders) {
            slot.filled = false;
            const auto loc = findClipAnywhere(pkgProj, slot.boundClipId);
            if (loc.clip != nullptr) {
                if (slot.targetDuration.value() <= 0) {
                    slot.targetDuration = loc.clip->duration;
                }
                if (slot.linkedClipIds.empty() && loc.clip->linkGroupId.has_value() &&
                    loc.sequence != nullptr) {
                    const auto groupMembers =
                        findClipsInLinkGroup(*loc.sequence, *loc.clip->linkGroupId);
                    for (const ClipLocation& member : groupMembers) {
                        if (member.clipId != slot.boundClipId) {
                            const auto mLoc = findClipAnywhere(pkgProj, member.clipId);
                            if (mLoc.clip != nullptr &&
                                std::holds_alternative<MediaClipSource>(mLoc.clip->source)) {
                                slot.linkedClipIds.push_back(member.clipId);
                            }
                        }
                    }
                }
            }
        }
    }

    if (const auto slotCheck = validateTemplateSlots(pkgProj, manifest); !slotCheck) {
        return Err(slotCheck.error().code, slotCheck.error().message);
    }

    // 2. Create dedicated path-stripped placeholder `MediaAsset`s per slot (`filePath = ""`, `proxy = {}`)
    for (const PlaceholderSlot& slot : manifest.placeholders) {
        auto primaryMut = findClipAnywhereMut(pkgProj, slot.boundClipId);
        if (primaryMut.clip == nullptr) {
            continue;
        }
        const auto& oldMediaSrc = std::get<MediaClipSource>(primaryMut.clip->source);
        const auto oldAssetIt = pkgProj.assets.find(oldMediaSrc.assetId);

        const AssetId placeholderAid{"placeholder_" + slot.id.value()};
        MediaAsset phAsset;
        if (oldAssetIt != pkgProj.assets.end()) {
            phAsset = oldAssetIt->second;
        } else {
            const Rational fps =
                (primaryMut.sequence != nullptr) ? primaryMut.sequence->frameRate : kRate30;
            const std::uint32_t w =
                (primaryMut.sequence != nullptr) ? primaryMut.sequence->width : 1920U;
            const std::uint32_t h =
                (primaryMut.sequence != nullptr) ? primaryMut.sequence->height : 1080U;
            phAsset.kind = (slot.expectedMediaType == PlaceholderMediaType::Audio)
                               ? MediaKind::Audio
                               : MediaKind::VideoAudio;
            phAsset.duration = primaryMut.clip->duration;
            if (phAsset.kind != MediaKind::Audio) {
                phAsset.video = VideoStreamInfo{
                    w, h, fps, false, "nv12", "placeholder", ColorSpace::bt709Limited()};
            }
            phAsset.audio = AudioStreamInfo{48000, 2, "placeholder"};
        }

        phAsset.id = placeholderAid;
        phAsset.name = "[Placeholder] " + slot.label;
        phAsset.filePath.clear(); // Strictly strip local user filesystem path!
        phAsset.proxy = ProxyInfo{};
        phAsset.beats.reset(); // Belong to the removed media
        phAsset.licenseNote.clear();
        phAsset.imageEdit.reset();
        phAsset.inputColorProfile = InputColorProfile::Auto;
        if (phAsset.video.has_value()) {
            phAsset.video->detectedColorProfile = InputColorProfile::Rec709;
        }

        // Ensure placeholder asset duration covers `sourceIn + clipSourceSpan` cleanly
        const double rate = primaryMut.clip->timeRemap.isFreezeFrame()
                                ? 1.0
                                : std::max(0.1, primaryMut.clip->timeRemap.rate);
        const Rational fps = primaryMut.clip->duration.rate();
        const double neededSec = primaryMut.clip->sourceIn.toSecondsDouble() +
                                 primaryMut.clip->duration.toSecondsDouble() * rate + 1.0;
        const auto neededTicks =
            static_cast<std::int64_t>(std::ceil(neededSec * fps.toDouble()));
        const RationalTime minDur{std::max<std::int64_t>(1, neededTicks), fps};
        if (phAsset.duration < minDur) {
            phAsset.duration = minDur;
        }

        pkgProj.assets[placeholderAid] = std::move(phAsset);
        primaryMut.clip->source = MediaClipSource{placeholderAid};

        for (const ClipId& lcid : slot.linkedClipIds) {
            auto linkedMut = findClipAnywhereMut(pkgProj, lcid);
            if (linkedMut.clip != nullptr &&
                std::holds_alternative<MediaClipSource>(linkedMut.clip->source)) {
                linkedMut.clip->source = MediaClipSource{placeholderAid};
            }
        }
    }

    // 3. Prune any unreferenced `MediaAsset`s so unused local file paths never leak into `.cptpl`,
    //    and strip local proxy cache paths on any remaining non-placeholder assets.
    std::unordered_set<AssetId> referencedAssets;
    pkgProj.multicams.clear();
    pkgProj.mediaFolders.clear();
    for (auto& [_, seq] : pkgProj.sequences) {
        seq.masterBus.denoise.modelPath.clear();
        for (Track& tr : seq.tracks) {
            tr.channelStrip.denoise.modelPath.clear();
            for (Transition& transition : tr.transitions) {
                // `custom_luma_wipe` falls back to a linear gradient until a new matte is picked
                TransitionCatalog::writeLumaMattePath(transition, {});
            }
            for (Clip& c : tr.clips) {
                c.multicam.reset(); // The recordings do not travel with a template
                // Strip local `.onnx` / `.cpmt` / absolute `.cube` LUT filesystem paths on template export
                c.audioSettings.denoise.modelPath.clear();
                c.backgroundRemoval.modelPath.clear();
                c.backgroundRemoval.matteCachePath.clear();
                c.backgroundRemoval.matteCacheKey.clear();
                c.backgroundRemoval.sourceFileSizeSnapshot = 0;
                c.backgroundRemoval.sourceLastWriteTicksSnapshot = 0;
                c.stabilization.sourceFileSizeSnapshot = 0;
                c.stabilization.sourceLastWriteTicksSnapshot = 0;
                c.stabilization.samples.clear();
                c.stabilization.enabled = false;
                c.reframe = c.reframe.choicesOnly();
                c.cleanup = c.cleanup.choicesOnly();
                c.objectRemoval = c.objectRemoval.choicesOnly();
                c.beauty = c.beauty.choicesOnly();
                c.follow.reset(); // The keyframes stay, the object they followed does not
                if (c.colorGrade.lut.lutPath.is_absolute()) {
                    c.colorGrade.lut.lutPath.clear();
                    c.colorGrade.lut.enabled = false;
                }
                if (const auto* ms = std::get_if<MediaClipSource>(&c.source)) {
                    referencedAssets.insert(ms->assetId);
                } else if (const auto* ss = std::get_if<StickerClipSource>(&c.source)) {
                    if (!ss->stickerAssetId.empty()) {
                        referencedAssets.insert(ss->stickerAssetId);
                    }
                }
            }
        }
    }

    for (auto it = pkgProj.assets.begin(); it != pkgProj.assets.end();) {
        if (!referencedAssets.contains(it->first)) {
            it = pkgProj.assets.erase(it);
        } else {
            it->second.proxy = ProxyInfo{};
            it->second.imageEdit.reset(); // Names the original and other local files
            it->second.folderId = MediaFolderId{};
            if (it->second.video.has_value()) {
                it->second.video->detectedColorProfile = InputColorProfile::Rec709;
            }
            ++it;
        }
    }

    pkgProj.templateManifest = manifest;

    TemplatePackage pkg;
    pkg.schemaVersion = currentSchemaVersion();
    pkg.manifest = std::move(manifest);
    pkg.templateProject = std::move(pkgProj);
    return pkg;
}

Result<Project> instantiateTemplate(const TemplatePackage& pkg, std::string projectNameOverride) {
    if (const auto valid = validateTemplateSlots(pkg.templateProject, pkg.manifest); !valid) {
        return Err(valid.error().code, valid.error().message);
    }

    Project proj = pkg.templateProject;
    proj.templateManifest = pkg.manifest;
    proj.templateManifest.isTemplate = true;
    for (PlaceholderSlot& s : proj.templateManifest.placeholders) {
        // Mark unfilled if backing asset has empty filePath
        const auto loc = findClipAnywhere(proj, s.boundClipId);
        if (loc.clip != nullptr) {
            const auto& ms = std::get<MediaClipSource>(loc.clip->source);
            const auto aIt = proj.assets.find(ms.assetId);
            if (aIt == proj.assets.end() || aIt->second.filePath.empty()) {
                s.filled = false;
            }
        }
    }

    if (!projectNameOverride.empty()) {
        proj.name = std::move(projectNameOverride);
    } else if (!pkg.manifest.templateName.empty()) {
        proj.name = pkg.manifest.templateName;
    }
    return proj;
}

Result<std::string> serializeTemplateToJson(const TemplatePackage& pkg, int indent) {
    if (pkg.schemaVersion < 1 || pkg.schemaVersion > currentSchemaVersion()) {
        return Err(ErrorCode::UnsupportedSchemaVersion,
                   "Unsupported TemplatePackage schemaVersion " +
                       std::to_string(pkg.schemaVersion));
    }

    Project syncedProject = pkg.templateProject;
    syncedProject.templateManifest = pkg.manifest;
    syncedProject.templateManifest.isTemplate = true;

    if (const auto valid = validateTemplateSlots(syncedProject, syncedProject.templateManifest);
        !valid) {
        return Err(valid.error().code, valid.error().message);
    }

    const auto projJsonStr = serializeProjectToJson(syncedProject, -1);
    if (!projJsonStr) {
        return Err(projJsonStr.error().code, projJsonStr.error().message);
    }

    try {
        Json projObj = Json::parse(projJsonStr.value());
        Json manifestObj = projObj.at("templateManifest");
        const Json root{
            {"format", std::string(TemplatePackage::kFormatHeader)},
            {"schemaVersion", pkg.schemaVersion},
            {"manifest", std::move(manifestObj)},
            {"project", std::move(projObj)},
        };
        return root.dump(indent);
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError,
                   std::string("Template JSON serialization error: ") + ex.what());
    }
}

Result<TemplatePackage> deserializeTemplateFromJson(std::string_view jsonText) {
    if (jsonText.empty()) {
        return Err(ErrorCode::ParseError, "Template JSON input is empty");
    }

    Json root;
    try {
        root = Json::parse(jsonText.begin(), jsonText.end());
    } catch (const Json::parse_error& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed Template JSON: ") + ex.what());
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("Template JSON error: ") + ex.what());
    }

    if (!root.is_object()) {
        return Err(ErrorCode::ParseError, "Template JSON root must be an object");
    }

    const auto fmtIt = root.find("format");
    if (fmtIt == root.end() || !fmtIt->is_string()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Missing required string field 'format' in TemplatePackage");
    }
    if (fmtIt->get<std::string>() != TemplatePackage::kFormatHeader) {
        return Err(ErrorCode::InvalidArgument,
                   "Invalid template format header '" + fmtIt->get<std::string>() +
                       "' (expected 'cutpro-template')");
    }

    const auto verIt = root.find("schemaVersion");
    if (verIt == root.end() || !verIt->is_number_integer()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Missing required integer field 'schemaVersion' in TemplatePackage");
    }
    const int ver = verIt->get<int>();
    if (ver < 1 || ver > currentSchemaVersion()) {
        return Err(ErrorCode::UnsupportedSchemaVersion,
                   "Unsupported TemplatePackage schemaVersion " + std::to_string(ver));
    }

    const auto projIt = root.find("project");
    if (projIt == root.end() || !projIt->is_object()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Missing required object field 'project' in TemplatePackage");
    }

    Json projCopy = *projIt;
    if (const auto manIt = root.find("manifest"); manIt != root.end() && manIt->is_object()) {
        projCopy["templateManifest"] = *manIt;
    }

    auto projRes = deserializeProjectFromJson(projCopy.dump());
    if (!projRes) {
        return Err(projRes.error().code, projRes.error().message);
    }

    Project loadedProj = std::move(projRes.value());
    loadedProj.templateManifest.isTemplate = true;

    if (const auto slotCheck = validateTemplateSlots(loadedProj, loadedProj.templateManifest);
        !slotCheck) {
        return Err(slotCheck.error().code, slotCheck.error().message);
    }

    TemplatePackage pkg;
    pkg.schemaVersion = ver;
    pkg.manifest = loadedProj.templateManifest;
    pkg.templateProject = std::move(loadedProj);
    return pkg;
}

Result<void> saveTemplateToFile(const TemplatePackage& pkg,
                                const std::filesystem::path& filePath,
                                int indent) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Target template file path cannot be empty");
    }

    const auto jsonRes = serializeTemplateToJson(pkg, indent);
    if (!jsonRes) {
        return Err(jsonRes.error().code, jsonRes.error().message);
    }

    std::error_code ec;
    const std::filesystem::path parentDir = filePath.parent_path();
    if (!parentDir.empty()) {
        std::filesystem::create_directories(parentDir, ec);
        if (ec) {
            return Err(ErrorCode::IoError,
                       "Failed to create parent directory for template save: " + ec.message());
        }
    }

    static std::atomic<std::uint64_t> sTempSeq{0};
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t seq = sTempSeq.fetch_add(1, std::memory_order_relaxed);

    std::filesystem::path tempPath = filePath;
    tempPath += ".tmp." + std::to_string(ticks) + "_" + std::to_string(seq);

    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return Err(ErrorCode::IoError, "Failed to open temporary file for template save");
        }
        const std::string& payload = jsonRes.value();
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tempPath, ec);
            return Err(ErrorCode::IoError, "Failed while writing template data to temp file");
        }
    }

    std::filesystem::rename(tempPath, filePath, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tempPath, rmEc);
        return Err(ErrorCode::IoError,
                   "Atomic rename failed while saving template file: " + ec.message());
    }

    return Result<void>::ok();
}

Result<TemplatePackage> loadTemplateFromFile(const std::filesystem::path& filePath) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Template file path cannot be empty");
    }

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::IoError, "Could not open template file for reading");
    }

    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        return Err(ErrorCode::IoError, "I/O error while reading template file");
    }

    return deserializeTemplateFromJson(oss.str());
}

std::vector<TemplatePackage> buildBuiltInStarterTemplates() {
    std::vector<TemplatePackage> out;
    out.reserve(3);

    auto makeDummyAvAsset = [](const char* id, std::uint32_t w, std::uint32_t h, int frames) {
        MediaAsset a;
        a.id = AssetId{id};
        a.name = id;
        a.kind = MediaKind::VideoAudio;
        a.duration = RationalTime{frames, kRate30};
        a.video = VideoStreamInfo{w, h, kRate30, false, "nv12", "placeholder", ColorSpace::bt709Limited()};
        a.audio = AudioStreamInfo{48000, 2, "placeholder"};
        return a;
    };

    // 1. `reels_opener_9x16` (1080x1920, 6.0s, 3 slots + transitions + filters + SlideUp title)
    {
        Project p;
        p.name = "Reels Opener 9:16";
        p.assets.emplace(AssetId{"src_reel"}, makeDummyAvAsset("src_reel", 1080, 1920, 180));

        Sequence seq;
        seq.id = SequenceId{"seq_main"};
        seq.name = "Reels 9:16";
        seq.width = 1080;
        seq.height = 1920;
        seq.aspectLabel = "9:16";
        seq.frameRate = kRate30;
        seq.sampleRate = 48000;

        Track v1;
        v1.id = TrackId{"v1"};
        v1.name = "V1  •  Main Video";
        v1.type = TrackType::Video;

        Clip c1;
        c1.id = ClipId{"c_hook"};
        c1.name = "Hook Clip";
        c1.source = MediaClipSource{AssetId{"src_reel"}};
        c1.timelineStart = RationalTime{0, kRate30};
        c1.duration = RationalTime{60, kRate30};
        FilterPresetCatalog::setOrUpdateClipFilter(c1, "vivid_pop", 0.85f, true);

        Clip c2 = c1;
        c2.id = ClipId{"c_action"};
        c2.name = "Action B-Roll";
        c2.timelineStart = RationalTime{60, kRate30};
        FilterPresetCatalog::setOrUpdateClipFilter(c2, "golden_hour", 0.80f, true);

        Clip c3 = c1;
        c3.id = ClipId{"c_outro"};
        c3.name = "Outro Shot";
        c3.timelineStart = RationalTime{120, kRate30};
        FilterPresetCatalog::setOrUpdateClipFilter(c3, "vivid_pop", 0.85f, true);

        v1.clips = {c1, c2, c3};

        Transition t1;
        t1.id = TransitionId{"tr_reel_1"};
        t1.fromClipId = c1.id;
        t1.toClipId = c2.id;
        t1.alignment = CutAlignment::Center;
        t1.duration = RationalTime{12, kRate30};
        if (const auto* sp = TransitionCatalog::findTransition("zoom_in")) {
            TransitionCatalog::applyDefaultParameters(t1, *sp);
        }

        Transition t2;
        t2.id = TransitionId{"tr_reel_2"};
        t2.fromClipId = c2.id;
        t2.toClipId = c3.id;
        t2.alignment = CutAlignment::Center;
        t2.duration = RationalTime{12, kRate30};
        if (const auto* sp = TransitionCatalog::findTransition("wipe_up")) {
            TransitionCatalog::applyDefaultParameters(t2, *sp);
        }
        v1.transitions = {t1, t2};

        Track v2;
        v2.id = TrackId{"v2"};
        v2.name = "V2  •  Title Overlay";
        v2.type = TrackType::Video;

        TextClipSource titleSrc;
        titleSrc.text = "NEW REEL DROP";
        titleSrc.style.fontFamily = "Segoe UI";
        titleSrc.style.fontSize = 84.0f;
        titleSrc.style.bold = true;
        titleSrc.style.fillColor = ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
        titleSrc.style.backgroundBox =
            TextBoxStyle{true, ColorRGBA{0.15f, 0.25f, 0.90f, 0.88f}, 28.0f, 14.0f, 14.0f};
        titleSrc.inAnimation =
            TextInOutAnimation{TextInOutAnimationType::SlideUp, RationalTime{15, kRate30}};
        titleSrc.outAnimation =
            TextInOutAnimation{TextInOutAnimationType::Fade, RationalTime{12, kRate30}};

        Clip titleClip;
        titleClip.id = ClipId{"c_reel_title"};
        titleClip.name = "Reel Headline";
        titleClip.source = titleSrc;
        titleClip.timelineStart = RationalTime{6, kRate30};
        titleClip.duration = RationalTime{120, kRate30};
        titleClip.transform.position.setStaticValue(Vec2{0.0f, -0.28f});
        v2.clips.push_back(titleClip);

        Track a1;
        a1.id = TrackId{"a1"};
        a1.name = "A1  •  Main Audio";
        a1.type = TrackType::Audio;

        seq.tracks = {v1, v2, a1};
        p.activeSequenceId = seq.id;
        p.sequences.emplace(seq.id, seq);

        TemplateManifest man;
        man.templateId = "reels_opener_9x16";
        man.templateName = "Reels Opener 9:16";
        man.author = "CutPro Studio";
        man.category = "Social / Reels";
        man.description = "Vertical 9:16 fast opener with Zoom/Wipe transitions, Vivid Pop look, and animated headline.";
        man.tags = {"vertical", "reels", "shorts", "9:16"};
        man.placeholders = {
            PlaceholderSlot{PlaceholderId{"slot_hook"},
                            "Hook Clip",
                            ClipId{"c_hook"},
                            RationalTime{60, kRate30},
                            Rational{9, 16},
                            {},
                            PlaceholderMediaType::Video,
                            "Eye-catching opener"},
            PlaceholderSlot{PlaceholderId{"slot_action"},
                            "Action B-Roll",
                            ClipId{"c_action"},
                            RationalTime{60, kRate30},
                            Rational{9, 16},
                            {},
                            PlaceholderMediaType::Video,
                            "Dynamic highlight"},
            PlaceholderSlot{PlaceholderId{"slot_outro"},
                            "Outro Shot",
                            ClipId{"c_outro"},
                            RationalTime{60, kRate30},
                            Rational{9, 16},
                            {},
                            PlaceholderMediaType::Video,
                            "Closing call-to-action"},
        };

        if (auto pkg = exportProjectToTemplate(p, std::move(man)); pkg.hasValue()) {
            out.push_back(std::move(pkg.value()));
        }
    }

    // 2. `youtube_intro_16x9` (1920x1080, 6.0s, 2 linked A/V slots + PopZoom title + built-in sticker)
    {
        Project p;
        p.name = "YouTube Intro 16:9";
        p.assets.emplace(AssetId{"src_yt"}, makeDummyAvAsset("src_yt", 1920, 1080, 180));

        Sequence seq;
        seq.id = SequenceId{"seq_main"};
        seq.name = "YouTube 16:9";
        seq.width = 1920;
        seq.height = 1080;
        seq.frameRate = kRate30;
        seq.sampleRate = 48000;

        Track v1;
        v1.id = TrackId{"v1"};
        v1.name = "V1  •  Main Video";
        v1.type = TrackType::Video;

        Track a1;
        a1.id = TrackId{"a1"};
        a1.name = "A1  •  Main Audio";
        a1.type = TrackType::Audio;

        Clip vA;
        vA.id = ClipId{"v_yt_1"};
        vA.name = "Opening Footage";
        vA.source = MediaClipSource{AssetId{"src_yt"}};
        vA.timelineStart = RationalTime{0, kRate30};
        vA.duration = RationalTime{90, kRate30};
        vA.linkGroupId = LinkGroupId{"lg_yt_1"};
        FilterPresetCatalog::setOrUpdateClipFilter(vA, "clarity_punch", 0.70f, true);

        Clip aA = vA;
        aA.id = ClipId{"a_yt_1"};
        aA.effects.clear();
        aA.audioSettings.fadeInDuration = RationalTime{10, kRate30};

        Clip vB = vA;
        vB.id = ClipId{"v_yt_2"};
        vB.name = "Channel Highlight";
        vB.timelineStart = RationalTime{90, kRate30};
        vB.linkGroupId = LinkGroupId{"lg_yt_2"};

        Clip aB = vB;
        aB.id = ClipId{"a_yt_2"};
        aB.effects.clear();
        aB.audioSettings.fadeOutDuration = RationalTime{15, kRate30};

        v1.clips = {vA, vB};
        a1.clips = {aA, aB};

        Transition tr;
        tr.id = TransitionId{"tr_yt_dissolve"};
        tr.fromClipId = vA.id;
        tr.toClipId = vB.id;
        tr.alignment = CutAlignment::Center;
        tr.duration = RationalTime{18, kRate30};
        if (const auto* sp = TransitionCatalog::findTransition("cross_dissolve")) {
            TransitionCatalog::applyDefaultParameters(tr, *sp);
        }
        v1.transitions = {tr};

        Track v2;
        v2.id = TrackId{"v2"};
        v2.name = "V2  •  Lower Third";
        v2.type = TrackType::Video;

        TextClipSource titleSrc;
        titleSrc.text = "SUBSCRIBE & WATCH";
        titleSrc.style.fontFamily = "Segoe UI";
        titleSrc.style.fontSize = 72.0f;
        titleSrc.style.bold = true;
        titleSrc.style.fillColor = ColorRGBA{1.0f, 0.95f, 0.2f, 1.0f};
        titleSrc.style.shadow =
            TextShadowStyle{true, ColorRGBA{0.0f, 0.0f, 0.0f, 0.80f}, 4.0f, 4.0f, 6.0f};
        titleSrc.style.backgroundBox =
            TextBoxStyle{true, ColorRGBA{0.08f, 0.10f, 0.16f, 0.85f}, 26.0f, 12.0f, 10.0f};
        titleSrc.inAnimation =
            TextInOutAnimation{TextInOutAnimationType::PopZoom, RationalTime{15, kRate30}};
        titleSrc.loopAnimation =
            TextLoopAnimation{TextLoopAnimationType::Pulse, RationalTime{45, kRate30}};

        Clip titleClip;
        titleClip.id = ClipId{"c_yt_title"};
        titleClip.name = "Subscribe Title";
        titleClip.source = titleSrc;
        titleClip.timelineStart = RationalTime{10, kRate30};
        titleClip.duration = RationalTime{150, kRate30};
        titleClip.transform.position.setStaticValue(Vec2{0.0f, 0.28f});
        v2.clips.push_back(titleClip);

        Track v3;
        v3.id = TrackId{"v3"};
        v3.name = "V3  •  Sticker Badge";
        v3.type = TrackType::Video;

        StickerClipSource stkSrc;
        stkSrc.stickerId = "builtin:star_burst";
        Clip stkClip;
        stkClip.id = ClipId{"c_yt_sticker"};
        stkClip.name = "Star Badge";
        stkClip.source = stkSrc;
        stkClip.timelineStart = RationalTime{15, kRate30};
        stkClip.duration = RationalTime{140, kRate30};
        stkClip.transform.position.setStaticValue(Vec2{0.36f, -0.32f});
        v3.clips.push_back(stkClip);

        seq.tracks = {v1, v2, v3, a1};
        p.activeSequenceId = seq.id;
        p.sequences.emplace(seq.id, seq);

        TemplateManifest man;
        man.templateId = "youtube_intro_16x9";
        man.templateName = "YouTube Intro 16:9";
        man.author = "CutPro Studio";
        man.category = "YouTube";
        man.description = "Widescreen 16:9 channel opener with linked A/V slots, Pop Zoom lower-third, and Star badge.";
        man.tags = {"youtube", "intro", "16:9", "widescreen"};
        man.placeholders = {
            PlaceholderSlot{PlaceholderId{"slot_intro_a"},
                            "Opening Footage",
                            ClipId{"v_yt_1"},
                            RationalTime{90, kRate30},
                            Rational{16, 9},
                            {ClipId{"a_yt_1"}},
                            PlaceholderMediaType::Video,
                            "3.0s intro clip"},
            PlaceholderSlot{PlaceholderId{"slot_intro_b"},
                            "Channel Highlight",
                            ClipId{"v_yt_2"},
                            RationalTime{90, kRate30},
                            Rational{16, 9},
                            {ClipId{"a_yt_2"}},
                            PlaceholderMediaType::Video,
                            "3.0s main highlight"},
        };

        if (auto pkg = exportProjectToTemplate(p, std::move(man)); pkg.hasValue()) {
            out.push_back(std::move(pkg.value()));
        }
    }

    // 3. `promo_beat_cut_16x9` (1920x1080, 4.5s, 3 fast-cut slots + Teal & Orange + Slide/Blur transitions)
    {
        Project p;
        p.name = "Promo Beat Cut 16:9";
        p.assets.emplace(AssetId{"src_promo"}, makeDummyAvAsset("src_promo", 1920, 1080, 150));

        Sequence seq;
        seq.id = SequenceId{"seq_main"};
        seq.name = "Promo 16:9";
        seq.width = 1920;
        seq.height = 1080;
        seq.frameRate = kRate30;
        seq.sampleRate = 48000;

        Track v1;
        v1.id = TrackId{"v1"};
        v1.name = "V1  •  Beat Cuts";
        v1.type = TrackType::Video;

        Clip b1;
        b1.id = ClipId{"c_beat_1"};
        b1.name = "Beat Cut 1";
        b1.source = MediaClipSource{AssetId{"src_promo"}};
        b1.timelineStart = RationalTime{0, kRate30};
        b1.duration = RationalTime{45, kRate30};
        FilterPresetCatalog::setOrUpdateClipFilter(b1, "teal_orange", 0.90f, true);

        Clip b2 = b1;
        b2.id = ClipId{"c_beat_2"};
        b2.name = "Beat Cut 2";
        b2.timelineStart = RationalTime{45, kRate30};

        Clip b3 = b1;
        b3.id = ClipId{"c_beat_3"};
        b3.name = "Beat Cut 3";
        b3.timelineStart = RationalTime{90, kRate30};

        v1.clips = {b1, b2, b3};

        Transition tr1;
        tr1.id = TransitionId{"tr_beat_1"};
        tr1.fromClipId = b1.id;
        tr1.toClipId = b2.id;
        tr1.alignment = CutAlignment::Center;
        tr1.duration = RationalTime{10, kRate30};
        if (const auto* sp = TransitionCatalog::findTransition("slide_left")) {
            TransitionCatalog::applyDefaultParameters(tr1, *sp);
        }

        Transition tr2;
        tr2.id = TransitionId{"tr_beat_2"};
        tr2.fromClipId = b2.id;
        tr2.toClipId = b3.id;
        tr2.alignment = CutAlignment::Center;
        tr2.duration = RationalTime{10, kRate30};
        if (const auto* sp = TransitionCatalog::findTransition("blur_dissolve")) {
            TransitionCatalog::applyDefaultParameters(tr2, *sp);
        }
        v1.transitions = {tr1, tr2};

        Track v2;
        v2.id = TrackId{"v2"};
        v2.name = "V2  •  Promo Title";
        v2.type = TrackType::Video;

        TextClipSource titleSrc;
        titleSrc.text = "LIMITED LAUNCH";
        titleSrc.style.fontFamily = "Segoe UI";
        titleSrc.style.fontSize = 76.0f;
        titleSrc.style.bold = true;
        titleSrc.style.fillColor = ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
        titleSrc.style.backgroundBox =
            TextBoxStyle{true, ColorRGBA{0.85f, 0.25f, 0.10f, 0.90f}, 24.0f, 12.0f, 8.0f};
        titleSrc.inAnimation =
            TextInOutAnimation{TextInOutAnimationType::Typewriter, RationalTime{20, kRate30}};
        titleSrc.outAnimation =
            TextInOutAnimation{TextInOutAnimationType::Fade, RationalTime{10, kRate30}};

        Clip titleClip;
        titleClip.id = ClipId{"c_promo_title"};
        titleClip.name = "Promo Headline";
        titleClip.source = titleSrc;
        titleClip.timelineStart = RationalTime{5, kRate30};
        titleClip.duration = RationalTime{120, kRate30};
        titleClip.transform.position.setStaticValue(Vec2{0.0f, -0.30f});
        v2.clips.push_back(titleClip);

        Track a1;
        a1.id = TrackId{"a1"};
        a1.name = "A1  •  Music Track";
        a1.type = TrackType::Audio;

        seq.tracks = {v1, v2, a1};
        p.activeSequenceId = seq.id;
        p.sequences.emplace(seq.id, seq);

        TemplateManifest man;
        man.templateId = "promo_beat_cut_16x9";
        man.templateName = "Promo Beat Cut 16:9";
        man.author = "CutPro Studio";
        man.category = "Promo";
        man.description = "Fast 1.5s beat-cut montage with Teal & Orange grade, Slide/Blur transitions, and Typewriter title.";
        man.tags = {"promo", "commercial", "fast", "16:9"};
        man.placeholders = {
            PlaceholderSlot{PlaceholderId{"slot_beat_1"},
                            "Beat Cut 1",
                            ClipId{"c_beat_1"},
                            RationalTime{45, kRate30},
                            Rational{16, 9},
                            {},
                            PlaceholderMediaType::Video,
                            "Product reveal"},
            PlaceholderSlot{PlaceholderId{"slot_beat_2"},
                            "Beat Cut 2",
                            ClipId{"c_beat_2"},
                            RationalTime{45, kRate30},
                            Rational{16, 9},
                            {},
                            PlaceholderMediaType::Video,
                            "Detail close-up"},
            PlaceholderSlot{PlaceholderId{"slot_beat_3"},
                            "Beat Cut 3",
                            ClipId{"c_beat_3"},
                            RationalTime{45, kRate30},
                            Rational{16, 9},
                            {},
                            PlaceholderMediaType::Video,
                            "Hero finish"},
        };

        if (auto pkg = exportProjectToTemplate(p, std::move(man)); pkg.hasValue()) {
            out.push_back(std::move(pkg.value()));
        }
    }

    return out;
}

} // namespace cutpro::core
