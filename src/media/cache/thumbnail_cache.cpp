#include <cutpro/media/cache/thumbnail_cache.h>

#include <cutpro/media/decode/video_decoder.h>

#include "ffmpeg_raii.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cutpro::media {

ThumbnailCache::ThumbnailCache(std::size_t maxBytes)
    : maxBytes_(maxBytes),
      workerThread_([this](std::stop_token st) { workerLoop(std::move(st)); }) {}

ThumbnailCache::~ThumbnailCache() {
    workerThread_.request_stop();
    {
        std::scoped_lock lock(jobMutex_);
        for (auto& [_, src] : activeStopSources_) {
            src.request_stop();
        }
        for (auto& job : queue_) {
            job.stopSource.request_stop();
        }
        queue_.clear();
    }
    jobCv_.notify_all();
}

std::string ThumbnailCache::makeCacheKey(const core::AssetId& assetId,
                                         const core::RationalTime& timestamp,
                                         std::uint32_t width,
                                         std::uint32_t height) {
    const auto bucketMs =
        static_cast<std::int64_t>(std::llround(timestamp.toSecondsDouble() * 1000.0));
    return assetId.value() + "|" + std::to_string(bucketMs) + "|" + std::to_string(width) + "x" +
           std::to_string(height);
}

core::Result<std::shared_ptr<const ThumbnailImage>> ThumbnailCache::extractThumbnail(
    const std::filesystem::path& filePath,
    const core::RationalTime& timestamp,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight,
    std::stop_token stopToken) {
    if (targetWidth == 0 || targetHeight == 0) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Thumbnail target dimensions must be > 0");
    }
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Thumbnail extraction cancelled");
    }

    VideoDecoderOptions decOpts;
    decOpts.hwMode = HwAccelMode::Auto;
    decOpts.allowSoftwareFallback = true;

    auto decRes = VideoDecoder::open(filePath, decOpts);
    if (!decRes) {
        return core::Err(decRes.error().code, decRes.error().message);
    }

    auto frameRes = decRes.value()->decodeFrameAt(timestamp, stopToken);
    if (!frameRes) {
        return core::Err(frameRes.error().code, frameRes.error().message);
    }
    const VideoFrame& src = *frameRes.value();

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::InvalidState, "Thumbnail extraction cancelled");
    }

    const AVPixelFormat srcFmt =
        (src.format == VideoPixelFormat::P010LE) ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;

    ffmpeg::SwsContextPtr sws(sws_getContext(
        static_cast<int>(src.width),
        static_cast<int>(src.height),
        srcFmt,
        static_cast<int>(targetWidth),
        static_cast<int>(targetHeight),
        AV_PIX_FMT_RGBA,
        SWS_BILINEAR,
        nullptr,
        nullptr,
        nullptr));
    if (!sws) {
        return core::Err(core::ErrorCode::InvalidState, "sws_getContext failed for thumbnail");
    }

    auto thumb = std::make_shared<ThumbnailImage>();
    thumb->width = targetWidth;
    thumb->height = targetHeight;
    thumb->timestamp = timestamp;
    thumb->rgbaPixels.resize(static_cast<std::size_t>(targetWidth) * targetHeight * 4U);

    const std::uint8_t* srcSlice[4] = {
        src.planeY.data(), src.planeUV.data(), nullptr, nullptr};
    const int srcStride[4] = {
        static_cast<int>(src.strideY), static_cast<int>(src.strideUV), 0, 0};

    std::uint8_t* dstSlice[4] = {thumb->rgbaPixels.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {static_cast<int>(targetWidth * 4U), 0, 0, 0};

    if (sws_scale(
            sws.get(), srcSlice, srcStride, 0, static_cast<int>(src.height), dstSlice, dstStride) <=
        0) {
        return core::Err(core::ErrorCode::InvalidState, "sws_scale failed for thumbnail");
    }

    return thumb;
}

std::shared_ptr<const ThumbnailImage> ThumbnailCache::getCached(
    const core::AssetId& assetId,
    const core::RationalTime& timestamp,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight) {
    const std::string key = makeCacheKey(assetId, timestamp, targetWidth, targetHeight);
    std::scoped_lock lock(cacheMutex_);
    const auto it = entries_.find(key);
    if (it == entries_.end()) {
        return nullptr;
    }
    lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
    return it->second.thumb;
}

