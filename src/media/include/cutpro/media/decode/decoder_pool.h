#pragma once

#include <cutpro/core/result.h>
#include <cutpro/media/decode/video_decoder.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>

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

    [[nodiscard]] std::size_t maxCapacity() const noexcept { return maxOpenDecoders_; }
    [[nodiscard]] std::size_t idleDecoderCount() const;
    [[nodiscard]] std::size_t activeLeaseCount() const;
    [[nodiscard]] std::size_t totalOpenDecoderCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;
    [[nodiscard]] std::uint64_t reuseHitCount() const;

    void clear();

private:
    struct IdleEntry {
        std::string key;
        std::unique_ptr<VideoDecoder> decoder;
    };

    [[nodiscard]] static std::string makeKey(const std::filesystem::path& filePath,
                                             HwAccelMode mode);

    std::size_t maxOpenDecoders_ = 8;
    mutable std::mutex mutex_;
    // Front = MRU, Back = LRU
    std::list<IdleEntry> idleList_;
    std::size_t activeLeases_ = 0;
    std::uint64_t evictions_ = 0;
    std::uint64_t reuseHits_ = 0;
};

} // namespace cutpro::media
