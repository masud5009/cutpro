#include <cutpro/core/serialization/text_preset_serializer.h>

#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/version.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <iterator>

namespace cutpro::core {

namespace {

using Json = nlohmann::json;

constexpr std::uintmax_t kMaxPresetFileBytes = 1024U * 1024U;
constexpr double kMaxPresetDurationSeconds = 3600.0;

} // namespace

// The preset travels as a normal project clip, so every style and animation field shares the
// project format's validation and stays in step with it.
Result<std::string> serializeTextPresetToJson(const TextPreset& preset, int indent) {
    if (preset.name.empty()) {
        return Err(ErrorCode::InvalidArgument, "Text preset name cannot be empty");
    }
    if (!preset.duration.isValid() || preset.duration.value() <= 0) {
        return Err(ErrorCode::InvalidArgument, "Text preset duration must be positive");
    }
    Clip clip = makeClipFromTextPreset(
        preset, ClipId{"preset"}, RationalTime{0, preset.duration.rate()}, preset.duration.rate(), 0.0f);
    const auto clipJson = serializeClipToJson(clip, -1);
    if (!clipJson) return Err(clipJson.error().code, clipJson.error().message);
    try {
        const Json root{
            {"format", std::string(kTextPresetFormatHeader)},
            {"schemaVersion", currentSchemaVersion()},
            {"id", preset.id.empty() ? makeTextPresetId(preset.name) : preset.id},
            {"name", preset.name},
            {"clip", Json::parse(clipJson.value())},
        };
        return root.dump(indent);
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError,
                   std::string("Failed to serialize text preset: ") + ex.what());
    }
}

Result<TextPreset> deserializeTextPresetFromJson(std::string_view jsonText) {
    if (jsonText.empty()) {
        return Err(ErrorCode::ParseError, "Text preset file is empty");
    }
    try {
        const Json root = Json::parse(jsonText.begin(), jsonText.end());
        const auto str = [&root](const char* key) {
            const auto it = root.find(key);
            return it != root.end() && it->is_string() ? it->get<std::string>() : std::string();
        };
        if (!root.is_object()) {
            return Err(ErrorCode::ParseError, "Text preset root must be an object");
        }
        if (str("format") != kTextPresetFormatHeader) {
            return Err(ErrorCode::InvalidArgument, "Not a CutPro text preset");
        }
        const auto ver = root.find("schemaVersion");
        if (ver == root.end() || !ver->is_number_integer()) {
            return Err(ErrorCode::SchemaMissingField,
                       "Text preset is missing integer field 'schemaVersion'");
        }
        const auto version = ver->get<std::int64_t>();
        if (version < 1 || version > currentSchemaVersion()) {
            return Err(ErrorCode::UnsupportedSchemaVersion,
                       "Unsupported text preset schemaVersion " + std::to_string(version));
        }
        const auto clipIt = root.find("clip");
        if (clipIt == root.end()) {
            return Err(ErrorCode::SchemaMissingField, "Text preset is missing field 'clip'");
        }
        const auto clip = deserializeClipFromJson(clipIt->dump());
        if (!clip) return Err(clip.error().code, clip.error().message);
        const double seconds = clip->duration.toSecondsDouble();
        if (!(seconds > 0.0) || seconds > kMaxPresetDurationSeconds) {
            return Err(ErrorCode::OutOfRange, "Text preset duration is out of range");
        }
        // Takes only what a text preset may carry; anything else in the clip is dropped here
        auto preset = makeTextPresetFromClip(clip.value(), str("name"), 0.0f);
        if (preset) {
            const std::string id = str("id");
            preset->id = makeTextPresetId(id.empty() ? preset->name : id);
        }
        return preset;
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed text preset JSON: ") + ex.what());
    }
}

Result<void> saveTextPresetToFile(const TextPreset& preset, const std::filesystem::path& filePath) {
    if (filePath.empty() || filePath.filename().empty()) {
        return Err(ErrorCode::InvalidArgument, "Text preset file path cannot be empty");
    }
    const auto json = serializeTextPresetToJson(preset);
    if (!json) return Err(json.error().code, json.error().message);

    std::error_code ec;
    if (!filePath.parent_path().empty()) {
        std::filesystem::create_directories(filePath.parent_path(), ec);
        if (ec) {
            return Err(ErrorCode::IoError, "Failed to create preset folder: " + ec.message());
        }
    }
    static std::atomic<std::uint64_t> sSeq{0};
    std::filesystem::path tmp = filePath;
    tmp += ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
           "_" + std::to_string(sSeq.fetch_add(1, std::memory_order_relaxed));
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        ofs.write(json->data(), static_cast<std::streamsize>(json->size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmp, ec);
            return Err(ErrorCode::IoError, "Failed to write text preset file");
        }
    }
    std::filesystem::rename(tmp, filePath, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmp, rmEc);
        return Err(ErrorCode::IoError, "Failed to replace text preset file: " + ec.message());
    }
    return Result<void>::ok();
}

Result<TextPreset> loadTextPresetFromFile(const std::filesystem::path& filePath) {
    std::error_code ec;
    if (filePath.empty() || !std::filesystem::is_regular_file(filePath, ec)) {
        return Err(ErrorCode::NotFound, "Text preset file not found");
    }
    const std::uintmax_t size = std::filesystem::file_size(filePath, ec);
    if (ec || size > kMaxPresetFileBytes) {
        return Err(ErrorCode::InvalidArgument, "Text preset file is unreadable or too large");
    }
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::IoError, "Could not open text preset file");
    }
    const std::string text{std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
    return deserializeTextPresetFromJson(text);
}

} // namespace cutpro::core
