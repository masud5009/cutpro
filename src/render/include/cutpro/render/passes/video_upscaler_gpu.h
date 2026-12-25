#pragma once

#include <cutpro/core/result.h>

#include <cstdint>
#include <memory>
#include <stop_token>
#include <vector>

namespace cutpro::render {

struct GpuUpscaleOptions {
    float sharpness = 0.45f;     // [0 .. 1]
    float noiseControl = 0.35f;  // [0 .. 1]
    int preferredTileSize = 512; // Destination tile edge in pixels (falls back 512 -> 256 -> 128)
    bool simulateFailureForTest = false;
};

// First-party tiled GPU upscaler (`video_upscale.frag` via offscreen `QRhi`).
// Processes frames in bounded overlapping tiles so 4K outputs stay well inside 8 GB shared GPU
// memory and adjacent tile borders match identically with zero seams.
class VideoUpscalerGpu {
public:
    VideoUpscalerGpu();
    ~VideoUpscalerGpu();

    VideoUpscalerGpu(const VideoUpscalerGpu&) = delete;
    VideoUpscalerGpu& operator=(const VideoUpscalerGpu&) = delete;

    // Upscales tightly packed `RGBA8` (`srcW * srcH * 4`) to (`dstW * dstH * 4`).
    // Automatically shrinks tile size on GPU allocation/render failure.
    [[nodiscard]] core::Result<void> upscaleRgba(const std::uint8_t* srcRgba,
                                                 std::uint32_t srcW,
                                                 std::uint32_t srcH,
                                                 std::uint32_t dstW,
                                                 std::uint32_t dstH,
                                                 const GpuUpscaleOptions& options,
                                                 std::vector<std::uint8_t>& outDstRgba,
                                                 int* outTileSizeUsed = nullptr,
                                                 std::stop_token stop = {});

    void release();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::render
