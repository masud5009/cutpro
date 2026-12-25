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
                                         std::uint32_t height,
                                         core::InputColorProfile inputProfile) {
    const auto bucketMs =
        static_cast<std::int64_t>(std::llround(timestamp.toSecondsDouble() * 1000.0));
    std::string key = assetId.value() + "|" + std::to_string(bucketMs) + "|" +
                      std::to_string(width) + "x" + std::to_string(height);
    if (core::isLogColorProfile(inputProfile)) {
        key += "|";
        key.append(core::toString(inputProfile));
    }
    return key;
}

namespace {

[[nodiscard]] int selectThumbSwsMatrix(core::MatrixCoefficients m) noexcept {
    switch (m) {
        case core::MatrixCoefficients::BT601: return SWS_CS_ITU601;
        case core::MatrixCoefficients::BT2020NCL: return SWS_CS_BT2020;
        default: return SWS_CS_ITU709;
    }
}

void extractLogConvertedThumbnailRgba(const VideoFrame& src,
                                      std::uint32_t targetWidth,
                                      std::uint32_t targetHeight,
                                      core::InputColorProfile inputProfile,
                                      std::vector<std::uint8_t>& outRgba) {
    const bool is10Bit = (src.format == VideoPixelFormat::P010LE);
    const std::size_t bytes = is10Bit ? 2U : 1U;
    const auto readPlane = [bytes](const std::vector<std::uint8_t>& plane,
                                   std::size_t offset) noexcept -> float {
        if (bytes == 1U) {
            return static_cast<float>(plane[offset]) / 255.0f;
        }
        const auto word = static_cast<std::uint32_t>(plane[offset]) |
                          (static_cast<std::uint32_t>(plane[offset + 1U]) << 8U);
        return static_cast<float>(word) / 65472.0f;
    };

    const bool fullRange = (src.colorSpace.range == core::ColorRange::Full);
    const float maxCode = is10Bit ? 1023.0f : 255.0f;
    const float codeScale = is10Bit ? 4.0f : 1.0f;
    const float lumaBlack = fullRange ? 0.0f : 16.0f * codeScale / maxCode;
    const float lumaGain = fullRange ? 1.0f : maxCode / (219.0f * codeScale);
    const float chromaZero = 128.0f * codeScale / maxCode;
    const float chromaGain = fullRange ? 1.0f : maxCode / (224.0f * codeScale);

    float crToR = 1.5748f;
    float cbToG = 0.187324273f;
    float crToG = 0.468124273f;
    float cbToB = 1.8556f;
    if (src.colorSpace.matrix == core::MatrixCoefficients::BT601) {
        crToR = 1.402f;
        cbToG = 0.344136286f;
        crToG = 0.714136286f;
        cbToB = 1.772f;
    } else if (src.colorSpace.matrix == core::MatrixCoefficients::BT2020NCL) {
        crToR = 1.4746f;
        cbToG = 0.164553127f;
        crToG = 0.571353127f;
        cbToB = 1.8814f;
    }

    const bool hasAlpha = src.planeA.size() >= static_cast<std::size_t>(src.width) * src.height;
    outRgba.resize(static_cast<std::size_t>(targetWidth) * targetHeight * 4U);

    auto toByte = [](float v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };

    for (std::uint32_t dy = 0; dy < targetHeight; ++dy) {
        const std::size_t py = std::min<std::size_t>(
            src.height - 1U,
            (static_cast<std::size_t>(dy) * 2U + 1U) * src.height / (2U * targetHeight));
        const std::size_t rowY = py * src.strideY;
        const std::size_t rowUV = (py / 2U) * src.strideUV;
        const std::size_t rowA = py * src.width;

        for (std::uint32_t dx = 0; dx < targetWidth; ++dx) {
            const std::size_t px = std::min<std::size_t>(
                src.width - 1U,
                (static_cast<std::size_t>(dx) * 2U + 1U) * src.width / (2U * targetWidth));
            const std::size_t uv = rowUV + (px / 2U) * 2U * bytes;

            const float y = (readPlane(src.planeY, rowY + px * bytes) - lumaBlack) * lumaGain;
            const float cb = (readPlane(src.planeUV, uv) - chromaZero) * chromaGain;
            const float cr = (readPlane(src.planeUV, uv + bytes) - chromaZero) * chromaGain;

            const core::Vec3 logRgb{
                y + crToR * cr,
                y - cbToG * cb - crToG * cr,
                y + cbToB * cb,
            };
            const core::Vec3 rec709 = core::evaluateInputColorTransform(logRgb, inputProfile, 0.0f);
            const std::size_t outOff =
                (static_cast<std::size_t>(dy) * targetWidth + dx) * 4U;
            outRgba[outOff + 0] = toByte(rec709.x);
            outRgba[outOff + 1] = toByte(rec709.y);
            outRgba[outOff + 2] = toByte(rec709.z);
            outRgba[outOff + 3] = hasAlpha ? src.planeA[rowA + px] : std::uint8_t{255};
        }
    }
}

} // namespace

