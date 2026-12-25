#pragma once

#include <cutpro/ai/imaging/picture.h>
#include <cutpro/ai/removal/object_removal_cache.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace cutpro::ai {

using InpaintAreaCallback =
    std::function<core::Result<void>(Picture& picture, const Plane& mask, std::stop_token stop)>;

struct ObjectRemovalJobRequest {
    std::filesystem::path sourceMediaPath; // Always original media file (never modified)
    core::TimeRange sourceRange;
    core::ObjectRemovalSettings settings;
    std::filesystem::path lamaModelPath;  // Optional user-installed LaMa ONNX model (`<appData>/models/images`)
    std::uint32_t maxWorkingHeight = 0;   // `0` = full native resolution; `720` = quick preview
    std::size_t pieceFrameCount = 16;     // Checkpoint granularity for resumable piece-by-piece work
    InpaintAreaCallback customInpaint;    // Optional override for unit tests
};

struct ObjectRemovalProgress {
    double progress01 = 0.0;
    std::size_t completedFrames = 0;
    std::size_t totalFrames = 0;
    double remainingSeconds = -1.0; // `< 0` while estimating initial throughput
    bool pausedForPlayback = false;
};

struct ObjectRemovalJobResult {
    std::string cacheKey;
    std::filesystem::path cporPath;
    std::vector<core::ObjectTrackSample> resolvedTrack;
    std::uint64_t sourceFileSize = 0;
    std::int64_t sourceLastWriteTicks = 0;
    std::uint32_t refWidth = 0;
    std::uint32_t refHeight = 0;
    std::size_t totalFrames = 0;
    std::size_t newlyProcessedFrames = 0;
    std::size_t resumedFromCacheFrames = 0;
    bool usedLamaModel = false;
};

// Off-UI-thread temporal video object remover (`AGENTS.md` Rules 1-6):
// - Follows box or brush marks through the clip (`trackMarks`), supporting per-frame user corrections.
// - Needs NO AI model: estimates camera motion from background regions outside the dilated object mask,
//   recovers hidden background from earlier & later frames with brightness/chroma matching, fills ONLY
//   never-visible pixels with first-party multi-scale PatchMatch (`ai::removeArea`) — or optionally the
//   user-installed LaMa ONNX model (`ai::removeAreaWithModel`) — and blends feathered edges steadily.
// - Works in bounded streaming pieces (`pieceFrameCount`), saving checkpoints to `ObjectRemovalCache`
//   so cancelled/interrupted runs resume without redoing finished pieces, and never holds a whole clip in RAM.
class VideoObjectRemover {
public:
    using ProgressCallback = std::function<void(const ObjectRemovalProgress&)>;

    VideoObjectRemover(EphemeralModelManager& modelManager,
                       std::shared_ptr<ObjectRemovalCache> cache);

    VideoObjectRemover(const VideoObjectRemover&) = delete;
    VideoObjectRemover& operator=(const VideoObjectRemover&) = delete;

    void setPlaybackActive(bool active) noexcept {
        playbackActive_.store(active, std::memory_order_release);
    }
    [[nodiscard]] bool isPlaybackActive() const noexcept {
        return playbackActive_.load(std::memory_order_acquire);
    }

    // Tracks the user's mark(s) forward and backward across `sourceRange` on low-res YUV planes.
    [[nodiscard]] core::Result<std::vector<core::ObjectTrackSample>> trackMarks(
        const std::filesystem::path& sourceMediaPath,
        const core::TimeRange& sourceRange,
        const core::ObjectRemovalSettings& settings,
        ProgressCallback onProgress = {},
        std::stop_token stopToken = {});

    // Processes `request` in bounded pieces, checkpointing into `ObjectRemovalCache`.
    [[nodiscard]] core::Result<ObjectRemovalJobResult> run(
        const ObjectRemovalJobRequest& request,
        ProgressCallback onProgress = {},
        std::stop_token stopToken = {});

private:
    EphemeralModelManager& modelManager_;
    std::shared_ptr<ObjectRemovalCache> cache_;
    std::atomic<bool> playbackActive_{false};
};

} // namespace cutpro::ai