bool ThumbnailCache::putCached(const core::AssetId& assetId,
                               std::shared_ptr<const ThumbnailImage> thumb) {
    if (assetId.empty() || thumb == nullptr || thumb->byteSize() == 0) {
        return false;
    }
    const std::size_t bytes = thumb->byteSize();
    const std::string key =
        makeCacheKey(assetId, thumb->timestamp, thumb->width, thumb->height);

    std::scoped_lock lock(cacheMutex_);
    if (bytes > maxBytes_) {
        return false;
    }

    if (const auto existing = entries_.find(key); existing != entries_.end()) {
        const std::size_t oldB = existing->second.thumb->byteSize();
        usedBytes_ = (oldB <= usedBytes_) ? (usedBytes_ - oldB) : 0;
        lruKeys_.erase(existing->second.lruIt);
        entries_.erase(existing);
    }

    while (!lruKeys_.empty() && (usedBytes_ + bytes) > maxBytes_) {
        const std::string victimKey = lruKeys_.back();
        lruKeys_.pop_back();
        if (const auto vIt = entries_.find(victimKey); vIt != entries_.end()) {
            const std::size_t b = vIt->second.thumb->byteSize();
            usedBytes_ = (b <= usedBytes_) ? (usedBytes_ - b) : 0;
            entries_.erase(vIt);
            ++evictions_;
        }
    }

    lruKeys_.push_front(key);
    entries_.emplace(key, CacheEntry{std::move(thumb), lruKeys_.begin()});
    usedBytes_ += bytes;
    return true;
}

std::uint64_t ThumbnailCache::requestAsync(const core::AssetId& assetId,
                                           const std::filesystem::path& filePath,
                                           const core::RationalTime& timestamp,
                                           std::uint32_t targetWidth,
                                           std::uint32_t targetHeight,
                                           ThumbnailCallback callback) {
    if (const auto hit = getCached(assetId, timestamp, targetWidth, targetHeight);
        hit != nullptr) {
        std::uint64_t reqId = 0;
        {
            std::scoped_lock lock(jobMutex_);
            reqId = nextRequestId_++;
        }
        if (callback) {
            callback(reqId, hit);
        }
        return reqId;
    }

    std::uint64_t reqId = 0;
    {
        std::scoped_lock lock(jobMutex_);
        reqId = nextRequestId_++;
        std::stop_source stopSrc;
        activeStopSources_.emplace(reqId, stopSrc);
        queue_.push_back(PendingJob{
            reqId,
            assetId,
            filePath,
            timestamp,
            targetWidth,
            targetHeight,
            std::move(stopSrc),
            std::move(callback),
        });
    }
    jobCv_.notify_one();
    return reqId;
}

void ThumbnailCache::cancelRequest(std::uint64_t requestId) {
    std::scoped_lock lock(jobMutex_);
    if (const auto it = activeStopSources_.find(requestId); it != activeStopSources_.end()) {
        it->second.request_stop();
        activeStopSources_.erase(it);
    }
    queue_.erase(
        std::remove_if(queue_.begin(),
                       queue_.end(),
                       [requestId](const PendingJob& j) noexcept {
                           return j.requestId == requestId;
                       }),
        queue_.end());
}

void ThumbnailCache::workerLoop(std::stop_token workerStop) {
    while (!workerStop.stop_requested()) {
        std::optional<PendingJob> job;
        {
            std::unique_lock lock(jobMutex_);
            jobCv_.wait(lock, workerStop, [this]() { return !queue_.empty(); });
            if (workerStop.stop_requested() || queue_.empty()) {
                return;
            }
            job = std::move(queue_.front());
            queue_.pop_front();
        }

        const std::stop_token jobToken = job->stopSource.get_token();
        if (!jobToken.stop_requested() && !workerStop.stop_requested()) {
            auto res = extractThumbnail(
                job->filePath, job->timestamp, job->targetWidth, job->targetHeight, jobToken);
            if (res && !jobToken.stop_requested()) {
                (void)putCached(job->assetId, res.value());
            }
            if (job->callback && !jobToken.stop_requested() && !workerStop.stop_requested()) {
                job->callback(job->requestId, std::move(res));
            }
        }

        {
            std::scoped_lock lock(jobMutex_);
            activeStopSources_.erase(job->requestId);
        }
    }
}

std::size_t ThumbnailCache::maxBytes() const {
    std::scoped_lock lock(cacheMutex_);
    return maxBytes_;
}

std::size_t ThumbnailCache::usedBytes() const {
    std::scoped_lock lock(cacheMutex_);
    return usedBytes_;
}

std::uint64_t ThumbnailCache::evictionCount() const {
    std::scoped_lock lock(cacheMutex_);
    return evictions_;
}

void ThumbnailCache::clear() {
    std::scoped_lock lock(cacheMutex_);
    lruKeys_.clear();
    entries_.clear();
    usedBytes_ = 0;
}

} // namespace cutpro::media
