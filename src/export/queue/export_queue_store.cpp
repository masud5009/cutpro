#include <cutpro/export/queue/export_queue_store.h>

#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/serialization/project_serializer.h>
#include "../pipeline/mux_util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <system_error>
#include <unordered_map>

namespace cutpro::export_engine {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path utf8ToPath(std::string_view sv) {
    std::u8string u8;
    u8.reserve(sv.size());
    for (const char ch : sv) {
        u8.push_back(static_cast<char8_t>(ch));
    }
    return fs::path(u8);
}

[[nodiscard]] std::string containerToStr(ExportContainer c) noexcept {
    switch (c) {
        case ExportContainer::Wav: return "wav";
        case ExportContainer::M4a: return "m4a";
        case ExportContainer::Mov: return "mov";
        case ExportContainer::Mp4:
        default: return "mp4";
    }
}

[[nodiscard]] std::optional<ExportContainer> strToContainer(std::string_view s) noexcept {
    if (s == "mp4") return ExportContainer::Mp4;
    if (s == "mov") return ExportContainer::Mov;
    if (s == "m4a") return ExportContainer::M4a;
    if (s == "wav") return ExportContainer::Wav;
    return std::nullopt;
}

[[nodiscard]] std::string vcodecToStr(VideoCodecPreference c) noexcept {
    switch (c) {
        case VideoCodecPreference::H264: return "h264";
        case VideoCodecPreference::Hevc: return "hevc";
        case VideoCodecPreference::None: return "none";
        case VideoCodecPreference::ProRes: return "prores";
        case VideoCodecPreference::Av1: return "av1";
    }
    return "h264";
}

[[nodiscard]] std::optional<VideoCodecPreference> strToVcodec(std::string_view s) noexcept {
    if (s == "h264") return VideoCodecPreference::H264;
    if (s == "hevc") return VideoCodecPreference::Hevc;
    if (s == "none") return VideoCodecPreference::None;
    if (s == "prores") return VideoCodecPreference::ProRes;
    if (s == "av1") return VideoCodecPreference::Av1;
    return std::nullopt;
}

[[nodiscard]] std::string acodecToStr(AudioCodecPreference c) noexcept {
    switch (c) {
        case AudioCodecPreference::Aac: return "aac";
        case AudioCodecPreference::PcmS16Le: return "pcm_s16le";
        case AudioCodecPreference::None: return "none";
    }
    return "aac";
}

[[nodiscard]] std::optional<AudioCodecPreference> strToAcodec(std::string_view s) noexcept {
    if (s == "aac") return AudioCodecPreference::Aac;
    if (s == "pcm_s16le") return AudioCodecPreference::PcmS16Le;
    if (s == "none") return AudioCodecPreference::None;
    return std::nullopt;
}

[[nodiscard]] std::string rateModeToStr(RateMode m) noexcept {
    switch (m) {
        case RateMode::Quality: return "quality";
        case RateMode::Bitrate: return "bitrate";
        case RateMode::FileSize: return "size";
    }
    return "quality";
}

[[nodiscard]] std::optional<RateMode> strToRateMode(std::string_view s) noexcept {
    if (s == "quality") return RateMode::Quality;
    if (s == "bitrate") return RateMode::Bitrate;
    if (s == "size") return RateMode::FileSize;
    return std::nullopt;
}

[[nodiscard]] std::string stateToStr(ExportQueueState st) noexcept {
    switch (st) {
        case ExportQueueState::Waiting: return "waiting";
        case ExportQueueState::Working: return "working";
        case ExportQueueState::Completed: return "completed";
        case ExportQueueState::Failed: return "failed";
        case ExportQueueState::Cancelled: return "cancelled";
        case ExportQueueState::Interrupted: return "interrupted";
    }
    return "waiting";
}

[[nodiscard]] std::optional<ExportQueueState> strToState(std::string_view s) noexcept {
    if (s == "waiting") return ExportQueueState::Waiting;
    if (s == "working") return ExportQueueState::Working;
    if (s == "completed") return ExportQueueState::Completed;
    if (s == "failed") return ExportQueueState::Failed;
    if (s == "cancelled") return ExportQueueState::Cancelled;
    if (s == "interrupted") return ExportQueueState::Interrupted;
    return std::nullopt;
}

[[nodiscard]] nlohmann::json rationalToJson(const core::Rational& r) {
    return nlohmann::json{{"num", r.num}, {"den", r.den}};
}

[[nodiscard]] std::optional<core::Rational> jsonToRational(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("num") || !j.contains("den") ||
        !j["num"].is_number_integer() || !j["den"].is_number_integer()) {
        return std::nullopt;
    }
    const auto num = j["num"].get<std::int64_t>();
    const auto den = j["den"].get<std::int64_t>();
    if (den <= 0) {
        return std::nullopt;
    }
    return core::Rational{num, den};
}

