#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/core/time/time_range.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cutpro::ai {

// Immutable single-channel 8-bit grayscale (`R8`, `1 byte/px`) alpha matte frame.
// Strictly avoids `RGBA8` (`4 bytes/px`) per `AGENTS.md` Section 1 low-RAM rules.
struct AlphaMatteFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t strideBytes = 0;
    core::RationalTime pts{0, core::Rational{1, 1}};
    core::RationalTime duration{0, core::Rational{1, 1}};
    std::vector<std::uint8_t> r8Pixels;

    [[nodiscard]] std::size_t byteSize() const noexcept { return r8Pixels.size(); }
};

struct CpmtFileMetadata {
    std::uint32_t version = 1;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t frameCount = 0;
    std::uint64_t sourceFileSize = 0;
    std::int64_t sourceLastWriteTicks = 0;
    core::TimeRange sourceRange{};
    std::string cacheKey;
    std::string modelId;
    std::uint64_t totalUncompressedBytes = 0;
    std::uint64_t totalCompressedPayloadBytes = 0;
    std::uint64_t fileDiskBytes = 0;
};

// Thread-safe, strictly byte-bounded `R8` alpha matte RAM cache + zlib-compressed `.cpmt`
// on-disk cache manager.
// - On-disk `.cpmt` files store a frame PTS directory table + individual zlib-compressed `R8`
//   frame payloads so playback & export decompress ONLY the active playhead frame on demand.
// - In-memory LRU cache enforces `usedMemoryBytes() <= maxMemoryBytes()` at all times.
class AlphaMatteCache {
public:
    explicit AlphaMatteCache(std::filesystem::path diskCacheDir = {},
                             std::size_t maxMemoryBytes = 32ULL * 1024ULL * 1024ULL,
                             std::uint64_t maxDiskBytes = 512ULL * 1024ULL * 1024ULL);

    [[nodiscard]] static std::string computeCacheKey(
        const std::filesystem::path& canonicalSourcePath,
        std::uint64_t sourceFileSize,
        std::int64_t sourceLastWriteTicks,
        const core::TimeRange& sourceRange,
        std::string_view modelId,
        const std::filesystem::path& customModelPath = {});

    [[nodiscard]] std::filesystem::path cacheFilePathForKey(std::string_view cacheKey) const;
    [[nodiscard]] const std::filesystem::path& diskCacheDirectory() const noexcept {
        return diskCacheDir_;
    }

    // Atomically writes a zlib-compressed `.cpmt` file (`sibling .tmp.*` -> rename), cleaning up
    // the `.tmp.*` file immediately if `stopToken` cancels or an I/O error occurs.
    [[nodiscard]] core::Result<CpmtFileMetadata> saveMatteFile(
        const std::filesystem::path& targetCpmtPath,
        std::string_view cacheKey,
        std::string_view modelId,
        std::uint64_t sourceFileSize,
        std::int64_t sourceLastWriteTicks,
        const core::TimeRange& sourceRange,
        std::span<const std::shared_ptr<const AlphaMatteFrame>> sortedFrames,
        std::stop_token stopToken = {});

    [[nodiscard]] static core::Result<CpmtFileMetadata> inspectMatteFileHeader(
        const std::filesystem::path& cpmtPath);

    // VFR-safe PTS lookup: checks bounded in-memory LRU cache first; on miss, binary-searches
    // `cpmtPath`'s frame PTS table, decompresses the matching `R8` frame into the bounded LRU
    // cache, and returns it.
    [[nodiscard]] std::shared_ptr<const AlphaMatteFrame> lookupFrame(
        std::string_view cacheKey,
        const std::filesystem::path& cpmtPath,
        const core::RationalTime& targetSourcePts);

    void putFrameInMemory(std::string_view cacheKey,
                          std::uint32_t frameIndex,
                          std::shared_ptr<const AlphaMatteFrame> frame);

    void setMaxMemoryBytes(std::size_t maxBytes);
    void setMaxDiskBytes(std::uint64_t maxBytes);
    void enforceDiskQuota();
    void cleanupOrphanedTempFiles() noexcept;
    void clearMemory();

    [[nodiscard]] std::size_t maxMemoryBytes() const;
    [[nodiscard]] std::size_t usedMemoryBytes() const;
    [[nodiscard]] std::size_t cachedFrameCount() const;
    [[nodiscard]] std::uint64_t memoryEvictionCount() const;
    [[nodiscard]] std::uint64_t memoryHitCount() const;
    [[nodiscard]] std::uint64_t diskDecompressCount() const;

private:
    struct FrameDiskEntry {
        core::RationalTime pts;
        core::RationalTime duration;
        std::uint32_t uncompressedBytes = 0;
        std::uint32_t compressedBytes = 0;
        std::uint64_t payloadOffset = 0;
    };

    struct ParsedCpmtIndex {
        CpmtFileMetadata meta;
        std::filesystem::path filePath;
        std::uint64_t cpmtFileSize = 0;
        std::vector<FrameDiskEntry> entries;
    };

    struct RamCacheEntry {
        std::shared_ptr<const AlphaMatteFrame> frame;
        std::list<std::string>::iterator lruIt;
    };

    [[nodiscard]] const ParsedCpmtIndex* ensureIndexLoadedLocked(
        std::string_view cacheKey,
        const std::filesystem::path& cpmtPath);
    void evictMemoryUntilFitsLocked(std::size_t incomingBytes);

    std::filesystem::path diskCacheDir_;
    mutable std::mutex mutex_;
    std::size_t maxMemoryBytes_ = 0;
    std::size_t usedMemoryBytes_ = 0;
    std::uint64_t maxDiskBytes_ = 0;

    std::list<std::string> lruKeys_; // Front = MRU, Back = LRU
    std::unordered_map<std::string, RamCacheEntry> ramFrames_;
    std::unordered_map<std::string, ParsedCpmtIndex> loadedIndices_;

    std::uint64_t memoryEvictions_ = 0;
    std::uint64_t memoryHits_ = 0;
    std::uint64_t diskDecompressions_ = 0;
};

} // namespace cutpro::ai
