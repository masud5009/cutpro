#pragma once

#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_frame.h>

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

namespace cutpro::ai {

struct StabilizeAnalyzeRequest {
    std::filesystem::path mediaPath;
    core::TimeRange sourceSpan{core::RationalTime{0, core::Rational{30, 1}},
                               core::RationalTime{30, core::Rational{30, 1}}};
    float smoothness = 0.50f;
    float maxAutoCrop = 0.20f;
    bool edgeMirrorPadding = false;
};

struct StabilizeAnalyzeProgress {
    double progress01 = 0.0;
    std::size_t processedFrames = 0;
    float latestConfidence = 1.0f;
    bool pausedForPlayback = false;
};

// Off-UI-thread Video Stabilizer powered by `PlanarPointMotionTracker` (`cutpro_ai::tracking`):
// - Tracks 4-DOF camera motion `(dx, dy, scale, rotation)` directly on NV12/P010LE Y-luminance
//   planes with automatic keyframe re-anchoring across long camera pans.
// - Produces a compact `core::StabilizationSettings` trajectory so live `Smoothness` & `Max Crop`
//   slider adjustments evaluate instantaneously on the GPU without re-analyzing the video!
class VideoStabilizer {
public:
    using ProgressCallback = std::function<void(const StabilizeAnalyzeProgress&)>;
    using CompletionCallback = std::function<void(core::Result<core::StabilizationSettings>)>;

    explicit VideoStabilizer(std::size_t decoderPoolCapacity = 2);
    ~VideoStabilizer();

    VideoStabilizer(const VideoStabilizer&) = delete;
    VideoStabilizer& operator=(const VideoStabilizer&) = delete;

    void setPlaybackActive(bool active) noexcept;
    [[nodiscard]] bool isPlaybackActive() const noexcept {
        return playbackActive_.load(std::memory_order_acquire);
    }

    // Pure in-memory camera-shake trajectory analyzer over decoded `VideoFrame`s.
    [[nodiscard]] static core::Result<core::StabilizationSettings> analyzeFrames(
        std::span<const std::shared_ptr<const media::VideoFrame>> frames,
        float smoothness = 0.50f,
        float maxAutoCrop = 0.20f,
        bool edgeMirrorPadding = false,
        std::stop_token stopToken = {});

    // Bounded-RAM chunked file camera-shake analyzer.
    [[nodiscard]] core::Result<core::StabilizationSettings> analyzeFile(
        const StabilizeAnalyzeRequest& request,
        ProgressCallback onProgress = {},
        std::stop_token stopToken = {});

    bool startAsync(StabilizeAnalyzeRequest request,
                    ProgressCallback onProgress,
                    CompletionCallback onComplete);

    void cancelAsync();
    void waitForIdle();
    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    media::DecoderPool decoderPool_;
    std::atomic<bool> playbackActive_{false};
    std::atomic<bool> running_{false};
    std::jthread worker_;
};

} // namespace cutpro::ai