[[nodiscard]] nlohmann::json timeToJson(const core::RationalTime& t) {
    return nlohmann::json{{"value", t.value()}, {"rate", rationalToJson(t.rate())}};
}

[[nodiscard]] std::optional<core::RationalTime> jsonToTime(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("value") || !j.contains("rate") ||
        !j["value"].is_number_integer()) {
        return std::nullopt;
    }
    const auto r = jsonToRational(j["rate"]);
    if (!r.has_value() || r->num <= 0) {
        return std::nullopt;
    }
    return core::RationalTime{j["value"].get<std::int64_t>(), *r};
}

[[nodiscard]] nlohmann::json optionsToJson(const ExportOptions& o) {
    return nlohmann::json{
        {"container", containerToStr(o.container)},
        {"videoCodec", vcodecToStr(o.videoCodec)},
        {"shortSide", o.shortSide},
        {"frameRate", rationalToJson(o.frameRate)},
        {"rateMode", rateModeToStr(o.rateMode)},
        {"quality", o.quality},
        {"bitrateMbps", o.bitrateMbps},
        {"fileMegabytes", o.fileMegabytes},
        {"audioKbps", o.audioKbps},
        {"includeAudio", o.includeAudio},
    };
}

[[nodiscard]] std::optional<ExportOptions> jsonToOptions(const nlohmann::json& j) {
    if (!j.is_object()) {
        return std::nullopt;
    }
    ExportOptions o;
    if (!j.contains("container") || !j["container"].is_string()) return std::nullopt;
    const auto c = strToContainer(j["container"].get<std::string>());
    if (!c.has_value()) return std::nullopt;
    o.container = *c;

    if (j.contains("videoCodec") && j["videoCodec"].is_string()) {
        const auto vc = strToVcodec(j["videoCodec"].get<std::string>());
        if (!vc.has_value()) return std::nullopt;
        o.videoCodec = *vc;
    }
    if (j.contains("shortSide") && j["shortSide"].is_number_unsigned()) {
        o.shortSide = j["shortSide"].get<std::uint32_t>();
    }
    if (j.contains("frameRate")) {
        const auto fr = jsonToRational(j["frameRate"]);
        if (!fr.has_value()) return std::nullopt;
        o.frameRate = *fr;
    }
    if (j.contains("rateMode") && j["rateMode"].is_string()) {
        const auto rm = strToRateMode(j["rateMode"].get<std::string>());
        if (!rm.has_value()) return std::nullopt;
        o.rateMode = *rm;
    }
    if (j.contains("quality") && j["quality"].is_number_integer()) {
        o.quality = j["quality"].get<int>();
    }
    if (j.contains("bitrateMbps") && j["bitrateMbps"].is_number()) {
        o.bitrateMbps = j["bitrateMbps"].get<double>();
    }
    if (j.contains("fileMegabytes") && j["fileMegabytes"].is_number()) {
        o.fileMegabytes = j["fileMegabytes"].get<double>();
    }
    if (j.contains("audioKbps") && j["audioKbps"].is_number_unsigned()) {
        o.audioKbps = j["audioKbps"].get<std::uint32_t>();
    }
    if (j.contains("includeAudio") && j["includeAudio"].is_boolean()) {
        o.includeAudio = j["includeAudio"].get<bool>();
    }
    return normalized(o);
}

