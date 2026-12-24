#pragma once

#include <cutpro/core/model/text_preset.h>
#include <cutpro/core/result.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace cutpro::core {

inline constexpr std::string_view kTextPresetFormatHeader = "cutpro-text-preset";
inline constexpr std::string_view kTextPresetExtension = ".cptext";

// `.cptext` UTF-8 JSON (`format = "cutpro-text-preset"`, `schemaVersion = 1`). Fonts are stored by
// family name only, so no local path leaks into the file.
[[nodiscard]] Result<std::string> serializeTextPresetToJson(const TextPreset& preset,
                                                            int indent = 2);

// Loaded presets always belong to `TextPresetCategory::Custom`.
[[nodiscard]] Result<TextPreset> deserializeTextPresetFromJson(std::string_view jsonText);

[[nodiscard]] Result<void> saveTextPresetToFile(const TextPreset& preset,
                                                const std::filesystem::path& filePath);
[[nodiscard]] Result<TextPreset> loadTextPresetFromFile(const std::filesystem::path& filePath);

} // namespace cutpro::core
