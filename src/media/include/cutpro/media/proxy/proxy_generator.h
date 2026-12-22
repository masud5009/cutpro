#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/result.h>
#include <cutpro/media/proxy/proxy_disk_cache.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

namespace cutpro::media {

enum class ProxyEncoderPreference : std::uint8_t {
    Auto = 0, // Priority: h264_qsv -> h264_amf -> h264_mf (strictly LGPL / OS codecs)
    ForceQSV = 1,
    ForceAMF = 2,
    ForceMediaFoundation = 3,
};

struct ProxyJobOptions {
    ProxyProfile profile{};
    ProxyEncoderPreference encoderPref = ProxyEncoderPreference::Auto;
    bool skipIfAtOrBelowTargetHeight = false;
    bool reuseCachedProxyIfValid = true;
};

struct ProxyJobResult {
    core::AssetId assetId;
    std::filesystem::path proxyPath;
    std::string cacheKey;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string videoEncoderName;
    std::string audioCodecName;
    std::uint64_t encodedFrames = 0;
    double elapsedMs = 0.0;
    bool skippedNotNeeded = false;
    bool reusedExistingCache = false;
};

using ProxyProgressCallback = std::function<void(std::uint64_t jobId, double progress01)>;
using ProxyCompletionCallback =
    std::function<void(std::uint64_t jobId, core::Result<ProxyJobResult> result)>;

// Low-priority off-UI-thread background proxy generator.
// - Encodes scrub-friendly short-GOP H.264 proxies (default 540p, never upscaling) using
//   `h264_qsv` -> `h264_amf` -> `h264_mf` (zero GPL encoders).
// - Preserves exact VFR/CFR frame PTS & durations, `ColorSpace`, rotation, and audio streams.
// - Automatically pauses active transcode work while `setPlaybackActive(true)` so live preview
//   retains full CPU/iGPU headroom on 8 GB integrated-graphics laptops.
// - Writes exclusively to `.tmp.*` files and atomically publishes into `ProxyDiskCache`.
class ProxyGenerator {
public:
    explicit ProxyGenerator(std::shared_ptr<ProxyDiskCache> diskCache);
    ~ProxyGenerator();

    ProxyGenerator(const ProxyGenerator&) = delete;
    ProxyGenerator& operator=(const ProxyGenerator&) = delete;

    // Computes even `(width, height)` preserving aspect ratio and never upscaling if `srcHeight <= maxHeight`.
    [[nodiscard]] static std::pair<std::uint32_t, std::uint32_t> computeTargetDimensions(
        std::uint32_t srcWidth,
        std::uint32_t srcHeight,
        std::uint32_t maxHeight = 540) noexcept;

    std::uint64_t enqueueJob(const core::AssetId& assetId,
                             const std::filesystem::path& sourcePath,
                             const ProxyJobOptions& options = {},
                             ProxyProgressCallback onProgress = {},
                             ProxyCompletionCallback onComplete = {});

    [[nodiscard]] core::Result<ProxyJobResult> generateBlocking(
        const core::AssetId& assetId,
        const std::filesystem::path& sourcePath,
        const ProxyJobOptions& options = {},
        const ProxyProgressCallback& onProgress = {},
        std::stop_token externalStop = {});

    void cancelJob(std::uint64_t jobId);
    void cancelAllJobs();

    // Pauses/resumes background transcoding during interactive timeline playback.
    void setPlaybackActive(bool active);
    [[nodiscard]] bool isPlaybackActive() const noexcept {
        return playbackActive_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool isWorkerPausedForPlayback() const noexcept {
        return workerPausedForPlayback_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t playbackPauseCount() const noexcept {
        return playbackPauseCount_.load(std::memory_order_relaxed);
    }

private:
    struct QueuedJob {
        std::uint64_t jobId = 0;
        core::AssetId assetId;
        std::filesystem::path sourcePath;
        ProxyJobOptions options;
        std::stop_source stopSource;
        ProxyProgressCallback onProgress;
        ProxyCompletionCallback onComplete;
    };

    void workerLoop(std::stop_token workerStop);
    [[nodiscard]] bool waitIfPlaybackActiveOrCancelled(std::stop_token jobStop,
                                                       std::stop_token workerStop);

    [[nodiscard]] core::Result<ProxyJobResult> executeTranscode(
        std::uint64_t jobId,
        const core::AssetId& assetId,
        const std::filesystem::path& sourcePath,
        const ProxyJobOptions& options,
        const ProxyProgressCallback& onProgress,
        std::stop_token jobStop,
        std::stop_token workerStop);

    std::shared_ptr<ProxyDiskCache> diskCache_;

    mutable std::mutex mutex_;
    std::condition_variable stateCv_;
    std::deque<QueuedJob> queue_;
    std::unordered_map<std::uint64_t, std::stop_source> activeStopSources_;
    std::uint64_t nextJobId_ = 1;

    std::atomic<bool> playbackActive_{false};
    std::atomic<bool> workerPausedForPlayback_{false};
    std::atomic<std::uint64_t> playbackPauseCount_{0};

    std::jthread workerThread_;
};

} // namespace cutpro::media
