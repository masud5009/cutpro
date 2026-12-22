#include <cutpro/ai/segmentation/alpha_matte_cache.h>

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace cutpro::ai {

namespace {

constexpr char kCpmtMagic[4] = {'C', 'P', 'M', 'T'};
constexpr std::uint32_t kCpmtFormatVersion = 1;

[[nodiscard]] std::string fsPathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::uint64_t fnv1a64(std::string_view data) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char c : data) {
        hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        hash *= 1099511628211ULL;
    }
    return hash;
}

template <typename T>
bool writePod(std::ofstream& ofs, const T& val) {
    static_assert(std::is_trivially_copyable_v<T>);
    ofs.write(reinterpret_cast<const char*>(&val), sizeof(T));
    return ofs.good();
}

template <typename T>
bool readPod(std::ifstream& ifs, T& out) {
    static_assert(std::is_trivially_copyable_v<T>);
    ifs.read(reinterpret_cast<char*>(&out), sizeof(T));
    return ifs.good();
}

bool writeLengthString(std::ofstream& ofs, std::string_view sv) {
    if (sv.size() > 65535U) {
        return false;
    }
    const auto len = static_cast<std::uint32_t>(sv.size());
    if (!writePod(ofs, len)) {
        return false;
    }
    if (len > 0) {
        ofs.write(sv.data(), static_cast<std::streamsize>(len));
    }
    return ofs.good();
}

bool readLengthString(std::ifstream& ifs, std::string& out) {
    std::uint32_t len = 0;
    if (!readPod(ifs, len) || len > 65535U) {
        return false;
    }
    out.resize(len);
    if (len > 0) {
        ifs.read(out.data(), static_cast<std::streamsize>(len));
    }
    return ifs.good();
}

[[nodiscard]] bool atomicReplaceFile(const std::filesystem::path& tempPath,
                                     const std::filesystem::path& finalPath) noexcept {
#if defined(_WIN32)
    return MoveFileExW(tempPath.c_str(),
                       finalPath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(tempPath, finalPath, ec);
    return !ec;
#endif
}

[[nodiscard]] std::string makeRamSlotKey(std::string_view cacheKey, std::uint32_t frameIdx) {
    std::string k;
    k.reserve(cacheKey.size() + 14);
    k.append(cacheKey);
    k.push_back('#');
    k.append(std::to_string(frameIdx));
    return k;
}

} // namespace

AlphaMatteCache::AlphaMatteCache(std::filesystem::path diskCacheDir,
                                 std::size_t maxMemoryBytes,
                                 std::uint64_t maxDiskBytes)
    : diskCacheDir_(std::move(diskCacheDir)),
      maxMemoryBytes_(maxMemoryBytes),
      maxDiskBytes_(maxDiskBytes) {
    if (!diskCacheDir_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(diskCacheDir_, ec);
        cleanupOrphanedTempFiles();
    }
}

std::string AlphaMatteCache::computeCacheKey(const std::filesystem::path& canonicalSourcePath,
                                             std::uint64_t sourceFileSize,
                                             std::int64_t sourceLastWriteTicks,
                                             const core::TimeRange& sourceRange,
                                             std::string_view modelId,
                                             const std::filesystem::path& customModelPath) {
    std::ostringstream oss;
    oss << fsPathToUtf8(canonicalSourcePath) << '|' << sourceFileSize << '|'
        << sourceLastWriteTicks << '|' << sourceRange.start().value() << '/'
        << sourceRange.start().rate().num << ':' << sourceRange.start().rate().den << '+'
        << sourceRange.duration().value() << '/' << sourceRange.duration().rate().num << ':'
        << sourceRange.duration().rate().den << '|' << modelId << '|'
        << fsPathToUtf8(customModelPath);

    const std::uint64_t digest = fnv1a64(oss.str());
    std::ostringstream hex;
    hex << "cpmt_" << std::hex << std::setw(16) << std::setfill('0') << digest;
    return hex.str();
}

std::filesystem::path AlphaMatteCache::cacheFilePathForKey(std::string_view cacheKey) const {
    return diskCacheDir_ / (std::string(cacheKey) + ".cpmt");
}