core::Result<std::shared_ptr<const ThumbnailImage>> ThumbnailCache::extractThumbnail(
    const std::filesystem::path& filePath,
    const core::RationalTime& timestamp,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight,
    std::stop_token stopToken,
    core::InputColorProfile inputProfile) {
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

    auto thumb = std::make_shared<ThumbnailImage>();
    thumb->width = targetWidth;
    thumb->height = targetHeight;
    thumb->timestamp = timestamp;
    thumb->inputProfile = core::isLogColorProfile(inputProfile) ? inputProfile
                                                                : core::InputColorProfile::Rec709;

    if (core::isLogColorProfile(thumb->inputProfile)) {
        extractLogConvertedThumbnailRgba(
            src, targetWidth, targetHeight, thumb->inputProfile, thumb->rgbaPixels);
        return thumb;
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
    const int* coeffs = sws_getCoefficients(selectThumbSwsMatrix(src.colorSpace.matrix));
    const int srcFull = (src.colorSpace.range == core::ColorRange::Full) ? 1 : 0;
    (void)sws_setColorspaceDetails(sws.get(), coeffs, srcFull, coeffs, 1, 0, 1 << 16, 1 << 16);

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
    std::uint32_t targetHeight,
    core::InputColorProfile inputProfile) {
    const std::string key = makeCacheKey(assetId, timestamp, targetWidth, targetHeight, inputProfile);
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
        makeCacheKey(assetId, thumb->timestamp, thumb->width, thumb->height, thumb->inputProfile);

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

void ThumbnailCache::invalidateAsset(const core::AssetId& assetId) {
    if (assetId.empty()) {
        return;
    }
    const std::string prefix = assetId.value() + "|";
    std::scoped_lock lock(cacheMutex_);
    for (auto it = lruKeys_.begin(); it != lruKeys_.end();) {
        if (it->rfind(prefix, 0) == 0) {
            if (const auto eIt = entries_.find(*it); eIt != entries_.end()) {
                const std::size_t b = eIt->second.thumb->byteSize();
                usedBytes_ = (b <= usedBytes_) ? (usedBytes_ - b) : 0;
                entries_.erase(eIt);
            }
            it = lruKeys_.erase(it);
        } else {
            ++it;
        }
    }
}

std::uint64_t ThumbnailCache::requestAsync(const core::AssetId& assetId,
                                           const std::filesystem::path& filePath,
                                           const core::RationalTime& timestamp,
                                           std::uint32_t targetWidth,
                                           std::uint32_t targetHeight,
                                           ThumbnailCallback callback,
                                           core::InputColorProfile inputProfile) {
    if (const auto hit = getCached(assetId, timestamp, targetWidth, targetHeight, inputProfile);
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
            inputProfile,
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
            auto res = extractThumbnail(job->filePath,
                                        job->timestamp,
                                        job->targetWidth,
                                        job->targetHeight,
                                        jobToken,
                                        job->inputProfile);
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
