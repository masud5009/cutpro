#pragma once

#include <cutpro/core/model/color_preset.h>
#include <cutpro/core/result.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace cutpro::core {

inline constexpr std::string_view kColorPresetFormatHeader = "cutpro-color-preset";
inline constexpr std::string_view kColorPresetExtension = ".cpcolor";

// `.cpcolor` UTF-8 JSON (`format = "cutpro-color-preset"`, `schemaVersion = 1`). Only the file name
// of the LUT is written, so no local directory leaks into the file.
[[nodiscard]] Result<std::string> serializeColorPresetToJson(const ColorPreset& preset, int indent = 2);

// Values outside the limits of the Color tab are clamped; wrong types, curves without points and LUT
// names that contain a directory are errors. `lutPath` comes back as the bare file name.
[[nodiscard]] Result<ColorPreset> deserializeColorPresetFromJson(std::string_view jsonText);

// Atomic save. The LUT is copied next to the preset as `<stem>.lut.cube`, so that the pair can be
// shared. Returns the preset as saved, with the LUT path pointing at that copy.
[[nodiscard]] Result<ColorPreset> saveColorPresetToFile(const ColorPreset& preset,
                                                        const std::filesystem::path& filePath);

struct LoadedColorPreset {
    ColorPreset preset;         // LUT path resolved to the copy next to the file, or no LUT
    std::string missingLutFile; // Name of a LUT that the file asks for but that is not there
};

[[nodiscard]] Result<LoadedColorPreset> loadColorPresetFromFile(const std::filesystem::path& filePath);

} // namespace cutpro::core