void AlphaMatteCache::cleanupOrphanedTempFiles() noexcept {
    if (diskCacheDir_.empty()) {
        return;
    }
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(diskCacheDir_, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = fsPathToUtf8(entry.path().filename());
        if (name.find(".tmp.") != std::string::npos) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

core::Result<CpmtFileMetadata> AlphaMatteCache::saveMatteFile(
    const std::filesystem::path& targetCpmtPath,
    std::string_view cacheKey,
    std::string_view modelId,
    std::uint64_t sourceFileSize,
    std::int64_t sourceLastWriteTicks,
    const core::TimeRange& sourceRange,
    std::span<const std::shared_ptr<const AlphaMatteFrame>> sortedFrames,
    std::stop_token stopToken) {
    if (targetCpmtPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Target .cpmt path cannot be empty");
    }
    if (sortedFrames.empty() || sortedFrames[0] == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument,
                         "Cannot write empty AlphaMatteFrame sequence to .cpmt");
    }

    const std::uint32_t frameW = sortedFrames[0]->width;
    const std::uint32_t frameH = sortedFrames[0]->height;
    if (frameW == 0 || frameH == 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid matte dimensions");
    }

    std::error_code ec;
    if (const auto parent = targetCpmtPath.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to create matte cache directory: " + ec.message());
        }
    }

    static std::atomic<std::uint64_t> sTempSeq{1};
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path tempPath = targetCpmtPath;
    tempPath += ".tmp." + std::to_string(ticks) + "_" +
                std::to_string(sTempSeq.fetch_add(1, std::memory_order_relaxed));

    struct TempCleanupGuard {
        std::filesystem::path path;
        bool committed = false;
        ~TempCleanupGuard() {
            if (!committed && !path.empty()) {
                std::error_code rmEc;
                std::filesystem::remove(path, rmEc);
            }
        }
    } tempGuard{tempPath, false};

    // 1. Compress all `R8` frames with zlib `compress2(..., Z_BEST_SPEED)` while checking `stopToken`
    struct CompressedChunk {
        std::vector<std::uint8_t> bytes;
        std::uint32_t rawSize = 0;
    };
    std::vector<CompressedChunk> chunks;
    chunks.reserve(sortedFrames.size());

    std::uint64_t totalRawBytes = 0;
    std::uint64_t totalCompBytes = 0;

    for (const auto& fPtr : sortedFrames) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Matte .cpmt write cancelled");
        }
        if (fPtr == nullptr || fPtr->width != frameW || fPtr->height != frameH ||
            fPtr->r8Pixels.size() < static_cast<std::size_t>(frameW) * frameH) {
            return core::Err(core::ErrorCode::InvalidArgument,
                             "Inconsistent R8 frame buffer inside .cpmt sequence");
        }

        const auto rawLen = static_cast<uLong>(frameW) * static_cast<uLong>(frameH);
        uLongf boundLen = compressBound(rawLen);
        CompressedChunk chunk;
        chunk.rawSize = static_cast<std::uint32_t>(rawLen);
        chunk.bytes.resize(static_cast<std::size_t>(boundLen));

        const int zrc = compress2(chunk.bytes.data(),
                                  &boundLen,
                                  fPtr->r8Pixels.data(),
                                  rawLen,
                                  Z_BEST_SPEED);
        if (zrc != Z_OK) {
            return core::Err(core::ErrorCode::InternalError,
                             "zlib compress2 failed for R8 alpha matte frame");
        }
        chunk.bytes.resize(static_cast<std::size_t>(boundLen));

        totalRawBytes += rawLen;
        totalCompBytes += boundLen;
        chunks.push_back(std::move(chunk));
    }

    // 2. Write header + PTS index table + compressed payloads to sibling `.tmp.*` file
    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return core::Err(core::ErrorCode::IoError,
                             "Failed to open temp file for .cpmt matte save");
        }

        ofs.write(kCpmtMagic, 4);
        const auto frameCount = static_cast<std::uint32_t>(sortedFrames.size());
        const std::int64_t rsNum = sourceRange.start().value();
        const std::int64_t rsDen = sourceRange.start().rate().den;
        const std::int64_t rsRateNum = sourceRange.start().rate().num;
        const std::int64_t rdNum = sourceRange.duration().value();
        const std::int64_t rdDen = sourceRange.duration().rate().den;
        const std::int64_t rdRateNum = sourceRange.duration().rate().num;

        if (!writePod(ofs, kCpmtFormatVersion) || !writePod(ofs, frameW) ||
            !writePod(ofs, frameH) || !writePod(ofs, frameCount) ||
            !writePod(ofs, sourceFileSize) || !writePod(ofs, sourceLastWriteTicks) ||
            !writePod(ofs, rsNum) || !writePod(ofs, rsRateNum) || !writePod(ofs, rsDen) ||
            !writePod(ofs, rdNum) || !writePod(ofs, rdRateNum) || !writePod(ofs, rdDen) ||
            !writeLengthString(ofs, cacheKey) || !writeLengthString(ofs, modelId)) {
            return core::Err(core::ErrorCode::IoError, "Failed while writing .cpmt header");
        }

        // Compute exact starting byte offset of payload section after fixed-size directory table
        // Each directory entry = 4 * int64 (32B) + 2 * uint32 (8B) + 1 * uint64 (8B) = 48 bytes
        const auto dirStartPos = static_cast<std::uint64_t>(ofs.tellp());
        constexpr std::uint64_t kDirEntryBytes = 48ULL;
        std::uint64_t runningPayloadOffset = dirStartPos + kDirEntryBytes * frameCount;

        for (std::size_t i = 0; i < sortedFrames.size(); ++i) {
            const AlphaMatteFrame& f = *sortedFrames[i];
            // Normalize rational representation to `(ticks, rateNum, rateDen)` -> store exact num/den in seconds
            // Note: `RationalTime` stores `value_` ticks at `rate_` (`fps`), so timestamp in seconds =
            // `value * rate.den / rate.num`. Store `(value, rate.num, rate.den)` losslessly!
            // Wait: 4 int64s + 2 uint32s + 1 uint64 = 48 bytes -> let's store `(ptsVal, ptsRateNum, ptsRateDen, durVal)`
            // where `dur` uses `f.pts.rate()` rescaled!
            const core::Rational r = f.pts.rate();
            const core::RationalTime durRescaled =
                f.duration.rescaledTo(r, core::RoundingMode::Nearest);
            const std::int64_t pVal = f.pts.value();
            const std::int64_t rNum = r.num;
            const std::int64_t rDen = r.den;
            const std::int64_t dVal = std::max<std::int64_t>(1, durRescaled.value());
            const auto compSz = static_cast<std::uint32_t>(chunks[i].bytes.size());

            if (!writePod(ofs, pVal) || !writePod(ofs, rNum) || !writePod(ofs, rDen) ||
                !writePod(ofs, dVal) || !writePod(ofs, chunks[i].rawSize) ||
                !writePod(ofs, compSz) || !writePod(ofs, runningPayloadOffset)) {
                return core::Err(core::ErrorCode::IoError,
                                 "Failed while writing .cpmt frame directory");
            }
            runningPayloadOffset += compSz;
        }

        for (const CompressedChunk& chunk : chunks) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Matte .cpmt write cancelled");
            }
            if (!chunk.bytes.empty()) {
                ofs.write(reinterpret_cast<const char*>(chunk.bytes.data()),
                          static_cast<std::streamsize>(chunk.bytes.size()));
                if (!ofs.good()) {
                    return core::Err(core::ErrorCode::IoError,
                                     "Failed while writing .cpmt compressed payload");
                }
            }
        }
        ofs.flush();
        if (!ofs.good()) {
            return core::Err(core::ErrorCode::IoError, "Failed to flush .cpmt temp file");
        }
    }

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Matte .cpmt publish cancelled");
    }

    if (!atomicReplaceFile(tempPath, targetCpmtPath)) {
        return core::Err(core::ErrorCode::IoError, "Atomic rename failed for .cpmt matte file");
    }
    tempGuard.committed = true;

    const auto diskBytes = static_cast<std::uint64_t>(std::filesystem::file_size(targetCpmtPath, ec));

    // Populate/refresh index & bounded RAM cache
    {
        std::scoped_lock lock(mutex_);
        loadedIndices_.erase(std::string(cacheKey));
        for (std::size_t i = 0; i < sortedFrames.size(); ++i) {
            const std::size_t fBytes = sortedFrames[i]->byteSize();
            if (fBytes <= maxMemoryBytes_) {
                const std::string rKey =
                    makeRamSlotKey(cacheKey, static_cast<std::uint32_t>(i));
                if (const auto existing = ramFrames_.find(rKey); existing != ramFrames_.end()) {
                    usedMemoryBytes_ -=
                        std::min(usedMemoryBytes_, existing->second.frame->byteSize());
                    lruKeys_.erase(existing->second.lruIt);
                    ramFrames_.erase(existing);
                }
                evictMemoryUntilFitsLocked(fBytes);
                lruKeys_.push_front(rKey);
                ramFrames_.emplace(rKey, RamCacheEntry{sortedFrames[i], lruKeys_.begin()});
                usedMemoryBytes_ += fBytes;
            }
        }
    }

    enforceDiskQuota();

    CpmtFileMetadata meta;
    meta.version = kCpmtFormatVersion;
    meta.width = frameW;
    meta.height = frameH;
    meta.frameCount = static_cast<std::uint32_t>(sortedFrames.size());
    meta.sourceFileSize = sourceFileSize;
    meta.sourceLastWriteTicks = sourceLastWriteTicks;
    meta.sourceRange = sourceRange;
    meta.cacheKey = std::string(cacheKey);
    meta.modelId = std::string(modelId);
    meta.totalUncompressedBytes = totalRawBytes;
    meta.totalCompressedPayloadBytes = totalCompBytes;
    meta.fileDiskBytes = diskBytes;
    return meta;
}

