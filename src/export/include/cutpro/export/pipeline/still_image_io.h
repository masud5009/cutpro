#pragma once

#include <cutpro/ai/imaging/picture.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <filesystem>

namespace cutpro::export_engine {

// Reads PNG, JPEG and BMP with Qt and other formats such as WebP and TIFF with FFmpeg, upright as
// the camera meant it. Pictures above the size limit are read smaller.
[[nodiscard]] core::Result<ai::Picture> readStillImage(const std::filesystem::path& path);

struct StillSaveOptions {
    int jpegQuality = 94;
    bool fast = false; // Larger PNG files that are written much faster
};
// The extension picks PNG or JPEG. JPEG gets a white background where the picture is transparent.
// The file appears only when it is complete.
[[nodiscard]] core::Result<void> writeStillImage(const ai::Picture& picture, const std::filesystem::path& path, const StillSaveOptions& options = {});

} // namespace cutpro::export_engine
