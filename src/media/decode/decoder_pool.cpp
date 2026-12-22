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

core::Result<std::shared_ptr<const VideoFrame>> DecoderPool::decodeFrame(
    const std::filesystem::path& filePath,
    const core::RationalTime& targetPts,
    const VideoDecoderOptions& options,
    std::stop_token stopToken) {
    const std::string key = makeKey(filePath, options.hwMode);
    std::unique_ptr<VideoDecoder> checkedOut;

    {
        std::scoped_lock lock(mutex_);
        for (auto it = idleList_.begin(); it != idleList_.end(); ++it) {
            if (it->key == key) {
                checkedOut = std::move(it->decoder);
                idleList_.erase(it);
                ++activeLeases_;
                ++reuseHits_;
                break;
            }
        }

        if (!checkedOut) {
            // Evict LRU idle decoders if opening one more would exceed maxOpenDecoders_
            while (!idleList_.empty() &&
                   (idleList_.size() + activeLeases_ + 1) > maxOpenDecoders_) {
                idleList_.pop_back();
                ++evictions_;
            }
            ++activeLeases_;
        }
    }

    // RAII guard ensures activeLeases_ and checkedOut decoder return cleanly even on errors
    auto returnGuard = [&](VideoDecoder* dec) {
        std::scoped_lock lock(mutex_);
        --activeLeases_;
        if (dec != nullptr) {
            std::unique_ptr<VideoDecoder> owned(dec);
            while (!idleList_.empty() &&
                   (idleList_.size() + activeLeases_ + 1) > maxOpenDecoders_) {
                idleList_.pop_back();
                ++evictions_;
            }
            if ((idleList_.size() + activeLeases_) < maxOpenDecoders_) {
                idleList_.push_front(IdleEntry{key, std::move(owned)});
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

void DecoderPool::clear() {
    std::scoped_lock lock(mutex_);
    idleList_.clear();
}

} // namespace cutpro::media