[[nodiscard]] nlohmann::json settingsToJson(const ExportSettings& s) {
    nlohmann::json j{
        {"outputPath", toUtf8Path(s.outputPath)},
        {"width", s.width},
        {"height", s.height},
        {"frameRate", rationalToJson(s.frameRate)},
        {"container", containerToStr(s.container)},
        {"videoCodec", vcodecToStr(s.videoCodec)},
        {"audioCodec", acodecToStr(s.audioCodec)},
        {"proResProfile", static_cast<int>(s.proResProfile)},
        {"videoBitrateBps", s.videoBitrateBps},
        {"audioBitrateBps", s.audioBitrateBps},
        {"sampleRate", s.sampleRate},
        {"gopSize", s.gopSize},
        {"maxFileBytes", s.maxFileBytes},
        {"includeAudio", s.includeAudio},
        {"fastStart", s.fastStart},
        {"allowOverwrite", s.allowOverwrite},
        {"failOnMissingMedia", s.failOnMissingMedia},
    };
    if (s.exportRange.has_value()) {
        j["exportRange"] = nlohmann::json{
            {"start", timeToJson(s.exportRange->start())},
            {"duration", timeToJson(s.exportRange->duration())},
        };
    }
    return j;
}

[[nodiscard]] std::optional<ExportSettings> jsonToSettings(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("outputPath") || !j["outputPath"].is_string()) {
        return std::nullopt;
    }
    ExportSettings s;
    s.outputPath = utf8ToPath(j["outputPath"].get<std::string>());
    if (s.outputPath.empty()) {
        return std::nullopt;
    }
    if (!j.contains("container") || !j["container"].is_string()) return std::nullopt;
    const auto c = strToContainer(j["container"].get<std::string>());
    if (!c.has_value()) return std::nullopt;
    s.container = *c;

    if (!j.contains("videoCodec") || !j["videoCodec"].is_string()) return std::nullopt;
    const auto vc = strToVcodec(j["videoCodec"].get<std::string>());
    if (!vc.has_value()) return std::nullopt;
    s.videoCodec = *vc;

    if (!j.contains("audioCodec") || !j["audioCodec"].is_string()) return std::nullopt;
    const auto ac = strToAcodec(j["audioCodec"].get<std::string>());
    if (!ac.has_value()) return std::nullopt;
    s.audioCodec = *ac;

    if (j.contains("width") && j["width"].is_number_unsigned()) {
        s.width = j["width"].get<std::uint32_t>();
    }
    if (j.contains("height") && j["height"].is_number_unsigned()) {
        s.height = j["height"].get<std::uint32_t>();
    }
    if (j.contains("frameRate")) {
        const auto fr = jsonToRational(j["frameRate"]);
        if (!fr.has_value() || fr->num <= 0) return std::nullopt;
        s.frameRate = *fr;
    }
    if (j.contains("proResProfile") && j["proResProfile"].is_number_integer()) {
        const int p = std::clamp(j["proResProfile"].get<int>(), 1, 3);
        s.proResProfile = static_cast<ProResProfile>(p);
    }
    if (j.contains("videoBitrateBps") && j["videoBitrateBps"].is_number_unsigned()) {
        s.videoBitrateBps = j["videoBitrateBps"].get<std::uint64_t>();
    }
    if (j.contains("audioBitrateBps") && j["audioBitrateBps"].is_number_unsigned()) {
        s.audioBitrateBps = j["audioBitrateBps"].get<std::uint64_t>();
    }
    if (j.contains("sampleRate") && j["sampleRate"].is_number_unsigned()) {
        s.sampleRate = j["sampleRate"].get<std::uint32_t>();
    }
    if (j.contains("gopSize") && j["gopSize"].is_number_unsigned()) {
        s.gopSize = j["gopSize"].get<std::uint32_t>();
    }
    if (j.contains("maxFileBytes") && j["maxFileBytes"].is_number_unsigned()) {
        s.maxFileBytes = j["maxFileBytes"].get<std::uint64_t>();
    }
    if (j.contains("includeAudio") && j["includeAudio"].is_boolean()) {
        s.includeAudio = j["includeAudio"].get<bool>();
    }
    if (j.contains("fastStart") && j["fastStart"].is_boolean()) {
        s.fastStart = j["fastStart"].get<bool>();
    }
    if (j.contains("allowOverwrite") && j["allowOverwrite"].is_boolean()) {
        s.allowOverwrite = j["allowOverwrite"].get<bool>();
    }
    if (j.contains("failOnMissingMedia") && j["failOnMissingMedia"].is_boolean()) {
        s.failOnMissingMedia = j["failOnMissingMedia"].get<bool>();
    }
    if (j.contains("exportRange")) {
        const auto& rj = j["exportRange"];
        if (!rj.is_object() || !rj.contains("start") || !rj.contains("duration")) {
            return std::nullopt;
        }
        const auto st = jsonToTime(rj["start"]);
        const auto dur = jsonToTime(rj["duration"]);
        if (!st.has_value() || !dur.has_value()) {
            return std::nullopt;
        }
        auto rangeRes = core::TimeRange::make(*st, *dur);
        if (!rangeRes.hasValue()) {
            return std::nullopt;
        }
        s.exportRange = rangeRes.value();
    }
    return s;
}

