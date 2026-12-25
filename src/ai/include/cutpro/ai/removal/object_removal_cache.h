#pragma once

#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/media/decode/video_frame.h>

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

// Healed ROI patch for a single source video frame (`NV12` or `P010LE` + 8-bit feathered alpha).
// Stores ONLY the tight even-aligned bounding rectangle of the removed object (`patchW x patchH`),
// never a full RGBA8 frame, keeping 4K memory & disk usage tiny (`AGENTS.md` Section 1).
struct ObjectRemovalPatch {
    media::VideoPixelFormat format = media::VideoPixelFormat::NV12;
    std::uint32_t refWidth = 0;  // Frame width at which this patch was computed
    std::uint32_t refHeight = 0; // Frame height at which this patch was computed
    std::uint32_t patchX = 0;    // Even-aligned left X in `refWidth`
    std::uint32_t patchY = 0;    // Even-aligned top Y in `refHeight`
    std::uint32_t patchW = 0;    // Even-aligned width (`0` when object is off-screen on this frame)
    std::uint32_t patchH = 0;    // Even-aligned height
    core::RationalTime pts{0, core::Rational{1, 1}};
    core::RationalTime duration{1, core::Rational{30, 1}};

    std::vector<std::uint8_t> planeY;     // Tight rows: `patchW * bpp * patchH`
    std::vector<std::uint8_t> planeUV;    // Tight rows: `patchW * bpp * (patchH / 2)` interleaved UV
    std::vector<std::uint8_t> blendAlpha; // Tight rows: `patchW * patchH` (`0` = keep orig, `255` = healed)

    [[nodiscard]] std::size_t byteSize() const noexcept {
        return planeY.size() + planeUV.size() + blendAlpha.size() + sizeof(ObjectRemovalPatch);
    }
};

struct CporCoverageInfo {
    bool exists = false;
    bool coversRange = false;
    std::uint32_t refWidth = 0;
    std::uint32_t refHeight = 0;
    std::size_t totalCachedFrames = 0;
    std::size_t framesInRange = 0;
    std::uint64_t fileDiskBytes = 0;
};

// Thread-safe, strictly byte-bounded RAM + disk (`.cpor`) cache for video object removal:
// - Deterministic cache key includes canonical source path, file size & write timestamp, all user
//   marks, tracked poses, and removal settings (`edgeBlend`, `useLamaModel` + model timestamp).
// - Supports incremental piece-by-piece checkpointing (`mergeAndSaveFrames`) so an interrupted or
//   cancelled run continues from already-finished pieces without holding the clip in memory.
// - Applies cached patches to `media::VideoFrame`s at either native full resolution (Export) or
//   scaled proxy / preview-shrink resolutions (Playback).
class ObjectRemovalCache {
public:
    explicit ObjectRemovalCache(std::filesystem::path diskCacheDir = {},
                                std::size_t maxMemoryBytes = 24ULL * 1024ULL * 1024ULL,
                                std::uint64_t maxDiskBytes = 512ULL * 1024ULL * 1024ULL);

    [[nodiscard]] static std::string computeCacheKey(
        const std::filesystem::path& sourceFilePath,
        std::uint64_t sourceFileSize,
        std::int64_t sourceLastWriteTicks,
        const core::ObjectRemovalSettings& settings,
        std::uint32_t maxWorkingHeight = 0,
        const std::filesystem::path& lamaModelPath = {});

    [[nodiscard]] std::filesystem::path cacheFilePathForKey(std::string_view cacheKey) const;
    [[nodiscard]] const std::filesystem::path& diskCacheDirectory() const noexcept {
        return diskCacheDir_;
    }

    // Inspects whether `<cacheKey>.cpor` exists, matches `(sourceFileSize, sourceLastWriteTicks)`,
    // and covers `requiredSourceRange` without gaps.
    [[nodiscard]] CporCoverageInfo inspectCoverage(
        std::string_view cacheKey,
        std::uint64_t expectedSourceFileSize,
        std::int64_t expectedSourceLastWriteTicks,
        const core::TimeRange& requiredSourceRange) const;

    // Returns sorted `pts` timestamps already stored in `<cacheKey>.cpor` (for resuming after cancel).
    [[nodiscard]] std::vector<core::RationalTime> listCachedFramePts(
        std::string_view cacheKey,
        std::uint32_t expectedRefWidth,
        std::uint32_t expectedRefHeight,
        std::uint64_t expectedSourceFileSize,
        std::int64_t expectedSourceLastWriteTicks) const;

