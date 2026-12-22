#include <cutpro/media/cache/frame_cache.h>

#include <iterator>
#include <utility>

namespace cutpro::media {

FrameCache::FrameCache(std::size_t maxBytes) : maxBytes_(maxBytes) {}

std::string FrameCache::makeStreamKey(const core::AssetId& assetId, std::string_view variantTag) {
    std::string key;
    key.reserve(assetId.value().size() + 1 + variantTag.size());
    key.append(assetId.value());
    key.push_back('|');
    key.append(variantTag);
    return key;
}

void FrameCache::evictUntilFitsLocked(std::size_t incomingBytes) {
    while (!lruList_.empty() && (usedBytes_ + incomingBytes) > maxBytes_) {
        const LruNode victim = lruList_.back();
        lruList_.pop_back();

        const auto stIt = streams_.find(victim.streamKey);
        if (stIt != streams_.end()) {
            const auto frIt = stIt->second.find(victim.pts);
            if (frIt != stIt->second.end()) {
                const std::size_t bytes = frIt->second.frame->byteSize();
                usedBytes_ = (bytes <= usedBytes_) ? (usedBytes_ - bytes) : 0;
                --frameCount_;
                ++evictions_;
                stIt->second.erase(frIt);
            }
            if (stIt->second.empty()) {
                streams_.erase(stIt);
            }
        }
    }
}

bool FrameCache::putFrame(const core::AssetId& assetId,
                          std::shared_ptr<const VideoFrame> frame,
                          std::string_view variantTag) {
    if (assetId.empty() || frame == nullptr || frame->byteSize() == 0 || !frame->pts.isValid() ||
        frame->pts.isNegative()) {
        return false;
    }

    const std::size_t frameBytes = frame->byteSize();
    const core::RationalTime framePts = frame->pts;
    std::scoped_lock lock(mutex_);

    if (frameBytes > maxBytes_) {
        ++rejectedOversized_;
        return false;
    }

    const std::string streamKey = makeStreamKey(assetId, variantTag);

    // If replacing an existing frame at the exact same PTS, remove its footprint first
    if (const auto stIt = streams_.find(streamKey); stIt != streams_.end()) {
        if (const auto existingIt = stIt->second.find(framePts); existingIt != stIt->second.end()) {
            const std::size_t oldBytes = existingIt->second.frame->byteSize();
            usedBytes_ = (oldBytes <= usedBytes_) ? (usedBytes_ - oldBytes) : 0;
            lruList_.erase(existingIt->second.lruIt);
            stIt->second.erase(existingIt);
            --frameCount_;
            if (stIt->second.empty()) {
                streams_.erase(stIt);
            }
        }
    }

    evictUntilFitsLocked(frameBytes);

    lruList_.push_front(LruNode{streamKey, framePts});
    streams_[streamKey].emplace(framePts, FrameEntry{std::move(frame), lruList_.begin()});
    usedBytes_ += frameBytes;
    ++frameCount_;
    return true;
}

std::shared_ptr<const VideoFrame> FrameCache::getFrameAt(const core::AssetId& assetId,
                                                         const core::RationalTime& targetPts,
                                                         std::string_view variantTag) {
    if (assetId.empty() || !targetPts.isValid() || targetPts.isNegative()) {
        return nullptr;
    }

    const std::string streamKey = makeStreamKey(assetId, variantTag);
    std::scoped_lock lock(mutex_);

    const auto stIt = streams_.find(streamKey);
    if (stIt == streams_.end() || stIt->second.empty()) {
        ++misses_;
        return nullptr;
    }

    StreamTimelineMap& ptsMap = stIt->second;
    const auto upper = ptsMap.upper_bound(targetPts);
    if (upper == ptsMap.begin()) {
        ++misses_;
        return nullptr;
    }

    const auto candIt = std::prev(upper);
    const auto& frame = candIt->second.frame;
    const core::RationalTime endPts = frame->pts + frame->duration;
    if (targetPts >= frame->pts && targetPts < endPts) {
        // Promote to MRU front in O(1)
        lruList_.splice(lruList_.begin(), lruList_, candIt->second.lruIt);
        ++hits_;
        return frame;
    }

    ++misses_;
    return nullptr;
}

void FrameCache::setMaxBytes(std::size_t newMaxBytes) {
    std::scoped_lock lock(mutex_);
    maxBytes_ = newMaxBytes;
    evictUntilFitsLocked(0);
}

void FrameCache::invalidateAsset(const core::AssetId& assetId) {
    if (assetId.empty()) {
        return;
    }
    const std::string prefix = assetId.value() + "|";
    std::scoped_lock lock(mutex_);

    for (auto it = lruList_.begin(); it != lruList_.end();) {
        if (it->streamKey.rfind(prefix, 0) == 0) {
            it = lruList_.erase(it);
        } else {
            ++it;
        }
    }

    for (auto stIt = streams_.begin(); stIt != streams_.end();) {
        if (stIt->first.rfind(prefix, 0) == 0) {
            for (const auto& [_, entry] : stIt->second) {
                const std::size_t b = entry.frame->byteSize();
                usedBytes_ = (b <= usedBytes_) ? (usedBytes_ - b) : 0;
                --frameCount_;
            }
            stIt = streams_.erase(stIt);
        } else {
            ++stIt;
        }
    }
}

void FrameCache::clear() {
    std::scoped_lock lock(mutex_);
    lruList_.clear();
    streams_.clear();
    usedBytes_ = 0;
    frameCount_ = 0;
}

std::size_t FrameCache::maxBytes() const {
    std::scoped_lock lock(mutex_);
    return maxBytes_;
}

std::size_t FrameCache::usedBytes() const {
    std::scoped_lock lock(mutex_);
    return usedBytes_;
}

std::size_t FrameCache::frameCount() const {
    std::scoped_lock lock(mutex_);
    return frameCount_;
}

std::uint64_t FrameCache::hitCount() const {
    std::scoped_lock lock(mutex_);
    return hits_;
}

std::uint64_t FrameCache::missCount() const {
    std::scoped_lock lock(mutex_);
    return misses_;
}

std::uint64_t FrameCache::evictionCount() const {
    std::scoped_lock lock(mutex_);
    return evictions_;
}

std::uint64_t FrameCache::rejectedOversizedCount() const {
    std::scoped_lock lock(mutex_);
    return rejectedOversized_;
}

} // namespace cutpro::media
