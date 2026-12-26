#pragma once

#include <cstddef>
#include <filesystem>
#include <stop_token>

namespace cutpro::ai {

struct LegacyMigrationResult {
    std::size_t movedFiles = 0;
    std::size_t skippedExisting = 0;
    std::size_t failedFiles = 0;
};

// Canonical fallback app-data root matching Qt's `QStandardPaths::AppLocalDataLocation`
// (`organizationName="CutPro"`, `applicationName="CutPro"`):
// - Windows (when LOCALAPPDATA is set): `%LOCALAPPDATA%\CutPro\CutPro`
// - Otherwise: `<cwd>/cutpro_data`
[[nodiscard]] std::filesystem::path defaultAppDataRoot();

// Previous fallback location used before unifying with Qt (`%LOCALAPPDATA%\CutPro` on Windows;
// empty on other platforms or when LOCALAPPDATA is unset).
[[nodiscard]] std::filesystem::path legacyAppDataRoot();

// Returns true when `targetRoot` resolves to `<legacyRoot>/CutPro`, preventing migration
// into unrelated fallback paths such as `<cwd>/cutpro_data`.
[[nodiscard]] bool isNestedLegacyTarget(const std::filesystem::path& legacyRoot,
                                        const std::filesystem::path& targetRoot);

// Non-destructively moves files from `<legacyRoot>/models/...` into `<targetRoot>/models/...`.
// - Safe when `targetRoot` is nested inside `legacyRoot` (never inspects or touches `targetRoot`).
// - Never overwrites existing destination files and never deletes conflicting source files.
// - Falls back to verified copy + atomic rename + source remove when rename fails across volumes.
// - Removes only strictly-empty subdirectories left behind under `<legacyRoot>/models`.
LegacyMigrationResult migrateLegacyModels(const std::filesystem::path& legacyRoot,
                                          const std::filesystem::path& targetRoot,
                                          std::stop_token stopToken = {});

} // namespace cutpro::ai
