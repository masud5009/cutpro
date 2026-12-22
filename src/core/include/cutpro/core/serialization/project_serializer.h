#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace cutpro::core {

// Serializes a Project to a UTF-8 JSON string (schemaVersion = 1).
// Pass indent < 0 for compact single-line output, or >= 0 (default 2) for pretty formatting.
[[nodiscard]] Result<std::string> serializeProjectToJson(const Project& project, int indent = 2);

// Deserializes and validates a Project from a UTF-8 JSON string.
// Never throws exceptions; returns ParseError, SchemaMissingField, UnsupportedSchemaVersion,
// CycleDetected, or InvalidArgument on invalid input.
[[nodiscard]] Result<Project> deserializeProjectFromJson(std::string_view jsonText);

// Atomically writes a Project to `filePath` (writes to a temporary sibling file in the same
// directory, flushes, closes, and atomically renames over `filePath`).
[[nodiscard]] Result<void> saveProjectToFile(const Project& project,
                                             const std::filesystem::path& filePath,
                                             int indent = 2);

// Loads and validates a Project from a UTF-8 JSON file on disk.
[[nodiscard]] Result<Project> loadProjectFromFile(const std::filesystem::path& filePath);

} // namespace cutpro::core
