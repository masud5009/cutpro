#pragma once

#include <cutpro/core/result.h>
#include <cutpro/export/presets/export_options.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>

namespace cutpro::export_engine {

enum class UpscaleQuality : std::uint8_t {
    Standard = 0, // First-party GPU edge-aware scaler + sharpening & noise control (no model)
    High = 1,     // Optional user-installed Real-ESRGAN ONNX model (BSD-3-Clause)
};

struct UpscaleTargetSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool cappedAt4K = false;
};

// Computes even target dimensions for `2x` or `4x`, preserving aspect ratio and capping inside
// a 4K (`3840x2160` or portrait `2160x3840`) bounding box.
[[nodiscard]] UpscaleTargetSize computeUpscaleTargetSize(std::uint32_t srcW,
                                                         std::uint32_t srcH,
                                                         int scaleFactor) noexcept;

// Conservative disk space estimate (in bytes) including container & safety headroom.
[[nodiscard]] std::uint64_t estimateUpscaleRequiredBytes(std::uint64_t inputFileBytes,
                                                         std::uint32_t srcW,
                                                         std::uint32_t srcH,
                                                         std::uint32_t dstW,
                                                         std::uint32_t dstH,
                                                         double durationSec,
                                                         bool previewOnly) noexcept;

struct UpscaleProgress {
    double progress01 = 0.0;
    std::uint64_t completedFrames = 0;
    std::uint64_t totalFramesEstimate = 0;
    double measuredFps = 0.0;
    double remainingSeconds = 0.0;
    bool paused = false;
    bool pausedForPlayback = false;
    std::string stageText;
};

struct UpscaleRequest {
    std::filesystem::path inputPath;
    std::filesystem::path outputPath;
    int scaleFactor = 2; // 2 or 4
    UpscaleQuality quality = UpscaleQuality::Standard;
    float sharpness = 0.45f;     // [0 .. 1]
    float noiseControl = 0.35f;  // [0 .. 1]
    std::filesystem::path modelPath; // Optional Real-ESRGAN `.onnx` (never downloaded)
    bool previewOnly = false;
    double previewStartSeconds = 0.0;
    double previewSeconds = 2.5;
    HwEncoderPreference hwPreference = HwEncoderPreference::Auto;

    const std::atomic<bool>* pauseFlag = nullptr;     // Checked cleanly between frames
    const std::atomic<bool>* playbackActive = nullptr; // Throttles worker while playing

    // Optional injectable hooks for deterministic unit/integration testing
    std::function<std::uint64_t(const std::filesystem::path&)> queryAvailableBytes;
    bool simulateGpuFailureForTest = false;
    bool simulateDmlFailureForTest = false;
};

struct UpscaleResult {
    std::filesystem::path outputPath;
    std::uint32_t srcWidth = 0;
    std::uint32_t srcHeight = 0;
    std::uint32_t dstWidth = 0;
    std::uint32_t dstHeight = 0;
    bool cappedAt4K = false;
    std::uint64_t encodedVideoFrames = 0;
    std::uint64_t copiedAudioPackets = 0;
    bool reencodedAudio = false;
    double elapsedSeconds = 0.0;
    double measuredFps = 0.0;
    double estimatedFullSeconds = 0.0;
    std::string usedBackend;
    int tileSizeUsed = 0;
    std::string videoEncoderName;
    std::uint64_t fileBytes = 0;
    bool modelUnloaded = true;
};

// Runs full or preview video upscaling on the caller's background thread.
// - Never modifies `request.inputPath`.
// - Preserves audio, rotation display matrix, color metadata, frame PTS, and VFR timing.
// - Checks free disk space first; writes to a unique temp sibling file; removes only its own
//   temp file on cancel or error; atomically renames on success.
// - Unloads any ONNX model lease immediately before returning.
[[nodiscard]] core::Result<UpscaleResult> upscaleVideoFile(
    const UpscaleRequest& request,
    const std::function<void(const UpscaleProgress&)>& onProgress = {},
    std::stop_token stop = {});

} // namespace cutpro::export_engine
