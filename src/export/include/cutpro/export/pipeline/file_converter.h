#pragma once

#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/result.h>
#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/presets/export_options.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>

namespace cutpro::export_engine {

// Converts and compresses single files without a project.

[[nodiscard]] core::Result<core::MediaAsset> probeForConversion(const std::filesystem::path& file);
[[nodiscard]] ExportSource sourceOf(const core::MediaAsset& asset, std::uint64_t fileBytes) noexcept;

// Whether the streams fit into the container as they are, so that only the wrapping changes.
[[nodiscard]] bool canCopyStreams(const core::MediaAsset& asset, ExportContainer container) noexcept;
[[nodiscard]] core::Result<ExportResult> copyStreams(const std::filesystem::path& input,
                                                     const std::filesystem::path& output,
                                                     ExportContainer container,
                                                     const ExportProgressCallback& onProgress = {},
                                                     std::stop_token stopToken = {});

// Renders the file through the same pipeline as a project. Never writes over `asset`'s own file.
[[nodiscard]] core::Result<ExportResult> convertFile(const core::MediaAsset& asset,
                                                     const std::filesystem::path& output,
                                                     const ExportOptions& options,
                                                     const ExportProgressCallback& onProgress = {},
                                                     std::stop_token stopToken = {});

} // namespace cutpro::export_engine
