#include <cutpro/media/decode/decoder_pool.h>

#include "ffmpeg_raii.h"

#include <algorithm>

namespace cutpro::media {

DecoderPool::DecoderPool(std::size_t maxOpenDecoders)
    : maxOpenDecoders_(std::max<std::size_t>(1, maxOpenDecoders)) {}

std::string DecoderPool::makeKey(const std::filesystem::path& filePath, HwAccelMode mode) {
    return ffmpeg::pathToUtf8Url(filePath.lexically_normal()) + "#" +
           std::to_string(static_cast<int>(mode));
}

DecoderPool::CheckOutResult DecoderPool::checkOut(const std::string& key, int shrink) {
    std::scoped_lock lock(mutex_);
    std::unique_ptr<VideoDecoder> found;
    for (auto it = idleList_.begin(); it != idleList_.end();) {
        if (it->key != key) {
            ++it;
        } else if (it->shrink != shrink) {
            it = idleList_.erase(it);
            ++evictions_;
        } else {
            found = std::move(it->decoder);
            idleList_.erase(it);
            ++reuseHits_;
            break;
        }
    }
    if (!found) {
        // Evict LRU idle decoders if opening one more would exceed maxOpenDecoders_
        while (!idleList_.empty() && (idleList_.size() + activeLeases_ + 1) > maxOpenDecoders_) {
            idleList_.pop_back();
            ++evictions_;
        }
    }
    ++activeLeases_;
    return CheckOutResult{std::move(found), clearEpoch_};
}

core::Result<std::shared_ptr<const VideoFrame>> DecoderPool::decodeFrame(
    const std::filesystem::path& filePath,
    const core::RationalTime& targetPts,
    const VideoDecoderOptions& options,
    std::stop_token stopToken) {
    const std::string key = makeKey(filePath, options.hwMode);
    CheckOutResult checkedOutRes = checkOut(key, options.shrink);
    std::unique_ptr<VideoDecoder> checkedOut = std::move(checkedOutRes.decoder);
    const std::uint64_t checkoutEpoch = checkedOutRes.clearEpoch;

    // RAII guard ensures activeLeases_ and checkedOut decoder return cleanly even on errors.
    // If `clear()` ran while this lease was active, drop the decoder immediately instead of
    // returning it to `idleList_` so closed-project file handles are never retained.
    auto returnGuard = [&](VideoDecoder* dec) {
        std::scoped_lock lock(mutex_);
        --activeLeases_;
        if (dec != nullptr) {
            std::unique_ptr<VideoDecoder> owned(dec);
            if (checkoutEpoch != clearEpoch_) {
                ++evictions_;
                return;
            }
            while (!idleList_.empty() &&
                   (idleList_.size() + activeLeases_ + 1) > maxOpenDecoders_) {
                idleList_.pop_back();
                ++evictions_;
            }
            if ((idleList_.size() + activeLeases_) < maxOpenDecoders_) {
                idleList_.push_front(IdleEntry{key, options.shrink, std::move(owned)});
            } else {
                ++evictions_;
            }
        }
    };

    if (!checkedOut) {
        auto opened = VideoDecoder::open(filePath, options);
        if (!opened) {
            returnGuard(nullptr);
            return core::Err(opened.error().code, opened.error().message);
        }
        checkedOut = std::move(opened.value());
    }

    auto frameRes = checkedOut->decodeFrameAt(targetPts, stopToken);
    returnGuard(checkedOut.release());
    return frameRes;
}

core::Result<std::vector<std::shared_ptr<const VideoFrame>>> DecoderPool::decodeRange(
    const std::filesystem::path& filePath,
    const core::RationalTime& windowStartPts,
    const core::RationalTime& windowEndPts,
    std::size_t maxFrames,
    const VideoDecoderOptions& options,
    std::stop_token stopToken) {
    const std::string key = makeKey(filePath, options.hwMode);
    CheckOutResult checkedOutRes = checkOut(key, options.shrink);
    std::unique_ptr<VideoDecoder> checkedOut = std::move(checkedOutRes.decoder);
    const std::uint64_t checkoutEpoch = checkedOutRes.clearEpoch;

    auto returnGuard = [&](VideoDecoder* dec) {
        std::scoped_lock lock(mutex_);
        --activeLeases_;
        if (dec != nullptr) {
            std::unique_ptr<VideoDecoder> owned(dec);
            if (checkoutEpoch != clearEpoch_) {
                ++evictions_;
                return;
            }
            while (!idleList_.empty() &&
                   (idleList_.size() + activeLeases_ + 1) > maxOpenDecoders_) {
                idleList_.pop_back();
                ++evictions_;
            }
            if ((idleList_.size() + activeLeases_) < maxOpenDecoders_) {
                idleList_.push_front(IdleEntry{key, options.shrink, std::move(owned)});
            } else {
                ++evictions_;
            }
        }
    };

    if (!checkedOut) {
        auto opened = VideoDecoder::open(filePath, options);
        if (!opened) {
            returnGuard(nullptr);
            return core::Err(opened.error().code, opened.error().message);
        }
        checkedOut = std::move(opened.value());
    }

    auto rangeRes = checkedOut->decodeRange(windowStartPts, windowEndPts, maxFrames, stopToken);
    returnGuard(checkedOut.release());
    return rangeRes;
}

core::Result<std::shared_ptr<const VideoFrame>> DecoderPool::decodeCachedFrame(
    FrameCache& cache,
    const core::AssetId& assetId,
    const std::filesystem::path& filePath,
    std::string_view variantTag,
    const core::RationalTime& targetPts,
    bool reversePlaybackHint,
    const VideoDecoderOptions& options,
    std::stop_token stopToken,
    core::RationalTime reverseWindowSpan,
    std::size_t maxReverseWindowFrames) {
    if (auto hit = cache.getFrameAt(assetId, targetPts, variantTag)) {
        return hit;
    }

    if (!reversePlaybackHint || maxReverseWindowFrames <= 1 ||
        !reverseWindowSpan.isValid() || reverseWindowSpan.value() <= 0) {
        auto singleRes = decodeFrame(filePath, targetPts, options, stopToken);
        if (!singleRes) {
            return singleRes;
        }
        (void)cache.putFrame(assetId, singleRes.value(), variantTag);
        return singleRes;
    }

    const core::Rational rate = targetPts.rate();
    const core::RationalTime zeroPts{0, rate};
    const core::RationalTime rawStart = targetPts - reverseWindowSpan.rescaledTo(rate);
    const core::RationalTime windowStart = (rawStart < zeroPts) ? zeroPts : rawStart;

    auto batchRes = decodeRange(
        filePath, windowStart, targetPts, maxReverseWindowFrames, options, stopToken);
    if (!batchRes || batchRes->empty()) {
        // Fallback to single-frame decode if range decode failed unless cancelled
        if (!batchRes && stopToken.stop_requested()) {
            return core::Err(batchRes.error().code, batchRes.error().message);
        }
        auto singleRes = decodeFrame(filePath, targetPts, options, stopToken);
        if (!singleRes) {
            return singleRes;
        }
        (void)cache.putFrame(assetId, singleRes.value(), variantTag);
        return singleRes;
    }

    // Insert in ascending PTS order so `targetPts` and its immediate reverse predecessors
    // (`targetPts - 1, targetPts - 2, ...`) sit at the MRU front of `FrameCache`!
    std::shared_ptr<const VideoFrame> matched = batchRes->back();
    for (const auto& f : batchRes.value()) {
        if (f != nullptr) {
            (void)cache.putFrame(assetId, f, variantTag);
            if (targetPts >= f->pts && targetPts < (f->pts + f->duration)) {
                matched = f;
            }
        }
    }

    return matched;
}

std::size_t DecoderPool::idleDecoderCount() const {
    std::scoped_lock lock(mutex_);
    return idleList_.size();
}

std::size_t DecoderPool::activeLeaseCount() const {
    std::scoped_lock lock(mutex_);
    return activeLeases_;
}

std::size_t DecoderPool::totalOpenDecoderCount() const {
    std::scoped_lock lock(mutex_);
    return idleList_.size() + activeLeases_;
}

std::uint64_t DecoderPool::evictionCount() const {
    std::scoped_lock lock(mutex_);
    return evictions_;
}

std::uint64_t DecoderPool::reuseHitCount() const {
    std::scoped_lock lock(mutex_);
    return reuseHits_;
}

void DecoderPool::closeUnusedFor(std::chrono::milliseconds time) {
    const auto limit = std::chrono::steady_clock::now() - time;
    std::scoped_lock lock(mutex_);
    while (!idleList_.empty() && idleList_.back().usedAt <= limit) { // The newest are in front
        idleList_.pop_back();
        ++evictions_;
    }
}

void DecoderPool::clear() {
    std::scoped_lock lock(mutex_);
    ++clearEpoch_;
    idleList_.clear();
}

} // namespace cutpro::media
