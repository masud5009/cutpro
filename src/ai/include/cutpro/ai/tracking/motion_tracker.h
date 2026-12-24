#pragma once

#include <cutpro/core/model/mask.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_frame.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

namespace cutpro::ai {

enum class TrackDirection : std::uint8_t {
    Forward = 0,
    Backward = 1,
};

struct MotionTrackerConfig {
    core::TrackerBindingMode mode = core::TrackerBindingMode::PositionScaleRotation;
    int pyramidLevels = 3;                // Coarse-to-fine pyramid depth (1..4)
    int coarseSearchRadiusPx = 14;        // Search radius at coarsest pyramid level
    float minConfidenceThreshold = 0.45f; // Below this ZNCC score, frame is flagged `occluded = true`
    bool stopOnOcclusion = false;         // When true, halts multi-frame run on sustained occlusion
};

struct PlanarTrackFrameResult {
    float centerX = 0.0f;         // Sub-pixel tracked center X in source frame pixels
    float centerY = 0.0f;         // Sub-pixel tracked center Y in source frame pixels
    float scale = 1.0f;           // Tracked uniform scale relative to reference frame (`1.0` at init)
    float rotationDegrees = 0.0f; // Tracked CW rotation in degrees relative to reference frame
    float confidence = 1.0f;      // Zero-mean Normalized Cross-Correlation (`[0.0 .. 1.0]`)
    bool occluded = false;        // True when `confidence < minConfidenceThreshold`
};

// Pure-C++20 pyramidal Y-luminance (`NV12` / `P010LE`, `1 byte/px`) motion tracker:
// - Stage 1: Multi-point Shi-Tomasi corner pyramidal ZNCC + closed-form Procrustes similarity
//   consensus & coarse pyramidal translation search.
// - Stage 2: Damped multi-scale Inverse-Compositional 4-DOF Similarity Gauss-Newton refinement
//   directly against the reference template `T_0` (zero cumulative multi-frame drift!).
class PlanarPointMotionTracker {
public:
    PlanarPointMotionTracker();
    ~PlanarPointMotionTracker();

    PlanarPointMotionTracker(PlanarPointMotionTracker&&) noexcept;
    PlanarPointMotionTracker& operator=(PlanarPointMotionTracker&&) noexcept;
    PlanarPointMotionTracker(const PlanarPointMotionTracker&) = delete;
    PlanarPointMotionTracker& operator=(const PlanarPointMotionTracker&) = delete;

    // Initializes reference template & multi-scale Jacobians from `referenceFrame` inside
    // normalized `roiRectNorm` (`[0..1]^2`).
    [[nodiscard]] core::Result<PlanarTrackFrameResult> initialize(
        const media::VideoFrame& referenceFrame,
        const core::RectF& roiRectNorm,
        const MotionTrackerConfig& config = {});

    // Initializes directly from a raw `1 byte/px` 8-bit luminance buffer (convenient for tests).
    [[nodiscard]] core::Result<PlanarTrackFrameResult> initializeLuma8(
        const std::uint8_t* lumaPlane,
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t strideBytes,
        const core::RectF& roiRectNorm,
        const MotionTrackerConfig& config = {});

    // Tracks the initialized target into `nextFrame` (forward or backward frame step).
    [[nodiscard]] core::Result<PlanarTrackFrameResult> trackFrame(
        const media::VideoFrame& nextFrame);

    [[nodiscard]] core::Result<PlanarTrackFrameResult> trackLuma8(
        const std::uint8_t* lumaPlane,
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t strideBytes);

    [[nodiscard]] bool isInitialized() const noexcept;
    [[nodiscard]] core::Vec2 referenceCenterPx() const noexcept;
    [[nodiscard]] core::Vec2 referenceCenterNorm() const noexcept;
    [[nodiscard]] PlanarTrackFrameResult currentPose() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct MotionTrackJobRequest {
    std::filesystem::path mediaPath;
    core::Clip sourceClip; // Carries `duration`, `sourceIn`, `timeRemap`
    core::Rational sequenceFrameRate{30, 1};
    core::RationalTime startClipLocalTime{0, core::Rational{30, 1}};
    core::RectF initialRoiNorm{0.35f, 0.35f, 0.30f, 0.30f};
    TrackDirection direction = TrackDirection::Forward;
    std::size_t maxFrames = 0; // `0` = track to clip boundary (`0` or `clip.duration`); `1` = 1-frame step!
    MotionTrackerConfig trackerConfig{};
};

struct MotionTrackProgress {
    double progress01 = 0.0;
    std::size_t completedFrames = 0;
    std::size_t totalFrames = 0;
    float latestConfidence = 1.0f;
    bool occluded = false;
    bool pausedForPlayback = false;
};

struct MotionTrackJobResult {
    core::RationalTime referenceLocalTime{0, core::Rational{30, 1}};
    core::Vec2 referencePivotNorm{0.5f, 0.5f};
    core::RectF initialRoiNorm{};
    float frameAspectWOverH = 16.0f / 9.0f;
    std::vector<core::SimilarityDelta2D> samples;
    float minConfidence = 1.0f;
    float meanConfidence = 1.0f;
    std::size_t occludedFrameCount = 0;
};

// Off-UI-thread Motion Tracking session (`std::jthread`) with `DecoderPool` integration,
// `std::stop_token` cancellation, and automatic playback-active throttling (`AGENTS.md` Rule 2).
class MotionTrackWorker {
public:
    using ProgressCallback = std::function<void(const MotionTrackProgress&)>;
    using CompletionCallback = std::function<void(core::Result<MotionTrackJobResult>)>;

    explicit MotionTrackWorker(std::size_t decoderPoolCapacity = 2);
    ~MotionTrackWorker();

    MotionTrackWorker(const MotionTrackWorker&) = delete;
    MotionTrackWorker& operator=(const MotionTrackWorker&) = delete;

    void setPlaybackActive(bool active) noexcept;
    [[nodiscard]] bool isPlaybackActive() const noexcept {
        return playbackActive_.load(std::memory_order_acquire);
    }

    [[nodiscard]] core::Result<MotionTrackJobResult> run(const MotionTrackJobRequest& request,
                                                         ProgressCallback onProgress = {},
                                                         std::stop_token stopToken = {});

    bool startAsync(MotionTrackJobRequest request,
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
