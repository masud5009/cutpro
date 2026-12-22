#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/version.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

struct TemplatePackage {
    static constexpr std::string_view kFormatHeader = "cutpro-template";

    int schemaVersion = currentSchemaVersion();
    TemplateManifest manifest;
    Project templateProject;

    [[nodiscard]] friend bool operator==(const TemplatePackage&,
                                         const TemplatePackage&) noexcept = default;
};

// Validates that every `PlaceholderSlot` in `manifest` references existing, non-duplicate
// `MediaClipSource` clips inside `project.sequences` and that the sequence graph is acyclic.
[[nodiscard]] Result<void> validateTemplateSlots(const Project& project,
                                                 const TemplateManifest& manifest);

// Exports an existing `Project` into a portable `.cptpl` `TemplatePackage`:
// - If `placeholderClipIds` is non-empty and `manifest.placeholders` is empty, automatically
//   creates `PlaceholderSlot`s for those clips (binding linked A/V companion clips automatically).
// - Assigns each placeholder slot a dedicated path-stripped placeholder `MediaAsset`
//   (`filePath = ""`, `proxy = {}`) and prunes unreferenced local user media assets so zero
//   local filesystem paths leak into the `.cptpl` package.
// - Preserves 100% of timeline timing, transitions, 1-click filters, ColorGrade, Transform2D,
//   Crop, opacity, TimeRemap (speed/reverse/freeze), AnimatableProperty keyframes, TextClipSource,
//   StickerClipSource, and AudioClipSettings.
[[nodiscard]] Result<TemplatePackage> exportProjectToTemplate(
    const Project& sourceProject,
    TemplateManifest manifest,
    const std::vector<ClipId>& placeholderClipIds = {});

// Instantiates a fresh editable `Project` from `pkg` with unfilled placeholder slots ready to swap.
[[nodiscard]] Result<Project> instantiateTemplate(const TemplatePackage& pkg,
                                                  std::string projectNameOverride = {});

// Serializes / deserializes `.cptpl` UTF-8 JSON (`format = "cutpro-template"`, `schemaVersion = 1`).
[[nodiscard]] Result<std::string> serializeTemplateToJson(const TemplatePackage& pkg,
                                                          int indent = 2);

[[nodiscard]] Result<TemplatePackage> deserializeTemplateFromJson(std::string_view jsonText);

// Atomic file save (`.tmp.*` sibling -> rename) and validated load for `.cptpl` files.
[[nodiscard]] Result<void> saveTemplateToFile(const TemplatePackage& pkg,
                                              const std::filesystem::path& filePath,
                                              int indent = 2);

[[nodiscard]] Result<TemplatePackage> loadTemplateFromFile(const std::filesystem::path& filePath);

// Builds the 3 copyright-free built-in CutPro starter templates (`reels_opener_9x16`,
// `youtube_intro_16x9`, `promo_beat_cut_16x9`).
[[nodiscard]] std::vector<TemplatePackage> buildBuiltInStarterTemplates();

} // namespace cutpro::core
