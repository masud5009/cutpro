#pragma once

#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/media/decode/video_frame.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cutpro::media {

// Thread-safe, strictly byte-bounded LRU cache of decoded `NV12`/`P010LE` `VideoFrame`s.
// Entries per `(AssetId, variantTag)` are indexed by `pts` so VFR frames are matched by
// half-open interval `[frame.pts, frame.pts + frame.duration)`.
class FrameCache {
public:
    explicit FrameCache(std::size_t maxBytes = 256ULL * 1024ULL * 1024ULL);

    // Inserts `frame` if `frame->byteSize() <= maxBytes()`, evicting LRU frames as needed.
    // Returns false without evicting existing entries if `frame` is null, empty, or larger than `maxBytes()`.
    bool putFrame(const core::AssetId& assetId,
                  std::shared_ptr<const VideoFrame> frame,
                  std::string_view variantTag = "original");

    // VFR-safe lookup returning the cached frame covering `targetPts` (`pts <= targetPts < pts + duration`),
    // promoting it to MRU on hit, or nullptr on miss.
    [[nodiscard]] std::shared_ptr<const VideoFrame> getFrameAt(
        const core::AssetId& assetId,
        const core::RationalTime& targetPts,
        std::string_view variantTag = "original");

    void setMaxBytes(std::size_t newMaxBytes);
    void invalidateAsset(const core::AssetId& assetId);
    void clear();

    [[nodiscard]] std::size_t maxBytes() const;
    [[nodiscard]] std::size_t usedBytes() const;
    [[nodiscard]] std::size_t frameCount() const;
    [[nodiscard]] std::uint64_t hitCount() const;
    [[nodiscard]] std::uint64_t missCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;
    [[nodiscard]] std::uint64_t rejectedOversizedCount() const;

private:
    struct LruNode {
        std::string streamKey;
        core::RationalTime pts;
    };

    struct FrameEntry {
        std::shared_ptr<const VideoFrame> frame;
        std::list<LruNode>::iterator lruIt;
    };

    using StreamTimelineMap = std::map<core::RationalTime, FrameEntry>;

    [[nodiscard]] static std::string makeStreamKey(const core::AssetId& assetId,
                                                   std::string_view variantTag);
    void evictUntilFitsLocked(std::size_t incomingBytes);

    mutable std::mutex mutex_;
    std::size_t maxBytes_ = 0;
    std::size_t usedBytes_ = 0;
    std::size_t frameCount_ = 0;

    // Front = MRU, Back = LRU
    std::list<LruNode> lruList_;
    std::unordered_map<std::string, StreamTimelineMap> streams_;

    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
    std::uint64_t evictions_ = 0;
    std::uint64_t rejectedOversized_ = 0;
};

} // namespace cutpro::media
