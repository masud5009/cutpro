#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace cutpro::ai {
class AlphaMatteCache;
class ObjectRemovalCache;
} // namespace cutpro::ai

namespace cutpro::export_engine {

struct CoverExportOptions {
    std::filesystem::path outputPath;
    // When unset, uses `snapshot.coverFrameTimestamp()` (defaulting to timeline `0`).
    std::optional<core::RationalTime> timestampOverride;
    // `0` -> full sequence canvas dimensions (`snapshot.width()`, `snapshot.height()`).
    std::uint32_t targetWidth = 0;
    std::uint32_t targetHeight = 0;
    int jpegQuality = 94;
    bool transparentBackground = false; // PNG only: the canvas stays clear where no layer is
    ai::AlphaMatteCache* matteCache = nullptr;
    ai::ObjectRemovalCache* objectRemovalCache = nullptr;
    std::filesystem::path appDataRoot;
};

struct CoverExportReport {
    std::filesystem::path outputPath;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    core::RationalTime renderedTimestamp{0, core::kRate30};
    bool bypassedProxies = true;
};

// Headless full-resolution Cover / Thumbnail exporter (`Qt6::Gui` + `QRhi` only; zero UI deps).
// Strictly enforces `ResolveMode::Export` so proxy files are NEVER used for cover images.
class CoverFrameExporter {
public:
    [[nodiscard]] static core::Result<CoverExportReport> exportCoverImage(
        const core::SequenceSnapshot& snapshot,
        const CoverExportOptions& options);
};

} // namespace cutpro::export_engine