core::Result<CpmtFileMetadata> AlphaMatteCache::inspectMatteFileHeader(
    const std::filesystem::path& cpmtPath) {
    std::ifstream ifs(cpmtPath, std::ios::binary);
    if (!ifs.is_open()) {
        return core::Err(core::ErrorCode::NotFound, "Could not open .cpmt file");
    }

    char magic[4]{};
    ifs.read(magic, 4);
    if (!ifs.good() || std::memcmp(magic, kCpmtMagic, 4) != 0) {
        return core::Err(core::ErrorCode::ParseError, "Invalid .cpmt magic header");
    }

    CpmtFileMetadata meta;
    std::int64_t rsNum = 0;
    std::int64_t rsRateNum = 1;
    std::int64_t rsDen = 1;
    std::int64_t rdNum = 0;
    std::int64_t rdRateNum = 1;
    std::int64_t rdDen = 1;

    if (!readPod(ifs, meta.version) || meta.version != kCpmtFormatVersion ||
        !readPod(ifs, meta.width) || !readPod(ifs, meta.height) ||
        !readPod(ifs, meta.frameCount) || !readPod(ifs, meta.sourceFileSize) ||
        !readPod(ifs, meta.sourceLastWriteTicks) || !readPod(ifs, rsNum) ||
        !readPod(ifs, rsRateNum) || !readPod(ifs, rsDen) || !readPod(ifs, rdNum) ||
        !readPod(ifs, rdRateNum) || !readPod(ifs, rdDen) ||
        !readLengthString(ifs, meta.cacheKey) || !readLengthString(ifs, meta.modelId)) {
        return core::Err(core::ErrorCode::ParseError, "Corrupt or unsupported .cpmt header");
    }

    const auto startRat = core::Rational::make(rsRateNum, rsDen).valueOr(core::Rational{30, 1});
    const auto durRat = core::Rational::make(rdRateNum, rdDen).valueOr(core::Rational{30, 1});
    meta.sourceRange = core::TimeRange{
        core::RationalTime{rsNum, startRat},
        core::RationalTime{rdNum, durRat},
    };

    for (std::uint32_t i = 0; i < meta.frameCount; ++i) {
        std::int64_t pVal = 0, rNum = 1, rDen = 1, dVal = 1;
        std::uint32_t rawSz = 0, compSz = 0;
        std::uint64_t off = 0;
        if (!readPod(ifs, pVal) || !readPod(ifs, rNum) || !readPod(ifs, rDen) ||
            !readPod(ifs, dVal) || !readPod(ifs, rawSz) || !readPod(ifs, compSz) ||
            !readPod(ifs, off)) {
            return core::Err(core::ErrorCode::ParseError, "Corrupt .cpmt frame directory");
        }
        meta.totalUncompressedBytes += rawSz;
        meta.totalCompressedPayloadBytes += compSz;
    }

    std::error_code ec;
    meta.fileDiskBytes = static_cast<std::uint64_t>(std::filesystem::file_size(cpmtPath, ec));
    return meta;
}

