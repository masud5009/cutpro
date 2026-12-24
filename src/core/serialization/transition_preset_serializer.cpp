#include <cutpro/core/serialization/transition_preset_serializer.h>

#include <cutpro/core/version.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>

namespace cutpro::core {

namespace {

using Json = nlohmann::json;

constexpr std::uintmax_t kMaxPresetFileBytes = 1024U * 1024U;
constexpr double kMaxPresetDurationSeconds = 10.0;

[[nodiscard]] std::filesystem::path utf8ToPath(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

[[nodiscard]] std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

[[nodiscard]] bool isBareFileName(std::string_view name) noexcept {
    return !name.empty() && name != "." && name != ".." &&
           name.find_first_of(std::string_view("/\\:\0", 4)) == std::string_view::npos;
}

[[nodiscard]] const char* alignmentName(CutAlignment a) noexcept {
    switch (a) {
        case CutAlignment::In: return "in";
        case CutAlignment::Out: return "out";
        case CutAlignment::Center: break;
    }
    return "center";
}

[[nodiscard]] std::filesystem::path makeTempSibling(const std::filesystem::path& target) {
    static std::atomic<std::uint64_t> sSeq{0};
    std::filesystem::path tmp = target;
    tmp += ".tmp." +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
           std::to_string(sSeq.fetch_add(1, std::memory_order_relaxed));
    return tmp;
}

[[nodiscard]] Result<void> commitTemp(const std::filesystem::path& tmp,
                                      const std::filesystem::path& target) {
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmp, rmEc);
        return Err(ErrorCode::IoError, "Failed to replace preset file: " + ec.message());
    }
    return Result<void>::ok();
}

// Reads an optional number, clamped to `[lo, hi]`.
[[nodiscard]] Result<void> readNumber(const Json& obj,
                                      const char* key,
                                      float lo,
                                      float hi,
                                      float& out) {
    const auto it = obj.find(key);
    if (it == obj.end()) {
        return Result<void>::ok();
    }
    if (!it->is_number()) {
        return Err(ErrorCode::ParseError,
                   std::string("Transition preset field '") + key + "' must be a number");
    }
    const double v = it->get<double>();
    if (!std::isfinite(v)) {
        return Err(ErrorCode::ParseError,
                   std::string("Transition preset field '") + key + "' must be finite");
    }
    out = static_cast<float>(
        std::clamp(v, static_cast<double>(lo), static_cast<double>(hi)));
    return Result<void>::ok();
}

[[nodiscard]] Result<std::string> requireNonEmptyString(const Json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string() || it->get_ref<const std::string&>().empty()) {
        return Err(ErrorCode::SchemaMissingField,
                   std::string("Transition preset is missing string field '") + key + "'");
    }
    return it->get<std::string>();
}

[[nodiscard]] Result<RationalTime> parseDuration(const Json& root) {
    const auto it = root.find("duration");
    if (it == root.end() || !it->is_object()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Transition preset is missing object field 'duration'");
    }
    const auto value = it->find("value");
    const auto rate = it->find("rate");
    if (value == it->end() || !value->is_number_integer() || rate == it->end() ||
        !rate->is_object() || !rate->contains("num") || !rate->contains("den") ||
        !(*rate)["num"].is_number_integer() || !(*rate)["den"].is_number_integer()) {
        return Err(ErrorCode::ParseError, "Transition preset 'duration' is malformed");
    }
    const auto r = Rational::make((*rate)["num"].get<std::int64_t>(),
                                  (*rate)["den"].get<std::int64_t>());
    if (!r) return Err(r.error().code, r.error().message);
    const auto t = RationalTime::make(value->get<std::int64_t>(), r.value());
    if (!t) return Err(t.error().code, t.error().message);
    const double sec = t->toSecondsDouble();
    if (!(sec > 0.0) || sec > kMaxPresetDurationSeconds) {
        return Err(ErrorCode::OutOfRange,
                   "Transition preset duration must be above 0 and at most 10 seconds");
    }
    return t.value();
}

