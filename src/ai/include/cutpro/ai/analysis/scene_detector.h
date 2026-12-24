#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_frame.h>

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

namespace cutpro::ai {

struct SceneDetectOptions {
    float threshold = 0.30f; // [0.05 .. 0.95] sensitivity threshold (lower = more cuts)
    core::RationalTime minSceneDuration{10, core::Rational{30, 1}};
    std::optional<core::TimeRange> sourceRange;
};

struct DetectedSceneCut {
    core::RationalTime sourcePts{0, core::Rational{30, 1}};
    float score = 0.0f; // Normalized [0.0 .. 1.0] cut confidence
};

struct SceneDetectProgress {
    double progress01 = 0.0;
    std::size_t analyzedFrames = 0;
    std::size_t detectedCuts = 0;
    bool pausedForPlayback = false;
};

struct SceneDetectResult {
    std::vector<DetectedSceneCut> cuts;
    std::size_t analyzedFrameCount = 0;
};

// Pure-C++20 NV12 / P010LE Y-luminance (`1 byte/px`) off-UI-thread Scene Cut Detector.
// Combines 64-bin normalized luma histogram L1 distance with 4x4 spatial block mean luminance
// variance to detect hard cuts accurately without OpenCV or GPL libraries.
class SceneDetector {
public:
    using ProgressCallback = std::function<void(const SceneDetectProgress&)>;
    using CompletionCallback = std::function<void(core::Result<SceneDetectResult>)>;

    explicit SceneDetector(std::size_t decoderPoolCapacity = 2);
    ~SceneDetector();

    SceneDetector(const SceneDetector&) = delete;
    SceneDetector& operator=(const SceneDetector&) = delete;

    void setPlaybackActive(bool active) noexcept;
    [[nodiscard]] bool isPlaybackActive() const noexcept {
        return playbackActive_.load(std::memory_order_acquire);
    }

    // Pure in-memory analyzer over decoded `VideoFrame` sequences (VFR-safe).
    [[nodiscard]] static core::Result<SceneDetectResult> analyzeFrames(
        std::span<const std::shared_ptr<const media::VideoFrame>> frames,
        const SceneDetectOptions& options = {},
        std::stop_token stopToken = {});

    // Bounded-RAM chunked file analyzer (`32` frames per decode window).
    [[nodiscard]] core::Result<SceneDetectResult> analyzeFile(
        const std::filesystem::path& mediaPath,
        const core::RationalTime& totalAssetDuration,
        const SceneDetectOptions& options = {},
        ProgressCallback onProgress = {},
        std::stop_token stopToken = {});

    bool startAsync(std::filesystem::path mediaPath,
                    core::RationalTime totalAssetDuration,
                    SceneDetectOptions options,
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