const AlphaMatteCache::ParsedCpmtIndex* AlphaMatteCache::ensureIndexLoadedLocked(
    std::string_view cacheKey,
    const std::filesystem::path& cpmtPath) {
    if (cpmtPath.empty()) {
        return nullptr;
    }

    std::error_code ec;
    if (!std::filesystem::exists(cpmtPath, ec) || ec) {
        return nullptr;
    }
    const auto curDiskSize =
        static_cast<std::uint64_t>(std::filesystem::file_size(cpmtPath, ec));

    const std::string keyStr = cacheKey.empty() ? fsPathToUtf8(cpmtPath) : std::string(cacheKey);
    if (const auto it = loadedIndices_.find(keyStr);
        it != loadedIndices_.end() && it->second.filePath == cpmtPath &&
        it->second.cpmtFileSize == curDiskSize) {
        return &(it->second);
    }

    std::ifstream ifs(cpmtPath, std::ios::binary);
    if (!ifs.is_open()) {
        return nullptr;
    }

    char magic[4]{};
    ifs.read(magic, 4);
    if (!ifs.good() || std::memcmp(magic, kCpmtMagic, 4) != 0) {
        return nullptr;
    }

    ParsedCpmtIndex parsed;
    parsed.filePath = cpmtPath;
    parsed.cpmtFileSize = curDiskSize;

    std::int64_t rsNum = 0, rsRateNum = 1, rsDen = 1;
    std::int64_t rdNum = 0, rdRateNum = 1, rdDen = 1;

    if (!readPod(ifs, parsed.meta.version) || parsed.meta.version != kCpmtFormatVersion ||
        !readPod(ifs, parsed.meta.width) || !readPod(ifs, parsed.meta.height) ||
        !readPod(ifs, parsed.meta.frameCount) || !readPod(ifs, parsed.meta.sourceFileSize) ||
        !readPod(ifs, parsed.meta.sourceLastWriteTicks) || !readPod(ifs, rsNum) ||
        !readPod(ifs, rsRateNum) || !readPod(ifs, rsDen) || !readPod(ifs, rdNum) ||
        !readPod(ifs, rdRateNum) || !readPod(ifs, rdDen) ||
        !readLengthString(ifs, parsed.meta.cacheKey) ||
        !readLengthString(ifs, parsed.meta.modelId)) {
        return nullptr;
    }

    parsed.entries.reserve(parsed.meta.frameCount);
    for (std::uint32_t i = 0; i < parsed.meta.frameCount; ++i) {
        std::int64_t pVal = 0, rNum = 1, rDen = 1, dVal = 1;
        FrameDiskEntry de{};
        if (!readPod(ifs, pVal) || !readPod(ifs, rNum) || !readPod(ifs, rDen) ||
            !readPod(ifs, dVal) || !readPod(ifs, de.uncompressedBytes) ||
            !readPod(ifs, de.compressedBytes) || !readPod(ifs, de.payloadOffset)) {
            return nullptr;
        }
        const auto rat = core::Rational::make(rNum, rDen).valueOr(core::Rational{30, 1});
        de.pts = core::RationalTime{pVal, rat};
        de.duration = core::RationalTime{std::max<std::int64_t>(1, dVal), rat};
        parsed.entries.push_back(de);
    }

    auto [insIt, _] = loadedIndices_.insert_or_assign(keyStr, std::move(parsed));
    return &(insIt->second);
}

