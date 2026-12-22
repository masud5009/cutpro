#pragma once

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/runtime/onnx_session_factory.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/ai/segmentation/matting_backend.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>

namespace cutpro::ai {

struct MatteJobRequest {
    std::filesystem::path sourceMediaPath;
    core::TimeRange sourceRange;
    std::string modelId = "modnet-apache2";
    std::filesystem::path modelPath;
    ExecutionProviderPreference providerPreference = ExecutionProviderPreference::Auto;
    std::uint32_t maxMatteHeight = 540;
};

struct MatteJobProgress {
    double progress01 = 0.0;
    std::size_t completedFrames = 0;
    bool pausedForPlayback = false;
};

struct MatteJobResult {
    std::filesystem::path cpmtPath;
    std::string cacheKey;
    std::string activeProvider;
    bool fellBackToCpu = false;
    std::size_t frameCount = 0;
    std::uint64_t sourceFileSize = 0;
    std::int64_t sourceLastWriteTicks = 0;
    std::uint64_t uncompressedBytes = 0;
    std::uint64_t diskBytes = 0;
    bool reusedExistingDiskCache = false;
};

// Off-UI-thread AI Video Background Removal orchestrator:
// - Decodes clip range frames in bounded GOP chunks (`VideoDecoder::decodeRange`),
// - Acquires `Ort::Session` ephemerally via `EphemeralModelManager` (destroying it immediately on exit),
// - Pauses automatically when `setPlaybackActive(true)` so live preview stays smooth on iGPUs,
// - Publishes a zlib-compressed `R8` `.cpmt` matte atomically into `AlphaMatteCache`.
class VideoBackgroundRemover {
public:
    using ProgressCallback = std::function<void(const MatteJobProgress&)>;
    using CompletionCallback = std::function<void(core::Result<MatteJobResult>)>;

    VideoBackgroundRemover(EphemeralModelManager& modelManager,
                           std::shared_ptr<AlphaMatteCache> matteCache,
                           std::shared_ptr<IMattingBackend> backend = nullptr);
    ~VideoBackgroundRemover();

    VideoBackgroundRemover(const VideoBackgroundRemover&) = delete;
    VideoBackgroundRemover& operator=(const VideoBackgroundRemover&) = delete;

    void setBackend(std::shared_ptr<IMattingBackend> backend);
    void setPlaybackActive(bool active) noexcept;
    [[nodiscard]] bool isPlaybackActive() const noexcept {
        return playbackActive_.load(std::memory_order_acquire);
    }

    [[nodiscard]] core::Result<MatteJobResult> run(const MatteJobRequest& request,
                                                   ProgressCallback onProgress = {},
                                                   std::stop_token stopToken = {});

    bool startAsync(MatteJobRequest request,
                    ProgressCallback onProgress,
                    CompletionCallback onComplete);

    void cancelAsync();
    void waitForIdle();
    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    EphemeralModelManager& modelManager_;
    std::shared_ptr<AlphaMatteCache> matteCache_;
    std::shared_ptr<IMattingBackend> backend_;
    std::atomic<bool> playbackActive_{false};
    std::atomic<bool> running_{false};
    std::jthread worker_;
};

} // namespace cutpro::ai