[[nodiscard]] Result<CustomTransitionPreset> presetFromJson(const Json& root) {
    if (!root.is_object()) {
        return Err(ErrorCode::ParseError, "Transition preset root must be an object");
    }
    const auto fmt = requireNonEmptyString(root, "format");
    if (!fmt) return Err(fmt.error().code, fmt.error().message);
    if (fmt.value() != kTransitionPresetFormatHeader) {
        return Err(ErrorCode::InvalidArgument,
                   "Not a CutPro transition preset (format '" + fmt.value() + "')");
    }
    const auto ver = root.find("schemaVersion");
    if (ver == root.end() || !ver->is_number_integer()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Transition preset is missing integer field 'schemaVersion'");
    }
    const auto version = ver->get<std::int64_t>();
    if (version < 1 || version > currentSchemaVersion()) {
        return Err(ErrorCode::UnsupportedSchemaVersion,
                   "Unsupported transition preset schemaVersion " + std::to_string(version));
    }

    const auto name = requireNonEmptyString(root, "name");
    if (!name) return Err(name.error().code, name.error().message);
    const auto base = requireNonEmptyString(root, "baseTransitionId");
    if (!base) return Err(base.error().code, base.error().message);
    const TransitionSpec* spec = TransitionCatalog::findTransition(base.value());
    if (spec == nullptr) {
        return Err(ErrorCode::NotFound, "Unknown base transition '" + base.value() + "'");
    }
    const auto duration = parseDuration(root);
    if (!duration) return Err(duration.error().code, duration.error().message);

    CustomTransitionPreset p;
    p.name = name.value();
    // The id becomes a file name later, so anything that is not already a clean slug is re-slugged.
    const auto idIt = root.find("id");
    p.id = makeTransitionPresetId(
        (idIt != root.end() && idIt->is_string()) ? idIt->get<std::string>() : p.name);
    p.baseTransitionId = spec->id;
    p.duration = duration.value();
    p.softness = spec->defaultSoftness;
    p.blurRadius = spec->defaultBlurRadius;
    p.zoomFactor =
        std::max(TransitionCatalog::kMinZoomFactor, spec->defaultZoomFactor);
    p.directionAngle = spec->defaultDirectionAngle;

    if (const auto it = root.find("alignment"); it != root.end()) {
        const std::string a = it->is_string() ? it->get<std::string>() : std::string();
        if (a == "in") {
            p.alignment = CutAlignment::In;
        } else if (a == "center") {
            p.alignment = CutAlignment::Center;
        } else if (a == "out") {
            p.alignment = CutAlignment::Out;
        } else {
            return Err(ErrorCode::ParseError, "Transition preset 'alignment' is invalid");
        }
    }

    const auto paramsIt = root.find("parameters");
    if (paramsIt == root.end() || !paramsIt->is_object()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Transition preset is missing object field 'parameters'");
    }
    const Json& params = *paramsIt;
    struct Field {
        const char* key;
        float lo;
        float hi;
        float* out;
    };
    const Field fields[] = {
        {"softness", 0.0f, TransitionCatalog::kMaxSoftness, &p.softness},
        {"blurRadius", 0.0f, TransitionCatalog::kMaxBlurRadius, &p.blurRadius},
        {"zoomFactor",
         TransitionCatalog::kMinZoomFactor,
         TransitionCatalog::kMaxZoomFactor,
         &p.zoomFactor},
        {"directionAngle", -360.0f, 360.0f, &p.directionAngle},
    };
    for (const Field& f : fields) {
        if (const auto r = readNumber(params, f.key, f.lo, f.hi, *f.out); !r) {
            return Err(r.error().code, r.error().message);
        }
    }

    if (const auto it = params.find("easing"); it != params.end()) {
        const auto easing = it->is_string()
                                ? TransitionCatalog::parseEasing(it->get_ref<const std::string&>())
                                : std::nullopt;
        if (!easing) {
            return Err(ErrorCode::ParseError, "Transition preset 'easing' is invalid");
        }
        p.easing = *easing;
    }
    if (const auto it = params.find("colorTint"); it != params.end()) {
        if (!it->is_object()) {
            return Err(ErrorCode::ParseError, "Transition preset 'colorTint' must be an object");
        }
        const Field tintFields[] = {
            {"r", 0.0f, 1.0f, &p.colorTint.r},
            {"g", 0.0f, 1.0f, &p.colorTint.g},
            {"b", 0.0f, 1.0f, &p.colorTint.b},
            {"a", 0.0f, 1.0f, &p.colorTint.a},
        };
        for (const Field& f : tintFields) {
            if (const auto r = readNumber(*it, f.key, f.lo, f.hi, *f.out); !r) {
                return Err(r.error().code, r.error().message);
            }
        }
    }
    if (const auto it = params.find("invert"); it != params.end()) {
        if (!it->is_boolean()) {
            return Err(ErrorCode::ParseError, "Transition preset 'invert' must be true or false");
        }
        p.invert = it->get<bool>();
    }
    if (const auto it = params.find("lumaMatteFile"); it != params.end()) {
        if (!it->is_string() || !isBareFileName(it->get_ref<const std::string&>())) {
            return Err(ErrorCode::ParseError,
                       "Transition preset 'lumaMatteFile' must be a plain file name");
        }
        if (spec->usesLumaMatte) {
            p.lumaMattePath = it->get<std::string>();
        }
    }
    return p;
}

} // namespace