std::shared_ptr<const AlphaMatteFrame> AlphaMatteCache::lookupFrame(
    std::string_view cacheKey,
    const std::filesystem::path& cpmtPath,
    const core::RationalTime& targetSourcePts) {
    std::scoped_lock lock(mutex_);

    const std::string effKey = cacheKey.empty() ? fsPathToUtf8(cpmtPath) : std::string(cacheKey);
    const ParsedCpmtIndex* idx = ensureIndexLoadedLocked(effKey, cpmtPath);
    if (idx == nullptr || idx->entries.empty()) {
        return nullptr;
    }

    // VFR-safe binary search for frame `i` where `pts <= targetSourcePts < pts + duration`
    const auto upper = std::upper_bound(
        idx->entries.begin(),
        idx->entries.end(),
        targetSourcePts,
        [](const core::RationalTime& t, const FrameDiskEntry& e) { return t < e.pts; });

    std::size_t chosenIdx = 0;
    if (upper == idx->entries.begin()) {
        chosenIdx = 0;
    } else {
        chosenIdx = static_cast<std::size_t>(std::distance(idx->entries.begin(), upper - 1));
    }

    const std::string ramKey = makeRamSlotKey(effKey, static_cast<std::uint32_t>(chosenIdx));
    if (const auto hitIt = ramFrames_.find(ramKey); hitIt != ramFrames_.end()) {
        lruKeys_.splice(lruKeys_.begin(), lruKeys_, hitIt->second.lruIt);
        ++memoryHits_;
        return hitIt->second.frame;
    }

    // Decompress single requested `R8` frame from `.cpmt` on disk!
    const FrameDiskEntry& de = idx->entries[chosenIdx];
    const std::size_t expectedPixels =
        static_cast<std::size_t>(idx->meta.width) * static_cast<std::size_t>(idx->meta.height);
    if (de.uncompressedBytes != expectedPixels || de.compressedBytes == 0) {
        return nullptr;
    }

    std::ifstream ifs(cpmtPath, std::ios::binary);
    if (!ifs.is_open()) {
        return nullptr;
    }
    ifs.seekg(static_cast<std::streamoff>(de.payloadOffset), std::ios::beg);
    if (!ifs.good()) {
        return nullptr;
    }

    std::vector<std::uint8_t> compBuf(de.compressedBytes);
    ifs.read(reinterpret_cast<char*>(compBuf.data()),
             static_cast<std::streamsize>(de.compressedBytes));
    if (!ifs.good()) {
        return nullptr;
    }

    auto frame = std::make_shared<AlphaMatteFrame>();
    frame->width = idx->meta.width;
    frame->height = idx->meta.height;
    frame->strideBytes = idx->meta.width;
    frame->pts = de.pts;
    frame->duration = de.duration;
    frame->r8Pixels.resize(expectedPixels);

    uLongf destLen = static_cast<uLongf>(expectedPixels);
    const int zrc = uncompress(
        frame->r8Pixels.data(), &destLen, compBuf.data(), static_cast<uLong>(compBuf.size()));
    if (zrc != Z_OK || destLen != expectedPixels) {
        return nullptr;
    }

    ++diskDecompressions_;

    if (expectedPixels <= maxMemoryBytes_) {
        evictMemoryUntilFitsLocked(expectedPixels);
        lruKeys_.push_front(ramKey);
        ramFrames_.emplace(ramKey, RamCacheEntry{frame, lruKeys_.begin()});
        usedMemoryBytes_ += expectedPixels;
    }

    return frame;
}

