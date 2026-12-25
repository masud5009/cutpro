#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/presets/export_options.h>
#include <cutpro/export/presets/export_settings.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::export_engine {

inline constexpr std::size_t kMaxExportQueueEntries = 100;

enum class ExportQueueState : std::uint8_t {
    Waiting = 0,
    Working = 1,
    Completed = 2,
    Failed = 3,
    Cancelled = 4,
    Interrupted = 5,
};

// Optional action when the queue finishes all waiting entries.
// Note: Shutting down the computer is intentionally omitted by design.
enum class ExportQueueFinishAction : std::uint8_t {
    DoNothing = 0,
    PlaySound = 1,
};

struct ExportQueueEntry {
    std::string id;
    std::string title;
    std::string presetId;
    std::string presetName;

    std::shared_ptr<const core::Project> frozenProject;
    core::SequenceId sequenceId;
    std::shared_ptr<const core::SequenceSnapshot> frozenSnapshot;

    ExportOptions options;
    ExportSettings settings;

    ExportQueueState state = ExportQueueState::Waiting;
    double progress01 = 0.0;
    std::string statusText;
    std::string remainingText;
    std::string errorText;
    std::uint64_t outputBytes = 0;
    bool bypassedProxies = true;
};

struct ExportQueueDocument {
    ExportQueueFinishAction afterFinish = ExportQueueFinishAction::DoNothing;
    std::vector<ExportQueueEntry> entries;
};

struct ExportQueueLoadResult {
    ExportQueueDocument document;
    bool fileExisted = false;
    bool damaged = false;
    std::string errorMessage;
};

// Normalized path key for collision checks (case-insensitive on Windows).
[[nodiscard]] std::string normalizedOutputKey(const std::filesystem::path& path);
[[nodiscard]] bool outputPathsConflict(const std::filesystem::path& a,
                                       const std::filesystem::path& b);

// Short filename-safe suffix for a preset id (e.g. "1080p", "9x16", "sound_m4a").
[[nodiscard]] std::string presetFileSlug(std::string_view presetId);

// Finds an output path derived from `desiredPath` that does not collide with `reservedPaths`
// (and optionally also avoids existing files on disk).
[[nodiscard]] std::filesystem::path uniqueOutputPathForQueue(
    const std::filesystem::path& desiredPath,
    std::span<const std::filesystem::path> reservedPaths,
    bool avoidExistingOnDisk);

// Builds a queue entry with an immutable frozen copy of `liveProject` and its `SequenceSnapshot`.
// When `adaptUprightIfNeeded` is true and `presetWantsUpright` is true on a wide sequence,
// the frozen sequence copy is adapted to 9:16 (1080x1920) without mutating `liveProject`.
[[nodiscard]] core::Result<ExportQueueEntry> buildFrozenQueueEntry(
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
    bool adaptUprightIfNeeded);

// Human-readable summary of resolved settings (e.g. "1920 x 1080 / 30 fps / H.264 / AAC 192 kbps").
[[nodiscard]] std::string describeExportSettings(const ExportSettings& settings);

// Persistence of `export_queue.json` (schemaVersion = 1).
// Any persisted `Working` entry is restored as `Interrupted` on load.
[[nodiscard]] core::Result<std::string> serializeExportQueueToJson(
    const ExportQueueDocument& doc,
    int indent = 2);

[[nodiscard]] ExportQueueLoadResult deserializeExportQueueFromJson(std::string_view jsonText);

[[nodiscard]] core::Result<void> saveExportQueueToFile(
    const ExportQueueDocument& doc,
    const std::filesystem::path& filePath);

[[nodiscard]] ExportQueueLoadResult loadExportQueueFromFile(
    const std::filesystem::path& filePath);

} // namespace cutpro::export_engine
