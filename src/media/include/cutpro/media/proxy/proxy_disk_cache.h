#pragma once

#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace cutpro::media {

struct ProxyProfile {
    std::uint32_t maxHeight = 540;
    std::uint32_t gopSize = 15;
    std::uint32_t maxBFrames = 0;
    std::uint64_t targetBitrateBps = 2'500'000ULL;
    std::string containerExt = ".mp4";

    [[nodiscard]] static ProxyProfile standard540p() { return ProxyProfile{}; }

    // Short-GOP (`gopSize = 4`, zero B-frames) reverse-scrubbing proxy profile.
    [[nodiscard]] static ProxyProfile reverseScrub540p() {
        ProxyProfile p;
        p.gopSize = 4;
        p.maxBFrames = 0;
        p.targetBitrateBps = 3'200'000ULL;
        return p;
    }

    [[nodiscard]] friend bool operator==(const ProxyProfile&,
                                         const ProxyProfile&) noexcept = default;
};

struct SourceFileSignature {
    std::string canonicalUtf8Path;
    std::uint64_t fileSizeBytes = 0;
    std::int64_t lastWriteTicks = 0;

    [[nodiscard]] friend bool operator==(const SourceFileSignature&,
                                         const SourceFileSignature&) noexcept = default;
};

// Manages on-disk proxy media files inside a dedicated UTF-8 cache directory with:
// - Deterministic cache keys incorporating canonical source path, byte size, last-write time,
//   and `ProxyProfile` (automatically invalidating stale proxies if source media changes).
// - Hard configurable byte quota (`maxDiskBytes`) enforced via LRU eviction.
// - Pinning (`pin`/`unpin`) to protect actively in-use proxies from eviction.
// - Safe atomic publish (`temp file -> replace`) and startup `.tmp.*` orphan cleanup.
class ProxyDiskCache {
public:
    explicit ProxyDiskCache(std::filesystem::path cacheDir,
                            std::uint64_t maxDiskBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL);

    // Scans `cacheDir()` and deletes any leftover `.tmp.*` files from interrupted runs.
    std::size_t cleanupTempFiles();

    [[nodiscard]] static core::Result<SourceFileSignature> readSourceSignature(
        const std::filesystem::path& sourcePath);

    [[nodiscard]] static std::string computeSourceFingerprintHex(const SourceFileSignature& sig);

    [[nodiscard]] static std::string computeCacheKey(const SourceFileSignature& sig,
                                                     const ProxyProfile& profile);

    [[nodiscard]] static core::Result<std::string> computeCacheKeyForFile(
        const std::filesystem::path& sourcePath,
        const ProxyProfile& profile = {});

    // Stateless check verifying `proxyPath` exists, is non-empty, and matches the current
    // on-disk `sourcePath` signature (via embedded `px_<srcHex>_<profHex>` filename or mtime).
    [[nodiscard]] static bool isProxyFileCurrentForSource(
        const std::filesystem::path& sourcePath,
        const std::filesystem::path& proxyPath,
        const ProxyProfile* expectedProfile = nullptr);

    // Looks up a valid cached proxy for `sourcePath` + `profile`, promoting it to MRU on hit.
    // Automatically purges superseded stale proxy files for the same `(sourcePath, profile)` if unpinned.
    [[nodiscard]] std::optional<std::filesystem::path> lookupValidProxy(
        const std::filesystem::path& sourcePath,
        const ProxyProfile& profile = {});

    // Generates a unique sibling `.tmp.<id>` path inside `cacheDir()` for background writing.
    [[nodiscard]] std::filesystem::path makeTempPath(std::string_view cacheKey,
                                                     std::string_view containerExt = ".mp4");

    // Evicts unpinned LRU entries to fit `tempPath` within `maxDiskBytes()` and atomically
    // renames `tempPath` into its final cached proxy path (`px_<cacheKey><ext>`).
    // Deletes `tempPath` on failure so orphaned temp files never remain.
    [[nodiscard]] core::Result<std::filesystem::path> publishTempFile(
        const std::string& cacheKey,
        const std::filesystem::path& tempPath,
        const SourceFileSignature& sourceSig,
        const ProxyProfile& profile);

    bool pin(std::string_view cacheKey);
    bool unpin(std::string_view cacheKey);
    bool pinByPath(const std::filesystem::path& proxyPath);
    bool unpinByPath(const std::filesystem::path& proxyPath);
    void touchByPath(const std::filesystem::path& proxyPath);

    void setMaxDiskBytes(std::uint64_t maxDiskBytes);
    void clearUnpinned();

    [[nodiscard]] const std::filesystem::path& cacheDir() const noexcept { return cacheDir_; }
    [[nodiscard]] std::uint64_t maxDiskBytes() const;
    [[nodiscard]] std::uint64_t usedDiskBytes() const;
    [[nodiscard]] std::size_t entryCount() const;
    [[nodiscard]] std::size_t pinnedEntryCount() const;
    [[nodiscard]] std::uint64_t evictionCount() const;
    [[nodiscard]] std::uint64_t staleInvalidationCount() const;

private:
    struct Entry {
        std::string cacheKey;
        std::filesystem::path proxyPath;
        std::uint64_t sizeBytes = 0;
        std::uint32_t pinCount = 0;
        std::optional<SourceFileSignature> sourceSig;
        ProxyProfile profile;
        std::list<std::string>::iterator lruIt;
    };

    void scanExistingFilesLocked();
    void evictUnpinnedUntilFitsLocked(std::uint64_t incomingBytes);
    [[nodiscard]] static std::string extractCacheKeyFromProxyPath(
        const std::filesystem::path& proxyPath);
    [[nodiscard]] static std::string makeSourceSlotKey(std::string_view canonicalUtf8Path,
                                                       const ProxyProfile& profile);

    std::filesystem::path cacheDir_;
    mutable std::mutex mutex_;
    std::uint64_t maxDiskBytes_ = 0;
    std::uint64_t usedDiskBytes_ = 0;
    std::uint64_t tempCounter_ = 1;
    std::uint64_t evictions_ = 0;
    std::uint64_t staleInvalidations_ = 0;

    // Front = MRU, Back = LRU
    std::list<std::string> lruKeys_;
    std::unordered_map<std::string, Entry> entries_;
    std::unordered_map<std::string, std::string> latestKeyBySourceSlot_;
};

} // namespace cutpro::media
