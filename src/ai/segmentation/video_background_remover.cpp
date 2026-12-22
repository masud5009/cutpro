#include <cutpro/ai/segmentation/video_background_remover.h>

#include <cutpro/core/model/clip.h>
#include <cutpro/media/decode/video_decoder.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <system_error>
#include <utility>
#include <vector>

namespace cutpro::ai {

VideoBackgroundRemover::VideoBackgroundRemover(EphemeralModelManager& modelManager,
                                               std::shared_ptr<AlphaMatteCache> matteCache,
                                               std::shared_ptr<IMattingBackend> backend)
    : modelManager_(modelManager),
      matteCache_(std::move(matteCache)),
      backend_(backend ? std::move(backend) : std::make_shared<OnnxMattingBackend>()) {}

VideoBackgroundRemover::~VideoBackgroundRemover() {
    cancelAsync();
    waitForIdle();
}

void VideoBackgroundRemover::setBackend(std::shared_ptr<IMattingBackend> backend) {
    backend_ = backend ? std::move(backend) : std::make_shared<OnnxMattingBackend>();
}

void VideoBackgroundRemover::setPlaybackActive(bool active) noexcept {
    playbackActive_.store(active, std::memory_order_release);
}

core::Result<MatteJobResult> VideoBackgroundRemover::run(const MatteJobRequest& request,
                                                         ProgressCallback onProgress,
                                                         std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Background removal cancelled");
    }
    if (!matteCache_ || !backend_) {
        return core::Err(core::ErrorCode::InvalidState,
                         "VideoBackgroundRemover missing cache or backend");
    }
    if (request.sourceMediaPath.empty() || request.sourceRange.duration().value() <= 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Invalid source media path or range for Background Removal");
    }

    std::error_code ec;
    const std::filesystem::path canonicalSrc =
        std::filesystem::weakly_canonical(request.sourceMediaPath, ec);
    const auto [srcSize, srcTicks] = core::captureMediaFileSignature(request.sourceMediaPath);
    if (srcSize == 0) {
        return core::Err(core::ErrorCode::NotFound, "Source video file not found on disk");
    }

    const std::string cacheKey = AlphaMatteCache::computeCacheKey(canonicalSrc,
                                                                  srcSize,
                                                                  srcTicks,
                                                                  request.sourceRange,
                                                                  request.modelId,
                                                                  request.modelPath);
    const std::filesystem::path cpmtPath = matteCache_->cacheFilePathForKey(cacheKey);

    // Fast-path: reuse valid existing `.cpmt` cache file without loading ONNX Runtime at all!
    if (const auto existingHeader = AlphaMatteCache::inspectMatteFileHeader(cpmtPath);
        existingHeader.hasValue() && existingHeader->sourceFileSize == srcSize &&
        existingHeader->sourceLastWriteTicks == srcTicks && existingHeader->frameCount > 0) {
        MatteJobResult cached;
        cached.cpmtPath = cpmtPath;
        cached.cacheKey = cacheKey;
        cached.activeProvider = "Cache";
        cached.frameCount = existingHeader->frameCount;
        cached.sourceFileSize = srcSize;
        cached.sourceLastWriteTicks = srcTicks;
        cached.uncompressedBytes = existingHeader->totalUncompressedBytes;
        cached.diskBytes = existingHeader->fileDiskBytes;
        cached.reusedExistingDiskCache = true;
        if (onProgress) {
            onProgress(MatteJobProgress{1.0, cached.frameCount, false});
        }
        return cached;
    }

    media::VideoDecoderOptions decOpts;
    decOpts.hwMode = media::HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;
    auto decRes = media::VideoDecoder::open(request.sourceMediaPath, decOpts);
    if (!decRes) {
        return core::Err(decRes.error().code, decRes.error().message);
    }
    std::unique_ptr<media::VideoDecoder> decoder = std::move(decRes.value());

    const core::RationalTime startPts = request.sourceRange.start();
    const core::RationalTime endPts = request.sourceRange.end();
    const double totalSpanSec = std::max(1e-3, request.sourceRange.duration().toSecondsDouble());

    std::deque<std::shared_ptr<const media::VideoFrame>> decodedWindow;
    core::RationalTime cursorPts = startPts;
    bool reachedRangeEnd = false;

    std::vector<std::shared_ptr<const AlphaMatteFrame>> collectedMattes;