[[nodiscard]] bool shouldPersistState(ExportQueueState st) noexcept {
    return st == ExportQueueState::Waiting ||
           st == ExportQueueState::Working ||
           st == ExportQueueState::Interrupted ||
           st == ExportQueueState::Failed;
}

} // namespace

std::string normalizedOutputKey(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }
    std::error_code ec;
    fs::path abs = fs::absolute(path, ec);
    if (ec) {
        abs = path;
    }
    abs = abs.lexically_normal();
    abs.make_preferred();

#ifdef _WIN32
    std::wstring w = abs.wstring();
    if (!w.empty()) {
        CharLowerBuffW(w.data(), static_cast<DWORD>(w.size()));
    }
    const fs::path lowered(w);
    return toUtf8Path(lowered);
#else
    return toUtf8Path(abs);
#endif
}

bool outputPathsConflict(const std::filesystem::path& a,
                         const std::filesystem::path& b) {
    if (a.empty() || b.empty()) {
        return false;
    }
    return normalizedOutputKey(a) == normalizedOutputKey(b);
}

std::string presetFileSlug(std::string_view presetId) {
    if (presetId == "mp4_1080p") return "1080p";
    if (presetId == "mp4_2k") return "2k";
    if (presetId == "mp4_4k") return "4k";
    if (presetId == "draft_720p") return "draft_720p";
    if (presetId == "mov_prores") return "prores";
    if (presetId == "small_file") return "25mb";
    if (presetId == "youtube") return "youtube";
    if (presetId == "social_vertical_9x16") return "9x16";
    if (presetId == "x_post") return "x";
    if (presetId == "audio_m4a") return "sound";
    if (presetId == "audio_wav") return "sound_wav";

    std::string clean;
    clean.reserve(presetId.size());
    for (const char ch : presetId) {
        const auto uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) || ch == '_' || ch == '-') {
            clean.push_back(ch);
        }
    }
    return clean.empty() ? "export" : clean;
}