Result<std::string> serializeTransitionPresetToJson(const CustomTransitionPreset& preset,
                                                    int indent) {
    if (preset.name.empty()) {
        return Err(ErrorCode::InvalidArgument, "Transition preset name cannot be empty");
    }
    const TransitionSpec* spec = TransitionCatalog::findTransition(preset.baseTransitionId);
    if (spec == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Unknown base transition '" + preset.baseTransitionId + "'");
    }
    if (!preset.duration.isValid() || preset.duration.value() <= 0) {
        return Err(ErrorCode::InvalidArgument, "Transition preset duration must be positive");
    }

    try {
        const ColorRGBA& c = preset.colorTint;
        Json params{
            {"softness", preset.softness},
            {"blurRadius", preset.blurRadius},
            {"zoomFactor", preset.zoomFactor},
            {"directionAngle", preset.directionAngle},
            {"easing", TransitionCatalog::easingName(preset.easing)},
            {"colorTint", Json{{"r", c.r}, {"g", c.g}, {"b", c.b}, {"a", c.a}}},
            {"invert", preset.invert},
        };
        if (spec->usesLumaMatte && !preset.lumaMattePath.empty()) {
            params["lumaMatteFile"] = pathToUtf8(utf8ToPath(preset.lumaMattePath).filename());
        }
        const Json root{
            {"format", std::string(kTransitionPresetFormatHeader)},
            {"schemaVersion", currentSchemaVersion()},
            {"id", preset.id.empty() ? makeTransitionPresetId(preset.name) : preset.id},
            {"name", preset.name},
            {"baseTransitionId", spec->id},
            {"alignment", alignmentName(preset.alignment)},
            {"duration",
             Json{{"value", preset.duration.value()},
                  {"rate",
                   Json{{"num", preset.duration.rate().num},
                        {"den", preset.duration.rate().den}}}}},
            {"parameters", std::move(params)},
        };
        return root.dump(indent);
    } catch (const std::exception& ex) { // Json errors and invalid path encodings
        return Err(ErrorCode::ParseError,
                   std::string("Failed to serialize transition preset: ") + ex.what());
    }
}

Result<CustomTransitionPreset> deserializeTransitionPresetFromJson(std::string_view jsonText) {
    if (jsonText.empty()) {
        return Err(ErrorCode::ParseError, "Transition preset file is empty");
    }
    try {
        return presetFromJson(Json::parse(jsonText.begin(), jsonText.end()));
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError,
                   std::string("Malformed transition preset JSON: ") + ex.what());
    }
}

Result<CustomTransitionPreset> saveTransitionPresetToFile(const CustomTransitionPreset& preset,
                                                          const std::filesystem::path& filePath) {
    if (filePath.empty() || filePath.filename().empty()) {
        return Err(ErrorCode::InvalidArgument, "Transition preset file path cannot be empty");
    }
    std::error_code ec;
    if (!filePath.parent_path().empty()) {
        std::filesystem::create_directories(filePath.parent_path(), ec);
        if (ec) {
            return Err(ErrorCode::IoError, "Failed to create preset folder: " + ec.message());
        }
    }

    CustomTransitionPreset saved = preset;
    if (!saved.lumaMattePath.empty()) {
        const std::filesystem::path source = utf8ToPath(saved.lumaMattePath);
        std::filesystem::path sidecar = filePath.parent_path() / filePath.stem();
        sidecar += ".matte";
        sidecar += source.extension();
        if (!std::filesystem::is_regular_file(source, ec)) {
            return Err(ErrorCode::NotFound,
                       "Luma matte image not found: " + pathToUtf8(source.filename()));
        }
        if (!std::filesystem::equivalent(source, sidecar, ec)) {
            const std::filesystem::path tmp = makeTempSibling(sidecar);
            std::filesystem::copy_file(source, tmp, ec);
            if (ec) {
                return Err(ErrorCode::IoError, "Failed to copy luma matte: " + ec.message());
            }
            if (const auto r = commitTemp(tmp, sidecar); !r) {
                return Err(r.error().code, r.error().message);
            }
        }
        saved.lumaMattePath = pathToUtf8(sidecar);
    }

    const auto json = serializeTransitionPresetToJson(saved);
    if (!json) return Err(json.error().code, json.error().message);

    const std::filesystem::path tmp = makeTempSibling(filePath);
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        ofs.write(json->data(), static_cast<std::streamsize>(json->size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmp, ec);
            return Err(ErrorCode::IoError, "Failed to write transition preset file");
        }
    }
    if (const auto r = commitTemp(tmp, filePath); !r) {
        return Err(r.error().code, r.error().message);
    }
    return saved;
}

Result<LoadedTransitionPreset> loadTransitionPresetFromFile(const std::filesystem::path& filePath) {
    std::error_code ec;
    if (filePath.empty() || !std::filesystem::is_regular_file(filePath, ec)) {
        return Err(ErrorCode::NotFound, "Transition preset file not found");
    }
    const std::uintmax_t size = std::filesystem::file_size(filePath, ec);
    if (ec || size > kMaxPresetFileBytes) {
        return Err(ErrorCode::InvalidArgument, "Transition preset file is unreadable or too large");
    }
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::IoError, "Could not open transition preset file");
    }
    const std::string text{std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};

    auto parsed = deserializeTransitionPresetFromJson(text);
    if (!parsed) return Err(parsed.error().code, parsed.error().message);

    LoadedTransitionPreset out;
    out.preset = std::move(parsed.value());
    if (!out.preset.lumaMattePath.empty()) {
        const std::filesystem::path sidecar =
            filePath.parent_path() / utf8ToPath(out.preset.lumaMattePath);
        if (std::filesystem::is_regular_file(sidecar, ec)) {
            out.preset.lumaMattePath = pathToUtf8(sidecar);
        } else {
            out.missingLumaMatteFile = std::move(out.preset.lumaMattePath);
            out.preset.lumaMattePath.clear();
        }
    }
    return out;
}

} // namespace cutpro::core