    auto pullNextFrame =
        [&](std::stop_token st) -> core::Result<std::shared_ptr<const media::VideoFrame>> {
        // Respect playback-active throttling (`AGENTS.md` Rule 2) while staying cancel-responsive!
        while (playbackActive_.load(std::memory_order_acquire) && !st.stop_requested()) {
            if (onProgress) {
                const double curProg =
                    std::clamp((cursorPts - startPts).toSecondsDouble() / totalSpanSec, 0.0, 0.95);
                onProgress(MatteJobProgress{curProg, collectedMattes.size(), true});
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (st.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Background removal cancelled");
        }

        if (decodedWindow.empty() && !reachedRangeEnd) {
            auto batchRes = decoder->decodeRange(cursorPts, endPts, 24, st);
            if (!batchRes) {
                return core::Err(batchRes.error().code, batchRes.error().message);
            }
            if (batchRes->empty()) {
                reachedRangeEnd = true;
            } else {
                for (auto& f : batchRes.value()) {
                    if (f && f->pts < endPts) {
                        decodedWindow.push_back(std::move(f));
                    } else {
                        reachedRangeEnd = true;
                    }
                }
                if (!decodedWindow.empty()) {
                    const auto& last = *decodedWindow.back();
                    cursorPts = last.pts + last.duration;
                    if (cursorPts >= endPts) {
                        reachedRangeEnd = true;
                    }
                } else {
                    reachedRangeEnd = true;
                }
            }
        }

        if (decodedWindow.empty()) {
            return std::shared_ptr<const media::VideoFrame>{nullptr};
        }

        auto front = std::move(decodedWindow.front());
        decodedWindow.pop_front();
        return front;
    };

    auto onMatteProduced = [&](std::shared_ptr<const AlphaMatteFrame> matte,
                               std::size_t idx) -> bool {
        if (stopToken.stop_requested() || !matte) {
            return false;
        }
        const double relSec = std::max(0.0, (matte->pts - startPts).toSecondsDouble());
        const double p = std::clamp(relSec / totalSpanSec * 0.92, 0.01, 0.92);
        collectedMattes.push_back(std::move(matte));
        if (onProgress) {
            onProgress(MatteJobProgress{p, idx + 1, false});
        }
        return true;
    };

    const auto sessionRes = backend_->processStream(request.modelPath,
                                                    request.providerPreference,
                                                    modelManager_,
                                                    pullNextFrame,
                                                    onMatteProduced,
                                                    request.maxMatteHeight,
                                                    stopToken);
    if (!sessionRes) {
        return core::Err(sessionRes.error().code, sessionRes.error().message);
    }
    if (collectedMattes.empty()) {
        return core::Err(core::ErrorCode::DecodeError,
                         "No video frames decoded in requested clip range for Background Removal");
    }

    const auto saveRes = matteCache_->saveMatteFile(cpmtPath,
                                                    cacheKey,
                                                    request.modelId,
                                                    srcSize,
                                                    srcTicks,
                                                    request.sourceRange,
                                                    collectedMattes,
                                                    stopToken);
    if (!saveRes) {
        return core::Err(saveRes.error().code, saveRes.error().message);
    }

    if (onProgress) {
        onProgress(MatteJobProgress{1.0, collectedMattes.size(), false});
    }

    MatteJobResult out;
    out.cpmtPath = cpmtPath;
    out.cacheKey = cacheKey;
    out.activeProvider = sessionRes->activeProvider;
    out.fellBackToCpu = sessionRes->fellBackToCpu;
    out.frameCount = saveRes->frameCount;
    out.sourceFileSize = srcSize;
    out.sourceLastWriteTicks = srcTicks;
    out.uncompressedBytes = saveRes->totalUncompressedBytes;
    out.diskBytes = saveRes->fileDiskBytes;
    out.reusedExistingDiskCache = false;
    return out;
}

bool VideoBackgroundRemover::startAsync(MatteJobRequest request,
                                        ProgressCallback onProgress,
                                        CompletionCallback onComplete) {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();
    }

    worker_ = std::jthread([this,
                            req = std::move(request),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete)](std::stop_token st) mutable {
        core::Result<MatteJobResult> res = run(req, std::move(progCb), std::move(st));
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(res));
        }
    });
    return true;
}

void VideoBackgroundRemover::cancelAsync() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void VideoBackgroundRemover::waitForIdle() {
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

} // namespace cutpro::ai
