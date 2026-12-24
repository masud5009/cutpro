#pragma once

#include <cutpro/core/model/custom_transition_preset.h>
#include <cutpro/core/result.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace cutpro::core {

inline constexpr std::string_view kTransitionPresetFormatHeader = "cutpro-transition-preset";
inline constexpr std::string_view kTransitionPresetExtension = ".cptran";

// `.cptran` UTF-8 JSON (`format = "cutpro-transition-preset"`, `schemaVersion = 1`).
// Only the file name of `lumaMattePath` is written, so no local directory leaks into the file.
[[nodiscard]] Result<std::string> serializeTransitionPresetToJson(
    const CustomTransitionPreset& preset,
    int indent = 2);

// Numbers outside the supported range are clamped; wrong types, unknown base transitions, unknown
// easings, non-positive durations and matte names containing a directory are errors.
// `lumaMattePath` comes back as the bare sidecar file name.
[[nodiscard]] Result<CustomTransitionPreset> deserializeTransitionPresetFromJson(
    std::string_view jsonText);

// Atomic save. A luma matte is copied next to the preset as `<stem>.matte<ext>` so the pair can be
// shared. Returns the preset as saved (matte path pointing at the sidecar copy).
[[nodiscard]] Result<CustomTransitionPreset> saveTransitionPresetToFile(
    const CustomTransitionPreset& preset,
    const std::filesystem::path& filePath);

struct LoadedTransitionPreset {
    CustomTransitionPreset preset;     // Matte path resolved to the sidecar, or empty
    std::string missingLumaMatteFile;  // Sidecar name the file asked for but that is not there
};

[[nodiscard]] Result<LoadedTransitionPreset> loadTransitionPresetFromFile(
    const std::filesystem::path& filePath);

} // namespace cutpro::core