std::filesystem::path uniqueOutputPathForQueue(
    const std::filesystem::path& desiredPath,
    std::span<const std::filesystem::path> reservedPaths,
    bool avoidExistingOnDisk) {
    if (desiredPath.empty()) {
        return {};
    }
    const fs::path folder = desiredPath.parent_path();
    const std::string stem = toUtf8Path(desiredPath.stem());
    const std::string ext = toUtf8Path(desiredPath.extension());

    auto isTaken = [&](const fs::path& candidate) -> bool {
        const std::string key = normalizedOutputKey(candidate);
        for (const fs::path& reserved : reservedPaths) {
            if (normalizedOutputKey(reserved) == key) {
                return true;
            }
        }
        if (avoidExistingOnDisk) {
            std::error_code ec;
            if (fs::exists(candidate, ec)) {
                return true;
            }
        }
        return false;
    };

    if (!isTaken(desiredPath)) {
        return desiredPath;
    }
    for (int n = 2; n < 10000; ++n) {
        const fs::path candidate =
            folder / utf8ToPath(stem + "_" + std::to_string(n) + ext);
        if (!isTaken(candidate)) {
            return candidate;
        }
    }
    return folder / utf8ToPath(stem + "_10000" + ext);
}

core::Result<ExportQueueEntry> buildFrozenQueueEntry(
    const std::shared_ptr<const core::Project>& sharedLiveProjectCopy,
    const core::SequenceId& sequenceId,
    std::string id,
    std::string title,
    std::string presetId,
    std::string presetName,
    const ExportOptions& options,
    const std::filesystem::path& outputPath,
    std::optional<core::TimeRange> customRange,
    bool allowOverwrite,
    bool presetWantsUpright,
    bool adaptUprightIfNeeded) {
    if (!sharedLiveProjectCopy) {
        return core::Err(core::ErrorCode::InvalidArgument, "No project available to queue");
    }
    if (outputPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Choose where to save the file.");
    }
    const auto seqIt = sharedLiveProjectCopy->sequences.find(sequenceId);
    if (seqIt == sharedLiveProjectCopy->sequences.end()) {
        return core::Err(core::ErrorCode::NotFound, "Active sequence not found in project");
    }

    std::shared_ptr<const core::Project> entryProject = sharedLiveProjectCopy;
    if (adaptUprightIfNeeded && presetWantsUpright && !options.audioOnly() &&
        seqIt->second.width > seqIt->second.height) {
        auto adapted = std::make_shared<core::Project>(*sharedLiveProjectCopy);
        auto& seq = adapted->sequences.at(sequenceId);
        if (const auto* spec = core::CanvasPresetCatalog::findPreset("9x16_1080p")) {
            seq.width = spec->width;
            seq.height = spec->height;
            seq.aspectLabel = spec->aspectLabel;
        } else {
            seq.width = 1080;
            seq.height = 1920;
            seq.aspectLabel = "9:16";
        }
        entryProject = std::move(adapted);
    }

    auto snapRes = core::SequenceSnapshot::create(*entryProject, sequenceId, 1);
    if (!snapRes.hasValue()) {
        return core::Err(snapRes.error().code, snapRes.error().message);
    }
    const auto& snapshot = snapRes.value();
    if (snapshot->totalDuration().value() <= 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "The timeline is empty. Add a clip first.");
    }

    std::optional<core::TimeRange> clampedRange;
    double exportSeconds = snapshot->totalDuration().toSecondsDouble();
    if (customRange.has_value()) {
        const core::Rational fps = snapshot->frameRate();
        const core::RationalTime start =
            std::max(core::RationalTime{0, fps},
                     customRange->start().rescaledTo(fps, core::RoundingMode::Nearest));
        const core::RationalTime end =
            std::min(snapshot->totalDuration().rescaledTo(fps, core::RoundingMode::Nearest),
                     customRange->end().rescaledTo(fps, core::RoundingMode::Nearest));
        if (end <= start) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "The chosen range is outside the timeline.");
        }
        auto rangeRes = core::TimeRange::fromStartEnd(start, end);
        if (!rangeRes.hasValue()) {
            return core::Err(rangeRes.error().code, rangeRes.error().message);
        }
        clampedRange = rangeRes.value();
        exportSeconds = clampedRange->duration().toSecondsDouble();
    }

    ExportSource source;
    source.width = snapshot->width();
    source.height = snapshot->height();
    source.frameRate = snapshot->frameRate();
    source.seconds = exportSeconds;

    const ExportOptions normOpts = normalized(options);
    auto settingsRes = resolveExport(normOpts, source);
    if (!settingsRes.hasValue()) {
        return core::Err(settingsRes.error().code, settingsRes.error().message);
    }

    ExportSettings settings = std::move(settingsRes.value());
    settings.outputPath = outputPath;
    settings.exportRange = clampedRange;
    settings.colorSpace = snapshot->colorSpace();
    settings.allowOverwrite = allowOverwrite;
    settings.failOnMissingMedia = true;

    ExportQueueEntry entry;
    entry.id = std::move(id);
    entry.title = std::move(title);
    entry.presetId = std::move(presetId);
    entry.presetName = std::move(presetName);
    entry.frozenProject = std::move(entryProject);
    entry.sequenceId = sequenceId;
    entry.frozenSnapshot = std::move(snapRes.value());
    entry.options = normOpts;
    entry.settings = std::move(settings);
    entry.state = ExportQueueState::Waiting;
    entry.statusText = "Waiting";
    return entry;
}

