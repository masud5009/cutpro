#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class TimelineInterchangeFormat : std::uint8_t {
    Fcp7Xml = 0, // Final Cut Pro 7 XML (`xmeml` version 5), read/written by Premiere Pro & Resolve
    Cmx3600Edl = 1, // CMX 3600 EDL (`.edl`), one video track per file + `* FROM CLIP NAME:`
};

struct InterchangeReportItem {
    std::string category; // e.g. "Color Grade", "Effect", "Title", "Speed Ramp", "Transition"
    std::string detail;   // Plain-English explanation with clip/track name and timecode
};

struct InterchangeReport {
    std::vector<InterchangeReportItem> items;

    [[nodiscard]] bool empty() const noexcept { return items.empty(); }
    [[nodiscard]] std::size_t count() const noexcept { return items.size(); }
};

struct SmpteTimecode {
    int hours = 0;
    int minutes = 0;
    int seconds = 0;
    int frames = 0;
    bool dropFrame = false;

    [[nodiscard]] friend bool operator==(const SmpteTimecode&,
                                         const SmpteTimecode&) noexcept = default;
};

struct TimelineExportOptions {
    TimelineInterchangeFormat format = TimelineInterchangeFormat::Fcp7Xml;
    // Used when sequence rate is 29.97 (`30000/1001`) or 59.94 (`60000/1001`); ignored otherwise.
    bool dropFrame = true;
};

struct ExportedEdlFile {
    std::string trackName;
    std::size_t videoTrackIndex = 0; // 0-based index among exported video tracks
    std::string content;
};

struct TimelineExportPackage {
    TimelineInterchangeFormat format = TimelineInterchangeFormat::Fcp7Xml;
    std::string xmlContent;                 // Populated when `format == Fcp7Xml`
    std::vector<ExportedEdlFile> edlFiles;  // Populated when `format == Cmx3600Edl` (one per video track)
    InterchangeReport report;
};

struct TimelineImportOptions {
    // Fallback rate & size for CMX 3600 EDL files (which do not store resolution or base rate).
    Rational fallbackFrameRate = kRate30;
    std::uint32_t fallbackWidth = 1920;
    std::uint32_t fallbackHeight = 1080;
    // Directory of the `.xml` or `.edl` file, used to resolve relative source filenames.
    std::filesystem::path baseDirectory;
};

struct TimelineImportPackage {
    Sequence sequence;
    std::vector<MediaAsset> assets;
    InterchangeReport report;
};

// Security limits for untrusted `.xml` and `.edl` files.
inline constexpr std::size_t kMaxXmlFileBytes = 32ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t kMaxEdlFileBytes = 8ULL * 1024ULL * 1024ULL;
inline constexpr int kMaxXmlNestingDepth = 64;
inline constexpr std::size_t kMaxXmlElements = 250'000;
inline constexpr std::size_t kMaxInterchangeTracks = 64;
inline constexpr std::size_t kMaxInterchangeClips = 10'000;

// ---- SMPTE Timecode & NTSC Rate Math (Zero Floating-Point Drift) ------------------------------

[[nodiscard]] bool supportsDropFrame(const Rational& rate) noexcept;
[[nodiscard]] std::int64_t nominalTimebaseForRate(const Rational& rate) noexcept;
[[nodiscard]] bool isNtscRate(const Rational& rate) noexcept;
[[nodiscard]] Rational rateFromTimebaseAndNtsc(std::int64_t timebase, bool ntsc) noexcept;

[[nodiscard]] SmpteTimecode frameIndexToSmpteTimecode(std::int64_t frameIndex,
                                                      const Rational& rate,
                                                      bool dropFrame) noexcept;

[[nodiscard]] Result<std::int64_t> smpteTimecodeToFrameIndex(const SmpteTimecode& tc,
                                                             const Rational& rate) noexcept;

[[nodiscard]] std::string formatSmpteTimecode(const SmpteTimecode& tc,
                                              bool forceColonSeparator = false);

[[nodiscard]] std::string formatTimecodeAtRate(const RationalTime& time,
                                               const Rational& rate,
                                               bool dropFrame,
                                               bool forceColonSeparator = false);

[[nodiscard]] Result<SmpteTimecode> parseSmpteTimecodeString(std::string_view text,
                                                             bool defaultDropFrame = false);

// ---- RFC 8089 `file://` URL <-> `std::filesystem::path` (Spaces, Unicode/Bangla, Drive Letters)

[[nodiscard]] std::string pathToFileUrl(const std::filesystem::path& path);
[[nodiscard]] Result<std::filesystem::path> fileUrlOrPathToPath(
    std::string_view urlOrPath,
    const std::filesystem::path& baseDirectory = {});

// ---- Pre-Export Inspection, Export & Import ---------------------------------------------------

// Computes the exact report of unsupported/simplified features without writing any files.
[[nodiscard]] Result<InterchangeReport> inspectSequenceForInterchange(
    const Project& project,
    const SequenceId& sequenceId,
    const TimelineExportOptions& options);

[[nodiscard]] Result<TimelineExportPackage> exportSequenceToInterchange(
    const Project& project,
    const SequenceId& sequenceId,
    const TimelineExportOptions& options);

[[nodiscard]] Result<TimelineImportPackage> importSequenceFromFcp7Xml(
    std::string_view xmlBytes,
    const TimelineImportOptions& options = {});

[[nodiscard]] Result<TimelineImportPackage> importSequenceFromCmx3600Edl(
    std::string_view edlBytes,
    const TimelineImportOptions& options = {});

// File-based helpers (strictly enforce `kMaxXmlFileBytes` / `kMaxEdlFileBytes` before reading).
[[nodiscard]] Result<TimelineImportPackage> loadTimelineInterchangeFile(
    const std::filesystem::path& filePath,
    const TimelineImportOptions& options = {});

// Computes target `.edl` path(s) when exporting multiple video tracks (one video track per file).
[[nodiscard]] std::vector<std::filesystem::path> resolveEdlOutputPaths(
    const std::filesystem::path& primaryPath,
    const std::vector<ExportedEdlFile>& edlFiles);

[[nodiscard]] Result<std::vector<std::filesystem::path>> saveTimelineInterchangeFiles(
    const TimelineExportPackage& package,
    const std::filesystem::path& primaryOutputPath,
    bool allowOverwrite = true);

} // namespace cutpro::core
