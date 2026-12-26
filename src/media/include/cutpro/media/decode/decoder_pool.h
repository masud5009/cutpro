#pragma once

#include <cutpro/core/result.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/decode/video_decoder.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::media {

// Thread-safe bounded LRU pool of open `VideoDecoder` instances so multi-track timelines
// reuse sequential decode cursors without leaking file handles or GPU HW contexts.
class DecoderPool {
public:
    explicit DecoderPool(std::size_t maxOpenDecoders = 8);

    [[nodiscard]] core::Result<std::shared_ptr<const VideoFrame>> decodeFrame(
        const std::filesystem::path& filePath,
        const core::RationalTime& targetPts,
        const VideoDecoderOptions& options = {},
        std::stop_token stopToken = {});

    [[nodiscard]] core::Result<std::vector<std::shared_ptr<const VideoFrame>>> decodeRange(
        const std::filesystem::path& filePath,
        const core::RationalTime& windowStartPts,
        const core::RationalTime& windowEndPts,
        std::size_t maxFrames = 32,
        const VideoDecoderOptions& options = {},
        std::stop_token stopToken = {});

    // Cache-integrated frame resolver with bounded GOP-window reverse prefetch:
    // - Returns `cache.getFrameAt` in `O(1)` on hit.
    // - When `reversePlaybackHint == true` on a cache miss, decodes a bounded forward GOP window
    //   `[max(0, targetPts - reverseWindowSpan), targetPts]` (at most `maxReverseWindowFrames`)
    //   into `cache` in a single forward pass so subsequent backward steps hit `cache` in `O(1)`!
    [[nodiscard]] core::Result<std::shared_ptr<const VideoFrame>> decodeCachedFrame(
        FrameCache& cache,
        const core::AssetId& assetId,
        const std::filesystem::path& filePath,
        std::string_view variantTag,
        const core::RationalTime& targetPts,
        bool reversePlaybackHint = false,
        const VideoDecoderOptions& options = {},
        std::stop_token stopToken = {},
        core::RationalTime reverseWindowSpan = core::RationalTime{1, core::Rational{1, 1}},
        std::size_t maxReverseWindowFrames = 32);

    [[nodiscard]] std::size_t maxCapacity() const noexcept { return maxOpenDecoders_; }
    [[nodiscard]] std::size_t idleDecoderCount() const;
    [[nodiscard]] std::size_t activeLeaseCount() const;
    [[nodiscard]] std::size_t totalOpenDecoderCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;
    [[nodiscard]] std::uint64_t reuseHitCount() const;

    // Closes the decoders that were not used for this long
    void closeUnusedFor(std::chrono::milliseconds time);
    void clear();

private:
    struct IdleEntry {
        std::string key;
        int shrink = 1;
        std::unique_ptr<VideoDecoder> decoder;
        std::chrono::steady_clock::time_point usedAt = std::chrono::steady_clock::now();
    };

    struct CheckOutResult {
        std::unique_ptr<VideoDecoder> decoder;
        std::uint64_t clearEpoch = 0;
    };

    [[nodiscard]] static std::string makeKey(const std::filesystem::path& filePath,
                                             HwAccelMode mode);
    // Takes an idle decoder that fits, and closes one of the same file that makes another size
    [[nodiscard]] CheckOutResult checkOut(const std::string& key, int shrink);

    std::size_t maxOpenDecoders_ = 8;
    mutable std::mutex mutex_;
    // Front = MRU, Back = LRU
    std::list<IdleEntry> idleList_;
    std::size_t activeLeases_ = 0;
    std::uint64_t clearEpoch_ = 0;
    std::uint64_t evictions_ = 0;
    std::uint64_t reuseHits_ = 0;
};

} // namespace cutpro::media