std::string describeExportSettings(const ExportSettings& settings) {
    std::ostringstream oss;
    if (settings.hasVideo()) {
        oss << settings.width << " x " << settings.height << "  /  ";
        const double fps = std::round(settings.frameRate.toDouble() * 100.0) / 100.0;
        oss << fps << " fps  /  " << codecName(settings.videoCodec);
        if (settings.hasAudio()) {
            oss << "  /  ";
        }
    }
    if (settings.hasAudio()) {
        if (settings.audioCodec == AudioCodecPreference::PcmS16Le) {
            oss << "Uncompressed sound";
        } else {
            oss << "AAC " << (settings.audioBitrateBps / 1000ULL) << " kbps";
        }
    } else if (settings.hasVideo()) {
        oss << "  /  No sound";
    }
    return oss.str();
}

core::Result<std::string> serializeExportQueueToJson(
    const ExportQueueDocument& doc,
    int indent) {
    nlohmann::json root;
    root["schemaVersion"] = 1;
    root["afterFinish"] =
        (doc.afterFinish == ExportQueueFinishAction::PlaySound) ? "sound" : "none";

    nlohmann::json projectsJson = nlohmann::json::array();
    nlohmann::json entriesJson = nlohmann::json::array();
    std::unordered_map<const core::Project*, std::string> projectKeys;

    for (const ExportQueueEntry& e : doc.entries) {
        if (!shouldPersistState(e.state) || !e.frozenProject) {
            continue;
        }
        std::string projKey;
        if (const auto it = projectKeys.find(e.frozenProject.get());
            it != projectKeys.end()) {
            projKey = it->second;
        } else {
            auto serializedProj = core::serializeProjectToJson(*e.frozenProject, -1);
            if (!serializedProj.hasValue()) {
                return core::Err(serializedProj.error().code, serializedProj.error().message);
            }
            projKey = "p" + std::to_string(projectKeys.size());
            projectKeys.emplace(e.frozenProject.get(), projKey);
            projectsJson.push_back(nlohmann::json{
                {"key", projKey},
                {"projectJson", std::move(serializedProj.value())},
            });
        }

        entriesJson.push_back(nlohmann::json{
            {"id", e.id},
            {"title", e.title},
            {"presetId", e.presetId},
            {"presetName", e.presetName},
            {"projectKey", projKey},
            {"sequenceId", e.sequenceId.value()},
            {"state", stateToStr(e.state)},
            {"errorText", e.errorText},
            {"options", optionsToJson(e.options)},
            {"settings", settingsToJson(e.settings)},
        });
    }

    root["projects"] = std::move(projectsJson);
    root["entries"] = std::move(entriesJson);
    return root.dump(indent);
}

