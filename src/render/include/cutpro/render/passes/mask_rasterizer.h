#pragma once

#include <cutpro/core/model/mask.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/render/graph/render_types.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>

namespace cutpro::render {

// Thread-safe `Qt6::Gui` (`QPainterPath` / `QPainter`) mask rasterizer & Boolean combiner
// backed by a strictly byte-bounded LRU `R8MattePlane` (`1 byte/px`) cache.
// - Evaluates `Rectangle`, `Ellipse`, and closed/open `BezierPath` masks at `clipLocalTime`.
// - Applies signed Euclidean `expansion` (dilate / erode), 3-pass separable `O(W*H)` `feather` blur,
//   per-mask `inverted` & `opacity`, and ordered Boolean `Add` / `Subtract` / `Intersect` combination.
// - Fast-path: returns `nullptr` in `O(N)` with zero allocations when no masks are enabled.
class MaskRasterizer {
public:
    static constexpr std::size_t kDefaultMaxCacheBytes = 32ULL * 1024ULL * 1024ULL; // 32 MB R8 cap

    explicit MaskRasterizer(std::size_t maxCacheBytes = kDefaultMaxCacheBytes);

    [[nodiscard]] std::shared_ptr<const R8MattePlane> rasterizeCombined(
        std::span<const core::Mask> masks,
        const core::RationalTime& clipLocalTime,
        std::uint32_t targetWidth,
        std::uint32_t targetHeight);

    void setMaxCacheBytes(std::size_t maxBytes);
    [[nodiscard]] std::size_t maxCacheBytes() const;
    [[nodiscard]] std::size_t usedCacheBytes() const;
    [[nodiscard]] std::size_t cachedEntryCount() const;
    [[nodiscard]] std::uint64_t cacheHitCount() const;
    [[nodiscard]] std::uint64_t cacheMissCount() const;
    void clearCache();

private:
    struct CacheEntry {
        std::string key;
        std::shared_ptr<const R8MattePlane> plane;
        std::size_t byteSize = 0;
    };

    using LruList = std::list<CacheEntry>;

    void evictToBudgetLocked(std::size_t incomingBytes);

    mutable std::mutex mutex_;
    std::size_t maxCacheBytes_ = kDefaultMaxCacheBytes;
    std::size_t usedCacheBytes_ = 0;
    std::uint64_t hitCount_ = 0;
    std::uint64_t missCount_ = 0;
    LruList lru_;
    std::unordered_map<std::string, LruList::iterator> map_;
};

[[nodiscard]] MaskRasterizer& sharedMaskRasterizer();

} // namespace cutpro::render
