#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/media/decode/video_frame.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <vector>

namespace cutpro::media {

struct VideoDecoderOptions {
    HwAccelMode hwMode = HwAccelMode::Auto;
    // When true (default), automatically falls back to multi-threaded CPU decoding if the
    // requested hardware backend is unavailable at open time or fails frame transfer at runtime.
    bool allowSoftwareFallback = true;
    // 2 or 4: frames come out at a half or a quarter of the width and height, for a preview that
    // shows no more. Small pictures stay as they are.
    int shrink = 1;
    // Maximum forward gap decoded sequentially without issuing an av_seek_frame.
    core::RationalTime maxSequentialForwardSpan{2, core::Rational{1, 1}};
    // Deterministic fault-injection hook for unit-testing runtime HW -> SW fallback recovery.
    bool simulateRuntimeHwTransferFailure = false;
};

class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();

    VideoDecoder(VideoDecoder&&) noexcept;
    VideoDecoder& operator=(VideoDecoder&&) noexcept;
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    [[nodiscard]] static core::Result<std::unique_ptr<VideoDecoder>> open(
        const std::filesystem::path& filePath,
        const VideoDecoderOptions& options = {});

    // Decodes and returns the exact frame active at `targetPts` using VFR-safe PTS lookup
    // (`frame.pts <= targetPts < nextFrame.pts`), never assuming `frameIndex / fps`.
    [[nodiscard]] core::Result<std::shared_ptr<const VideoFrame>> decodeFrameAt(
        const core::RationalTime& targetPts,
        std::stop_token stopToken = {});

    // Decodes a bounded forward GOP window covering `[windowStartPts, windowEndPts]` (capped at
    // `maxFrames` to keep RAM strictly bounded) in ascending PTS order with VFR-accurate durations.
    [[nodiscard]] core::Result<std::vector<std::shared_ptr<const VideoFrame>>> decodeRange(
        const core::RationalTime& windowStartPts,
        const core::RationalTime& windowEndPts,
        std::size_t maxFrames = 48,
        std::stop_token stopToken = {});

    [[nodiscard]] ActiveDecodeBackend activeBackend() const noexcept;
    [[nodiscard]] std::uint32_t fallbackCount() const noexcept;
    [[nodiscard]] std::uint64_t seekCount() const noexcept;
    [[nodiscard]] const std::filesystem::path& filePath() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::media