ExportQueueLoadResult deserializeExportQueueFromJson(std::string_view jsonText) {
    ExportQueueLoadResult out;
    out.fileExisted = true;

    const auto failDamaged = [&]() -> ExportQueueLoadResult {
        ExportQueueLoadResult bad;
        bad.fileExisted = true;
        bad.damaged = true;
        bad.errorMessage =
            "The saved export queue file was damaged and has been reset.";
        return bad;
    };

    if (jsonText.empty()) {
        return failDamaged();
    }

    const nlohmann::json root =
        nlohmann::json::parse(jsonText.begin(), jsonText.end(), nullptr, /*allow_exceptions=*/false);
    if (root.is_discarded() || !root.is_object()) {
        return failDamaged();
    }
    if (!root.contains("schemaVersion") || !root["schemaVersion"].is_number_integer() ||
        root["schemaVersion"].get<int>() != 1) {
        return failDamaged();
    }
    if (!root.contains("projects") || !root["projects"].is_array() ||
        !root.contains("entries") || !root["entries"].is_array()) {
        return failDamaged();
    }

    if (root.contains("afterFinish") && root["afterFinish"].is_string()) {
        const std::string af = root["afterFinish"].get<std::string>();
        if (af == "sound") {
            out.document.afterFinish = ExportQueueFinishAction::PlaySound;
        } else if (af == "none") {
            out.document.afterFinish = ExportQueueFinishAction::DoNothing;
        } else {
            return failDamaged();
        }
    }

    std::unordered_map<std::string, std::shared_ptr<const core::Project>> projectsByKey;
    for (const auto& pj : root["projects"]) {
        if (!pj.is_object() || !pj.contains("key") || !pj["key"].is_string() ||
            !pj.contains("projectJson") || !pj["projectJson"].is_string()) {
            return failDamaged();
        }
        const std::string key = pj["key"].get<std::string>();
        const std::string ptext = pj["projectJson"].get<std::string>();
        auto parsedProj = core::deserializeProjectFromJson(ptext);
        if (!parsedProj.hasValue()) {
            return failDamaged();
        }
        projectsByKey.emplace(key,
                              std::make_shared<const core::Project>(std::move(parsedProj.value())));
    }

    std::vector<fs::path> seenPaths;
    for (const auto& ej : root["entries"]) {
        if (out.document.entries.size() >= kMaxExportQueueEntries) {
            break;
        }
        if (!ej.is_object() ||
            !ej.contains("id") || !ej["id"].is_string() ||
            !ej.contains("projectKey") || !ej["projectKey"].is_string() ||
            !ej.contains("sequenceId") || !ej["sequenceId"].is_string() ||
            !ej.contains("state") || !ej["state"].is_string() ||
            !ej.contains("options") || !ej.contains("settings")) {
            return failDamaged();
        }

        const auto projIt = projectsByKey.find(ej["projectKey"].get<std::string>());
        if (projIt == projectsByKey.end()) {
            return failDamaged();
        }

        const auto opts = jsonToOptions(ej["options"]);
        const auto settings = jsonToSettings(ej["settings"]);
        const auto rawState = strToState(ej["state"].get<std::string>());
        if (!opts.has_value() || !settings.has_value() || !rawState.has_value()) {
            return failDamaged();
        }

        const core::SequenceId seqId{ej["sequenceId"].get<std::string>()};
        auto snapRes = core::SequenceSnapshot::create(*projIt->second, seqId, 1);
        if (!snapRes.hasValue()) {
            return failDamaged();
        }

        // Duplicate output paths in a saved file are never allowed
        if (std::any_of(seenPaths.begin(), seenPaths.end(), [&](const fs::path& p) {
                return outputPathsConflict(p, settings->outputPath);
            })) {
            return failDamaged();
        }
        seenPaths.push_back(settings->outputPath);

        ExportQueueEntry entry;
        entry.id = ej["id"].get<std::string>();
        if (entry.id.empty()) {
            return failDamaged();
        }
        if (ej.contains("title") && ej["title"].is_string()) {
            entry.title = ej["title"].get<std::string>();
        }
        if (ej.contains("presetId") && ej["presetId"].is_string()) {
            entry.presetId = ej["presetId"].get<std::string>();
        }
        if (ej.contains("presetName") && ej["presetName"].is_string()) {
            entry.presetName = ej["presetName"].get<std::string>();
        }
        if (ej.contains("errorText") && ej["errorText"].is_string()) {
            entry.errorText = ej["errorText"].get<std::string>();
        }
        entry.frozenProject = projIt->second;
        entry.sequenceId = seqId;
        entry.frozenSnapshot = std::move(snapRes.value());
        entry.options = *opts;
        entry.settings = *settings;

        if (*rawState == ExportQueueState::Working) {
            entry.state = ExportQueueState::Interrupted;
            entry.statusText = "Interrupted";
            if (entry.errorText.empty()) {
                entry.errorText = "Interrupted when CutPro closed.";
            }
        } else {
            entry.state = *rawState;
            entry.statusText =
                (entry.state == ExportQueueState::Interrupted) ? "Interrupted"
                : (entry.state == ExportQueueState::Failed)    ? "Failed"
                                                               : "Waiting";
        }

        out.document.entries.push_back(std::move(entry));
    }

    return out;
}