void AlphaMatteCache::putFrameInMemory(std::string_view cacheKey,
                                       std::uint32_t frameIndex,
                                       std::shared_ptr<const AlphaMatteFrame> frame) {
    if (!frame || frame->byteSize() == 0) {
        return;
    }
    std::scoped_lock lock(mutex_);
    const std::size_t bytes = frame->byteSize();
    if (bytes > maxMemoryBytes_) {
        return;
    }
    const std::string rKey = makeRamSlotKey(cacheKey, frameIndex);
    if (const auto existing = ramFrames_.find(rKey); existing != ramFrames_.end()) {
        usedMemoryBytes_ -= std::min(usedMemoryBytes_, existing->second.frame->byteSize());
        lruKeys_.erase(existing->second.lruIt);
        ramFrames_.erase(existing);
    }
    evictMemoryUntilFitsLocked(bytes);
    lruKeys_.push_front(rKey);
    ramFrames_.emplace(rKey, RamCacheEntry{std::move(frame), lruKeys_.begin()});
    usedMemoryBytes_ += bytes;
}

void AlphaMatteCache::evictMemoryUntilFitsLocked(std::size_t incomingBytes) {
    while (!lruKeys_.empty() && (usedMemoryBytes_ + incomingBytes > maxMemoryBytes_)) {
        const std::string oldest = lruKeys_.back();
        lruKeys_.pop_back();
        if (const auto it = ramFrames_.find(oldest); it != ramFrames_.end()) {
            usedMemoryBytes_ -= std::min(usedMemoryBytes_, it->second.frame->byteSize());
            ramFrames_.erase(it);
            ++memoryEvictions_;
        }
    }
}

