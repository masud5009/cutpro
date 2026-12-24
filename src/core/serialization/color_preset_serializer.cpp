#include <cutpro/core/serialization/color_preset_serializer.h>

#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/version.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <utility>

namespace cutpro::core {

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr std::uintmax_t kMaxPresetFileBytes = 1024U * 1024U;

[[nodiscard]] std::string pathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

[[nodiscard]] bool isBareFileName(const fs::path& path) {
    const std::string name = pathToUtf8(path);
    return !name.empty() && name != "." && name != ".." &&
           name.find_first_of(std::string_view("/\\:\0", 4)) == std::string::npos;
}

[[nodiscard]] bool hasPoints(const ColorCurves& c) noexcept {
    for (const CurveSpline* s : {&c.masterRgb, &c.red, &c.green, &c.blue, &c.hueVsSat, &c.hueVsHue, &c.hueVsLuma, &c.lumaVsSat}) {
        if (s->points().size() < 2U) {
            return false;
        }
    }
    return true;
}

// `write` fills a temporary file next to `target`, which then takes its place.
[[nodiscard]] Result<void> replaceFile(const fs::path& target, const std::function<bool(const fs::path&)>& write) {
    static std::atomic<std::uint64_t> sSeq{0};
    fs::path tmp = target;
    tmp += ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
           std::to_string(sSeq.fetch_add(1, std::memory_order_relaxed));
    std::error_code ec;
    if (write(tmp)) {
        fs::rename(tmp, target, ec);
        if (!ec) {
            return Result<void>::ok();
        }
    }
    fs::remove(tmp, ec);
    return Err(ErrorCode::IoError, "Could not write " + pathToUtf8(target.filename()));
}

[[nodiscard]] Result<ColorPreset> presetFromJson(const Json& root) {
    const auto text = [&root](const char* key) {
        const auto it = root.find(key);
        return it != root.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    if (!root.is_object() || text("format") != kColorPresetFormatHeader) {
        return Err(ErrorCode::InvalidArgument, "Not a CutPro color preset");
    }
    const auto version = root.find("schemaVersion");
    if (version == root.end() || !version->is_number_integer()) {
        return Err(ErrorCode::SchemaMissingField, "Color preset is missing integer field 'schemaVersion'");
    }
    if (const auto v = version->get<std::int64_t>(); v < 1 || v > currentSchemaVersion()) {
        return Err(ErrorCode::UnsupportedSchemaVersion, "Unsupported color preset schemaVersion " + std::to_string(v));
    }
    const auto grade = root.find("colorGrade");
    if (grade == root.end()) {
        return Err(ErrorCode::SchemaMissingField, "Color preset is missing field 'colorGrade'");
    }
    const auto parsed = deserializeColorGradeFromJson(grade->dump());
    if (!parsed) return Err(parsed.error().code, parsed.error().message);
    if (!hasPoints(parsed->curves)) {
        return Err(ErrorCode::ParseError, "Color preset has a curve without points");
    }
    const LutReference& lut = parsed->lut;
    if (lut.enabled && !isBareFileName(lut.lutPath)) {
        return Err(ErrorCode::ParseError, "Color preset 'lutPath' must be a plain file name");
    }
    auto preset = makeColorPreset(clampColorGrade(parsed.value()), text("name"), RationalTime{0, Rational{1, 1}});
    if (!preset) return Err(preset.error().code, "Color preset is empty or has no name");
    return preset;
}

} // namespace

Result<std::string> serializeColorPresetToJson(const ColorPreset& preset, int indent) {
    if (preset.name.empty()) {
        return Err(ErrorCode::InvalidArgument, "Color preset name cannot be empty");
    }
    try {
        ColorGrade grade = preset.grade;
        grade.lut.lutPath = grade.lut.lutPath.filename();
        const auto gradeJson = serializeColorGradeToJson(grade, -1);
        if (!gradeJson) return Err(gradeJson.error().code, gradeJson.error().message);
        return Json{
            {"format", std::string(kColorPresetFormatHeader)},
            {"schemaVersion", currentSchemaVersion()},
            {"name", preset.name},
            {"colorGrade", Json::parse(gradeJson.value())},
        }.dump(indent);
    } catch (const std::exception& ex) { // Json errors and invalid path encodings
        return Err(ErrorCode::ParseError, std::string("Failed to serialize color preset: ") + ex.what());
    }
}

Result<ColorPreset> deserializeColorPresetFromJson(std::string_view jsonText) {
    try {
        return presetFromJson(Json::parse(jsonText.begin(), jsonText.end()));
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed color preset: ") + ex.what());
    }
}

Result<ColorPreset> saveColorPresetToFile(const ColorPreset& preset, const fs::path& filePath) {
    if (filePath.filename().empty()) {
        return Err(ErrorCode::InvalidArgument, "Color preset file path cannot be empty");
    }
    std::error_code ec;
    if (!filePath.parent_path().empty()) {
        fs::create_directories(filePath.parent_path(), ec);
        if (ec) {
            return Err(ErrorCode::IoError, "Could not create the preset folder: " + ec.message());
        }
    }

    ColorPreset saved = preset;
    if (fs::path& lut = saved.grade.lut.lutPath; !lut.empty()) {
        if (!fs::is_regular_file(lut, ec)) {
            return Err(ErrorCode::NotFound, "LUT file not found: " + pathToUtf8(lut.filename()));
        }
        fs::path copy = filePath.parent_path() / filePath.stem();
        copy += ".lut.cube";
        if (!fs::equivalent(lut, copy, ec)) {
            const auto copied = replaceFile(copy, [&lut](const fs::path& tmp) {
                std::error_code copyEc;
                return fs::copy_file(lut, tmp, copyEc);
            });
            if (!copied) return Err(copied.error().code, copied.error().message);
        }
        lut = copy;
    }

    const auto json = serializeColorPresetToJson(saved);
    if (!json) return Err(json.error().code, json.error().message);
    const auto written = replaceFile(filePath, [&json](const fs::path& tmp) {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(json->data(), static_cast<std::streamsize>(json->size()));
        out.close();
        return out.good();
    });
    if (!written) return Err(written.error().code, written.error().message);
    return saved;
}

Result<LoadedColorPreset> loadColorPresetFromFile(const fs::path& filePath) {
    std::error_code ec;
    if (!fs::is_regular_file(filePath, ec)) {
        return Err(ErrorCode::NotFound, "Color preset file not found");
    }
    const std::uintmax_t size = fs::file_size(filePath, ec);
    if (ec || size > kMaxPresetFileBytes) {
        return Err(ErrorCode::InvalidArgument, "Color preset file is unreadable or too large");
    }
    std::ifstream in(filePath, std::ios::binary);
    if (!in.is_open()) {
        return Err(ErrorCode::IoError, "Could not open the color preset file");
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto parsed = deserializeColorPresetFromJson(text);
    if (!parsed) return Err(parsed.error().code, parsed.error().message);

    LoadedColorPreset out;
    out.preset = std::move(parsed.value());
    if (LutReference& lut = out.preset.grade.lut; !lut.lutPath.empty()) {
        const fs::path copy = filePath.parent_path() / lut.lutPath;
        if (fs::is_regular_file(copy, ec)) {
            lut.lutPath = copy;
        } else {
            out.missingLutFile = pathToUtf8(lut.lutPath);
            lut = LutReference{};
        }
    }
    return out;
}

} // namespace cutpro::core