core::Result<void> saveExportQueueToFile(
    const ExportQueueDocument& doc,
    const std::filesystem::path& filePath) {
    if (filePath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Queue file path is empty");
    }
    auto jsonRes = serializeExportQueueToJson(doc, 2);
    if (!jsonRes.hasValue()) {
        return core::Err(jsonRes.error().code, jsonRes.error().message);
    }

    std::error_code dirEc;
    if (const auto parent = filePath.parent_path(); !parent.empty()) {
        fs::create_directories(parent, dirEc);
    }

    const fs::path tempPath = makeTempSiblingPath(filePath);
    TempFileGuard guard(tempPath);
    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            return core::Err(core::ErrorCode::IoError, "Could not open temp export queue file");
        }
        out.write(jsonRes->data(), static_cast<std::streamsize>(jsonRes->size()));
        out.flush();
        if (!out) {
            return core::Err(core::ErrorCode::IoError, "Could not write temp export queue file");
        }
    }

    guard.disarm();
    if (!atomicMoveReplace(tempPath, filePath, /*allowReplace=*/true)) {
        std::error_code rmEc;
        fs::remove(tempPath, rmEc);
        return core::Err(core::ErrorCode::IoError, "Could not replace export queue file");
    }
    return core::Result<void>::ok();
}

ExportQueueLoadResult loadExportQueueFromFile(const std::filesystem::path& filePath) {
    ExportQueueLoadResult empty;
    if (filePath.empty()) {
        return empty;
    }
    std::error_code ec;
    if (!fs::exists(filePath, ec)) {
        return empty;
    }
    const auto sz = fs::file_size(filePath, ec);
    // Guard against huge garbage files (> 64 MB)
    if (ec || sz > 64ULL * 1024ULL * 1024ULL) {
        ExportQueueLoadResult bad;
        bad.fileExisted = true;
        bad.damaged = true;
        bad.errorMessage = "The saved export queue file was damaged and has been reset.";
        return bad;
    }

    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        ExportQueueLoadResult bad;
        bad.fileExisted = true;
        bad.damaged = true;
        bad.errorMessage = "The saved export queue file could not be read and has been reset.";
        return bad;
    }
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    return deserializeExportQueueFromJson(text);
}

} // namespace cutpro::export_engine
