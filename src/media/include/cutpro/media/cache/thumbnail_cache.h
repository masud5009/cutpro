#pragma once

#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cutpro::media {

struct ThumbnailImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    core::RationalTime timestamp{0, core::Rational{1, 1}};
    core::InputColorProfile inputProfile = core::InputColorProfile::Rec709;
    std::vector<std::uint8_t> rgbaPixels;

    [[nodiscard]] std::size_t byteSize() const noexcept { return rgbaPixels.size(); }
};

using ThumbnailCallback =
    std::function<void(std::uint64_t requestId, core::Result<std::shared_ptr<const ThumbnailImage>>)>;

class ThumbnailCache {
public:
    explicit ThumbnailCache(std::size_t maxBytes = 64ULL * 1024ULL * 1024ULL);
    ~ThumbnailCache();

    ThumbnailCache(const ThumbnailCache&) = delete;
    ThumbnailCache& operator=(const ThumbnailCache&) = delete;

    // Synchronous worker-callable extraction (decodes NV12/P010 at `timestamp`, applies optional
    // `inputProfile` log conversion once, and downscales to small UI thumbnail).
    [[nodiscard]] static core::Result<std::shared_ptr<const ThumbnailImage>> extractThumbnail(
        const std::filesystem::path& filePath,
        const core::RationalTime& timestamp,
        std::uint32_t targetWidth = 160,
        std::uint32_t targetHeight = 90,
        std::stop_token stopToken = {},
        core::InputColorProfile inputProfile = core::InputColorProfile::Rec709);

    // Schedules off-thread background extraction (fast-path invokes callback with cached hit if already resident).
    std::uint64_t requestAsync(const core::AssetId& assetId,
                               const std::filesystem::path& filePath,
                               const core::RationalTime& timestamp,
                               std::uint32_t targetWidth,
                               std::uint32_t targetHeight,
                               ThumbnailCallback callback,
                               core::InputColorProfile inputProfile = core::InputColorProfile::Rec709);

    void cancelRequest(std::uint64_t requestId);

    [[nodiscard]] std::shared_ptr<const ThumbnailImage> getCached(
        const core::AssetId& assetId,
        const core::RationalTime& timestamp,
        std::uint32_t targetWidth,
        std::uint32_t targetHeight,
        core::InputColorProfile inputProfile = core::InputColorProfile::Rec709);

    bool putCached(const core::AssetId& assetId,
                   std::shared_ptr<const ThumbnailImage> thumb);

    void invalidateAsset(const core::AssetId& assetId);

    [[nodiscard]] std::size_t maxBytes() const;
    [[nodiscard]] std::size_t usedBytes() const;
    [[nodiscard]] std::uint64_t evictionCount() const;

    void clear();

private:
    struct PendingJob {
        std::uint64_t requestId = 0;
        core::AssetId assetId;
        std::filesystem::path filePath;
        core::RationalTime timestamp;
        std::uint32_t targetWidth = 160;
        std::uint32_t targetHeight = 90;
        core::InputColorProfile inputProfile = core::InputColorProfile::Rec709;
        std::stop_source stopSource;
        ThumbnailCallback callback;
    };

    struct CacheEntry {
        std::shared_ptr<const ThumbnailImage> thumb;
        std::list<std::string>::iterator lruIt;
    };

    [[nodiscard]] static std::string makeCacheKey(
        const core::AssetId& assetId,
        const core::RationalTime& timestamp,
        std::uint32_t width,
        std::uint32_t height,
        core::InputColorProfile inputProfile = core::InputColorProfile::Rec709);

    void workerLoop(std::stop_token workerStop);

    mutable std::mutex cacheMutex_;
    std::size_t maxBytes_ = 0;
    std::size_t usedBytes_ = 0;
    std::uint64_t evictions_ = 0;
    std::list<std::string> lruKeys_;
    std::unordered_map<std::string, CacheEntry> entries_;

    std::mutex jobMutex_;
    std::condition_variable_any jobCv_;
    std::uint64_t nextRequestId_ = 1;
    std::deque<PendingJob> queue_;
    std::unordered_map<std::uint64_t, std::stop_source> activeStopSources_;
    std::jthread workerThread_;
};

} // namespace cutpro::media