    // Atomically merges `newPatches` into `<cacheKey>.cpor` (preserving any previously saved
    // compressed frame chunks on disk without decompressing them into RAM) and enforces disk quota.
    [[nodiscard]] core::Result<std::uint64_t> mergeAndSaveFrames(
        std::string_view cacheKey,
        std::uint32_t refWidth,
        std::uint32_t refHeight,
        std::uint64_t sourceFileSize,
        std::int64_t sourceLastWriteTicks,
        std::span<const std::shared_ptr<const ObjectRemovalPatch>> newPatches,
        std::stop_token stopToken = {});

    // VFR-safe PTS lookup with bounded in-memory LRU caching.
    [[nodiscard]] std::shared_ptr<const ObjectRemovalPatch> lookupPatch(
        std::string_view cacheKey,
        std::uint64_t expectedSourceFileSize,
        std::int64_t expectedSourceLastWriteTicks,
        const core::RationalTime& targetSourcePts);

    // Blends `patch` onto `frame` (handling matching full resolution as well as scaled proxy /
    // shrunk preview frames, in both `NV12` and `P010LE`).
    [[nodiscard]] static std::shared_ptr<const media::VideoFrame> applyPatchToFrame(
        const std::shared_ptr<const media::VideoFrame>& frame,
        const ObjectRemovalPatch& patch);

    // Convenience helper used by PlaybackController & ExportSession: resolves `cacheKey` (falling
    // back to the `720p` quick-preview cache ONLY when `allowPreviewDraft == true`), looks up the
    // frame at `frame->pts`, and returns the patched `VideoFrame` (or `frame` unchanged on miss).
    [[nodiscard]] std::shared_ptr<const media::VideoFrame> applyCachedRemovalToFrame(
        const core::ObjectRemovalSettings& settings,
        const std::filesystem::path& originalSourcePath,
        const std::shared_ptr<const media::VideoFrame>& frame,
        bool allowPreviewDraft,
        const std::filesystem::path& lamaModelPath = {});

    void removeCacheForKey(std::string_view cacheKey);
    void setMaxMemoryBytes(std::size_t maxBytes);
    void setMaxDiskBytes(std::uint64_t maxBytes);
    void enforceDiskQuota(std::string_view protectedCacheKey = {});
    void cleanupOrphanedTempFiles() noexcept;
    void clearMemory();

    [[nodiscard]] std::size_t maxMemoryBytes() const;
    [[nodiscard]] std::size_t usedMemoryBytes() const;
    [[nodiscard]] std::uint64_t maxDiskBytes() const;
    [[nodiscard]] std::uint64_t usedDiskBytes() const;
    [[nodiscard]] std::uint64_t diskEvictionCount() const;
    [[nodiscard]] std::uint64_t memoryEvictionCount() const;

private:
    struct DiskEntry {
        core::RationalTime pts;
        core::RationalTime duration;
        std::uint8_t pixelFormat = 0;
        std::uint32_t patchX = 0;
        std::uint32_t patchY = 0;
        std::uint32_t patchW = 0;
        std::uint32_t patchH = 0;
        std::uint32_t uncompressedBytes = 0;
        std::uint32_t compressedBytes = 0;
        std::uint64_t payloadOffset = 0;
    };

    struct ParsedIndex {
        std::filesystem::path filePath;
        std::uint64_t fileDiskSize = 0;
        std::uint32_t refWidth = 0;
        std::uint32_t refHeight = 0;
        std::uint64_t sourceFileSize = 0;
        std::int64_t sourceLastWriteTicks = 0;
        std::string cacheKey;
        std::vector<DiskEntry> entries;
    };

    struct RamEntry {
        std::shared_ptr<const ObjectRemovalPatch> patch;
        std::list<std::string>::iterator lruIt;
    };

    [[nodiscard]] const ParsedIndex* ensureIndexLoadedLocked(std::string_view cacheKey) const;
    void evictMemoryUntilFitsLocked(std::size_t incomingBytes);

    std::filesystem::path diskCacheDir_;
    mutable std::mutex mutex_;
    std::size_t maxMemoryBytes_ = 0;
    std::size_t usedMemoryBytes_ = 0;
    std::uint64_t maxDiskBytes_ = 0;

    std::list<std::string> lruKeys_;
    std::unordered_map<std::string, RamEntry> ramPatches_;
    mutable std::unordered_map<std::string, ParsedIndex> loadedIndices_;

    std::uint64_t diskEvictions_ = 0;
    std::uint64_t memoryEvictions_ = 0;
};

} // namespace cutpro::ai