void AlphaMatteCache::setMaxMemoryBytes(std::size_t maxBytes) {
    std::scoped_lock lock(mutex_);
    maxMemoryBytes_ = maxBytes;
    evictMemoryUntilFitsLocked(0);
}

void AlphaMatteCache::setMaxDiskBytes(std::uint64_t maxBytes) {
    std::scoped_lock lock(mutex_);
    maxDiskBytes_ = maxBytes;
}

void AlphaMatteCache::enforceDiskQuota() {
    if (diskCacheDir_.empty()) {
        return;
    }
    std::uint64_t quota = 0;
    {
        std::scoped_lock lock(mutex_);
        quota = maxDiskBytes_;
    }

    struct DiskItem {
        std::filesystem::path path;
        std::uint64_t bytes = 0;
        std::filesystem::file_time_type mtime{};
    };

    std::error_code ec;
    std::vector<DiskItem> items;
    std::uint64_t totalDisk = 0;
    for (const auto& entry : std::filesystem::directory_iterator(diskCacheDir_, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".cpmt") {
            continue;
        }
        const auto sz = static_cast<std::uint64_t>(entry.file_size(ec));
        const auto mt = entry.last_write_time(ec);
        if (!ec) {
            totalDisk += sz;
            items.push_back(DiskItem{entry.path(), sz, mt});
        }
    }

    if (totalDisk <= quota) {
        return;
    }

    std::sort(items.begin(), items.end(), [](const DiskItem& a, const DiskItem& b) {
        return a.mtime < b.mtime; // Oldest first
    });

    for (const DiskItem& item : items) {
        if (totalDisk <= quota) {
            break;
        }
        if (std::filesystem::remove(item.path, ec) && !ec) {
            totalDisk -= std::min(totalDisk, item.bytes);
        }
    }
}

void AlphaMatteCache::clearMemory() {
    std::scoped_lock lock(mutex_);
    ramFrames_.clear();
    lruKeys_.clear();
    usedMemoryBytes_ = 0;
}

std::size_t AlphaMatteCache::maxMemoryBytes() const {
    std::scoped_lock lock(mutex_);
    return maxMemoryBytes_;
}

std::size_t AlphaMatteCache::usedMemoryBytes() const {
    std::scoped_lock lock(mutex_);
    return usedMemoryBytes_;
}

std::size_t AlphaMatteCache::cachedFrameCount() const {
    std::scoped_lock lock(mutex_);
    return ramFrames_.size();
}

std::uint64_t AlphaMatteCache::memoryEvictionCount() const {
    std::scoped_lock lock(mutex_);
    return memoryEvictions_;
}

std::uint64_t AlphaMatteCache::memoryHitCount() const {
    std::scoped_lock lock(mutex_);
    return memoryHits_;
}

std::uint64_t AlphaMatteCache::diskDecompressCount() const {
    std::scoped_lock lock(mutex_);
    return diskDecompressions_;
}

} // namespace cutpro::ai
