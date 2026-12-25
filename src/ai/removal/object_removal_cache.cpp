#include <cutpro/ai/removal/object_removal_cache.h>

#include <cutpro/core/model/clip.h>

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace cutpro::ai {

namespace {

constexpr char kCporMagic[4] = {'C', 'P', 'O', 'R'};
constexpr std::uint32_t kCporFormatVersion = 1;
constexpr std::uint64_t kDiskEntrySerializedBytes = 65ULL;

[[nodiscard]] std::string fsPathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string normalizedSourceKey(const std::filesystem::path& p) {
    if (p.empty()) return {};
    std::error_code ec;
    std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
    if (ec || canon.empty()) {
        canon = p.lexically_normal();
    }
    std::string s = fsPathToUtf8(canon);
#if defined(_WIN32)
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
#endif
    return s;
}

struct Hash128 {
    std::uint64_t lo = 14695981039346656037ULL;
    std::uint64_t hi = 1099511628211ULL ^ 0x9E3779B97F4A7C15ULL;

    void feedBytes(const void* data, std::size_t len) noexcept {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < len; ++i) {
            lo ^= static_cast<std::uint64_t>(bytes[i]);
            lo *= 1099511628211ULL;
            hi ^= static_cast<std::uint64_t>(bytes[i]) + 0x9E3779B97F4A7C15ULL + (lo << 6U) + (lo >> 2U);
            hi *= 14029467366897019727ULL;
        }
    }

    void feedString(std::string_view sv) noexcept {
        const auto sz = static_cast<std::uint64_t>(sv.size());
        feedBytes(&sz, sizeof(sz));
        if (!sv.empty()) {
            feedBytes(sv.data(), sv.size());
        }
    }

    template <typename T>
    void feedPod(const T& v) noexcept {
        static_assert(std::is_trivially_copyable_v<T>);
        feedBytes(&v, sizeof(T));
    }

    void feedQuantizedFloat(float f, double scale = 100000.0) noexcept {
        const auto q = static_cast<std::int64_t>(std::llround(static_cast<double>(f) * scale));
        feedPod(q);
    }

    void feedTime(const core::RationalTime& t) noexcept {
        const std::int64_t us =
            t.rescaledTo(core::Rational{1000000, 1}, core::RoundingMode::Nearest).value();
        feedPod(us);
    }
};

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
    if (sv.size() > 65535U) return false;
    const auto len = static_cast<std::uint32_t>(sv.size());
    if (!writePod(ofs, len)) return false;
    if (len > 0) ofs.write(sv.data(), static_cast<std::streamsize>(len));
    return ofs.good();
}

bool readLengthString(std::ifstream& ifs, std::string& out) {
    std::uint32_t len = 0;
    if (!readPod(ifs, len) || len > 65535U) return false;
    out.resize(len);
    if (len > 0) ifs.read(out.data(), static_cast<std::streamsize>(len));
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

[[nodiscard]] std::string makeRamSlotKey(std::string_view cacheKey, std::size_t frameIdx) {
    std::string out;
    out.reserve(cacheKey.size() + 14);
    out.append(cacheKey);
    out.push_back('#');
    out.append(std::to_string(frameIdx));
    return out;
}

[[nodiscard]] bool samePtsWithinHalfMs(const core::RationalTime& a,
                                       const core::RationalTime& b) noexcept {
    return std::abs(a.toSecondsDouble() - b.toSecondsDouble()) <= 0.0005;
}

} // namespace

ObjectRemovalCache::ObjectRemovalCache(std::filesystem::path diskCacheDir,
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

std::string ObjectRemovalCache::computeCacheKey(const std::filesystem::path& sourceFilePath,
                                                std::uint64_t sourceFileSize,
                                                std::int64_t sourceLastWriteTicks,
                                                const core::ObjectRemovalSettings& settings,
                                                std::uint32_t maxWorkingHeight,
                                                const std::filesystem::path& lamaModelPath) {
    Hash128 h;
    h.feedString(normalizedSourceKey(sourceFilePath));
    h.feedPod(sourceFileSize);
    h.feedPod(sourceLastWriteTicks);
    h.feedPod(maxWorkingHeight);
    h.feedQuantizedFloat(std::clamp(settings.edgeBlend, 0.0f, 1.0f), 10000.0);

    const bool useLama = settings.useLamaModel && !lamaModelPath.empty();
    h.feedPod(static_cast<std::uint8_t>(useLama ? 1 : 0));
    if (useLama) {
        const auto [mSize, mTicks] = core::captureMediaFileSignature(lamaModelPath);
        h.feedString(normalizedSourceKey(lamaModelPath));
        h.feedPod(mSize);
        h.feedPod(mTicks);
    }

    const auto markCount = static_cast<std::uint32_t>(settings.marks.size());
    h.feedPod(markCount);
    for (const core::ObjectMarkKeyframe& m : settings.marks) {
        h.feedTime(m.sourcePts);
        const std::uint8_t hasBox = m.box.has_value() ? 1 : 0;
        h.feedPod(hasBox);
        if (m.box.has_value()) {
            h.feedQuantizedFloat(m.box->x);
            h.feedQuantizedFloat(m.box->y);
            h.feedQuantizedFloat(m.box->width);
            h.feedQuantizedFloat(m.box->height);
        }
        const auto strokeCount = static_cast<std::uint32_t>(m.strokes.size());
        h.feedPod(strokeCount);
        for (const core::ImageStroke& s : m.strokes) {
            h.feedQuantizedFloat(s.radius);
            const auto ptCount = static_cast<std::uint32_t>(s.points.size());
            h.feedPod(ptCount);
            for (const core::Vec2& p : s.points) {
                h.feedQuantizedFloat(p.x);
                h.feedQuantizedFloat(p.y);
            }
        }
    }

    const auto trackCount = static_cast<std::uint32_t>(settings.track.size());
    h.feedPod(trackCount);
    for (const core::ObjectTrackSample& ts : settings.track) {
        h.feedTime(ts.sourcePts);
        h.feedQuantizedFloat(ts.center.x);
        h.feedQuantizedFloat(ts.center.y);
        h.feedQuantizedFloat(ts.scale, 10000.0);
        h.feedQuantizedFloat(ts.rotationDegrees, 1000.0);
        h.feedPod(static_cast<std::uint8_t>(ts.cut ? 1 : 0));
    }

    std::ostringstream oss;
    oss << "cpor_" << std::hex << std::setfill('0')
        << std::setw(16) << h.hi
        << std::setw(16) << h.lo;
    return oss.str();
}

std::filesystem::path ObjectRemovalCache::cacheFilePathForKey(std::string_view cacheKey) const {
    return diskCacheDir_ / (std::string(cacheKey) + ".cpor");
}

void ObjectRemovalCache::cleanupOrphanedTempFiles() noexcept {
    if (diskCacheDir_.empty()) return;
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

const ObjectRemovalCache::ParsedIndex* ObjectRemovalCache::ensureIndexLoadedLocked(
    std::string_view cacheKey) const {
    if (diskCacheDir_.empty() || cacheKey.empty()) {
        return nullptr;
    }
    const std::filesystem::path path = cacheFilePathForKey(cacheKey);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        loadedIndices_.erase(std::string(cacheKey));
        return nullptr;
    }
    const auto diskSz = static_cast<std::uint64_t>(std::filesystem::file_size(path, ec));
    if (ec || diskSz < 32U) {
        return nullptr;
    }

    const std::string keyStr(cacheKey);
    if (const auto it = loadedIndices_.find(keyStr);
        it != loadedIndices_.end() && it->second.filePath == path &&
        it->second.fileDiskSize == diskSz) {
        return &it->second;
    }

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return nullptr;
    }

    char magic[4]{};
    ifs.read(magic, 4);
    if (!ifs.good() || std::memcmp(magic, kCporMagic, 4) != 0) {
        return nullptr;
    }

    std::uint32_t ver = 0;
    std::uint32_t frameCount = 0;
    ParsedIndex parsed;
    parsed.filePath = path;
    parsed.fileDiskSize = diskSz;

    if (!readPod(ifs, ver) || ver != kCporFormatVersion ||
        !readPod(ifs, parsed.refWidth) || !readPod(ifs, parsed.refHeight) ||
        !readPod(ifs, frameCount) || frameCount > 500'000U ||
        !readPod(ifs, parsed.sourceFileSize) || !readPod(ifs, parsed.sourceLastWriteTicks) ||
        !readLengthString(ifs, parsed.cacheKey)) {
        return nullptr;
    }

    parsed.entries.reserve(frameCount);
    for (std::uint32_t i = 0; i < frameCount; ++i) {
        std::int64_t pVal = 0;
        std::int64_t rNum = 1;
        std::int64_t rDen = 1;
        std::int64_t dVal = 1;
        DiskEntry de{};
        if (!readPod(ifs, pVal) || !readPod(ifs, rNum) || !readPod(ifs, rDen) ||
            !readPod(ifs, dVal) || !readPod(ifs, de.pixelFormat) ||
            !readPod(ifs, de.patchX) || !readPod(ifs, de.patchY) ||
            !readPod(ifs, de.patchW) || !readPod(ifs, de.patchH) ||
            !readPod(ifs, de.uncompressedBytes) || !readPod(ifs, de.compressedBytes) ||
            !readPod(ifs, de.payloadOffset)) {
            return nullptr;
        }
        const auto rat = core::Rational::make(rNum, rDen).valueOr(core::Rational{30, 1});
        de.pts = core::RationalTime{pVal, rat};
        de.duration = core::RationalTime{std::max<std::int64_t>(1, dVal), rat};
        parsed.entries.push_back(de);
    }

    auto [insIt, _] = loadedIndices_.insert_or_assign(keyStr, std::move(parsed));
    return &insIt->second;
}

CporCoverageInfo ObjectRemovalCache::inspectCoverage(
    std::string_view cacheKey,
    std::uint64_t expectedSourceFileSize,
    std::int64_t expectedSourceLastWriteTicks,
    const core::TimeRange& requiredSourceRange) const {
    std::scoped_lock lock(mutex_);
    CporCoverageInfo info;
    const ParsedIndex* idx = ensureIndexLoadedLocked(cacheKey);
    if (idx == nullptr || idx->entries.empty()) {
        return info;
    }
    if (expectedSourceFileSize > 0 &&
        (idx->sourceFileSize != expectedSourceFileSize ||
         idx->sourceLastWriteTicks != expectedSourceLastWriteTicks)) {
        return info;
    }

    info.exists = true;
    info.refWidth = idx->refWidth;
    info.refHeight = idx->refHeight;
    info.totalCachedFrames = idx->entries.size();
    info.fileDiskBytes = idx->fileDiskSize;

    const double reqStart = requiredSourceRange.start().toSecondsDouble();
    const double reqEnd = requiredSourceRange.end().toSecondsDouble();
    if (reqEnd <= reqStart + 1e-6) {
        return info;
    }

    constexpr double kEdgeSlackSec = 0.045;
    constexpr double kMaxInternalGapSec = 0.12;
    const double firstSec = idx->entries.front().pts.toSecondsDouble();
    const double lastEndSec =
        (idx->entries.back().pts + idx->entries.back().duration).toSecondsDouble();

    double prevEnd = reqStart;
    bool hasGap = (firstSec > reqStart + kEdgeSlackSec) || (lastEndSec + kEdgeSlackSec < reqEnd);

    for (const DiskEntry& e : idx->entries) {
        const double es = e.pts.toSecondsDouble();
        const double ee = (e.pts + e.duration).toSecondsDouble();
        if (ee < reqStart - 0.005 || es > reqEnd + 0.005) {
            continue;
        }
        if (es > prevEnd + kMaxInternalGapSec) {
            hasGap = true;
        }
        prevEnd = std::max(prevEnd, ee);
        ++info.framesInRange;
    }
    if (prevEnd + kEdgeSlackSec < reqEnd) {
        hasGap = true;
    }

    info.coversRange = !hasGap && info.framesInRange > 0;
    return info;
}

std::vector<core::RationalTime> ObjectRemovalCache::listCachedFramePts(
    std::string_view cacheKey,
    std::uint32_t expectedRefWidth,
    std::uint32_t expectedRefHeight,
    std::uint64_t expectedSourceFileSize,
    std::int64_t expectedSourceLastWriteTicks) const {
    std::scoped_lock lock(mutex_);
    const ParsedIndex* idx = ensureIndexLoadedLocked(cacheKey);
    if (idx == nullptr ||
        idx->refWidth != expectedRefWidth ||
        idx->refHeight != expectedRefHeight) {
        return {};
    }
    if (expectedSourceFileSize > 0 &&
        (idx->sourceFileSize != expectedSourceFileSize ||
         idx->sourceLastWriteTicks != expectedSourceLastWriteTicks)) {
        return {};
    }
    std::vector<core::RationalTime> out;
    out.reserve(idx->entries.size());
    for (const DiskEntry& e : idx->entries) {
        out.push_back(e.pts);
    }
    return out;
}

core::Result<std::uint64_t> ObjectRemovalCache::mergeAndSaveFrames(
    std::string_view cacheKey,
    std::uint32_t refWidth,
    std::uint32_t refHeight,
    std::uint64_t sourceFileSize,
    std::int64_t sourceLastWriteTicks,
    std::span<const std::shared_ptr<const ObjectRemovalPatch>> newPatches,
    std::stop_token stopToken) {
    if (diskCacheDir_.empty() || cacheKey.empty() || refWidth == 0 || refHeight == 0) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid ObjectRemovalCache parameters");
    }
    if (newPatches.empty()) {
        return std::uint64_t{0};
    }

    std::error_code ec;
    std::filesystem::create_directories(diskCacheDir_, ec);
    if (ec) {
        return core::Err(core::ErrorCode::IoError, "Could not create object removal cache folder");
    }

    struct PendingEntry {
        DiskEntry meta;
        std::vector<std::uint8_t> compressedPayload;
        std::shared_ptr<const ObjectRemovalPatch> livePatch;
    };

    std::vector<PendingEntry> merged;
    merged.reserve(newPatches.size());

    // 1. Compress incoming patches off-lock while checking `stopToken`
    for (const auto& pPtr : newPatches) {
        if (stopToken.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
        }
        if (!pPtr) continue;
        const ObjectRemovalPatch& p = *pPtr;

        PendingEntry pe;
        pe.livePatch = pPtr;
        pe.meta.pts = p.pts;
        pe.meta.duration = p.duration;
        pe.meta.pixelFormat = static_cast<std::uint8_t>(p.format);
        pe.meta.patchX = p.patchX;
        pe.meta.patchY = p.patchY;
        pe.meta.patchW = p.patchW;
        pe.meta.patchH = p.patchH;

        if (p.patchW > 0 && p.patchH > 0) {
            const std::size_t bpp = (p.format == media::VideoPixelFormat::P010LE) ? 2U : 1U;
            const std::size_t yBytes = static_cast<std::size_t>(p.patchW) * bpp * p.patchH;
            const std::size_t uvBytes = static_cast<std::size_t>(p.patchW) * bpp * (p.patchH / 2U);
            const std::size_t aBytes = static_cast<std::size_t>(p.patchW) * p.patchH;
            if (p.planeY.size() != yBytes || p.planeUV.size() != uvBytes ||
                p.blendAlpha.size() != aBytes) {
                return core::Err(core::ErrorCode::InvalidArgument,
                                 "Inconsistent ObjectRemovalPatch buffer size");
            }

            const std::size_t rawTotal = yBytes + uvBytes + aBytes;
            std::vector<std::uint8_t> rawConcat(rawTotal);
            std::memcpy(rawConcat.data(), p.planeY.data(), yBytes);
            std::memcpy(rawConcat.data() + yBytes, p.planeUV.data(), uvBytes);
            std::memcpy(rawConcat.data() + yBytes + uvBytes, p.blendAlpha.data(), aBytes);

            uLongf boundLen = compressBound(static_cast<uLong>(rawTotal));
            pe.compressedPayload.resize(static_cast<std::size_t>(boundLen));
            const int zrc = compress2(pe.compressedPayload.data(),
                                      &boundLen,
                                      rawConcat.data(),
                                      static_cast<uLong>(rawTotal),
                                      Z_BEST_SPEED);
            if (zrc != Z_OK) {
                return core::Err(core::ErrorCode::InternalError,
                                 "zlib compression failed for object removal patch");
            }
            pe.compressedPayload.resize(static_cast<std::size_t>(boundLen));
            pe.meta.uncompressedBytes = static_cast<std::uint32_t>(rawTotal);
            pe.meta.compressedBytes = static_cast<std::uint32_t>(boundLen);
        }
        merged.push_back(std::move(pe));
    }

    const std::filesystem::path finalPath = cacheFilePathForKey(cacheKey);

    // 2. Read compressed slices of any previously saved frames from existing `.cpor` (zero decompress!)
    {
        std::scoped_lock lock(mutex_);
        const ParsedIndex* existing = ensureIndexLoadedLocked(cacheKey);
        if (existing != nullptr &&
            existing->refWidth == refWidth &&
            existing->refHeight == refHeight &&
            existing->sourceFileSize == sourceFileSize &&
            existing->sourceLastWriteTicks == sourceLastWriteTicks) {
            std::ifstream oldIfs(finalPath, std::ios::binary);
            if (oldIfs.is_open()) {
                for (const DiskEntry& oldDe : existing->entries) {
                    const bool overwritten = std::any_of(
                        merged.begin(), merged.end(), [&](const PendingEntry& ne) {
                            return samePtsWithinHalfMs(ne.meta.pts, oldDe.pts);
                        });
                    if (overwritten) continue;

                    PendingEntry carry;
                    carry.meta = oldDe;
                    if (oldDe.compressedBytes > 0) {
                        carry.compressedPayload.resize(oldDe.compressedBytes);
                        oldIfs.seekg(static_cast<std::streamoff>(oldDe.payloadOffset), std::ios::beg);
                        oldIfs.read(reinterpret_cast<char*>(carry.compressedPayload.data()),
                                    static_cast<std::streamsize>(oldDe.compressedBytes));
                        if (!oldIfs.good()) continue;
                    }
                    merged.push_back(std::move(carry));
                }
            }
        }
    }

    std::sort(merged.begin(), merged.end(), [](const PendingEntry& a, const PendingEntry& b) {
        return a.meta.pts < b.meta.pts;
    });

    static std::atomic<std::uint64_t> sTempSeq{1};
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path tempPath = finalPath;
    tempPath += ".tmp." + std::to_string(ticks) + "_" +
                std::to_string(sTempSeq.fetch_add(1, std::memory_order_relaxed));

    struct TempGuard {
        std::filesystem::path path;
        bool committed = false;
        ~TempGuard() {
            if (!committed && !path.empty()) {
                std::error_code rmEc;
                std::filesystem::remove(path, rmEc);
            }
        }
    } guard{tempPath, false};

    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return core::Err(core::ErrorCode::IoError, "Could not open temporary .cpor file");
        }
        ofs.write(kCporMagic, 4);
        const auto frameCount = static_cast<std::uint32_t>(merged.size());
        if (!writePod(ofs, kCporFormatVersion) || !writePod(ofs, refWidth) ||
            !writePod(ofs, refHeight) || !writePod(ofs, frameCount) ||
            !writePod(ofs, sourceFileSize) || !writePod(ofs, sourceLastWriteTicks) ||
            !writeLengthString(ofs, cacheKey)) {
            return core::Err(core::ErrorCode::IoError, "Failed writing .cpor header");
        }

        const auto dirStart = static_cast<std::uint64_t>(ofs.tellp());
        std::uint64_t runningOffset = dirStart + kDiskEntrySerializedBytes * frameCount;

        for (PendingEntry& pe : merged) {
            pe.meta.payloadOffset = runningOffset;
            const core::Rational r = pe.meta.pts.rate();
            const core::RationalTime durRescaled =
                pe.meta.duration.rescaledTo(r, core::RoundingMode::Nearest);
            const std::int64_t pVal = pe.meta.pts.value();
            const std::int64_t rNum = r.num;
            const std::int64_t rDen = r.den;
            const std::int64_t dVal = std::max<std::int64_t>(1, durRescaled.value());

            if (!writePod(ofs, pVal) || !writePod(ofs, rNum) || !writePod(ofs, rDen) ||
                !writePod(ofs, dVal) || !writePod(ofs, pe.meta.pixelFormat) ||
                !writePod(ofs, pe.meta.patchX) || !writePod(ofs, pe.meta.patchY) ||
                !writePod(ofs, pe.meta.patchW) || !writePod(ofs, pe.meta.patchH) ||
                !writePod(ofs, pe.meta.uncompressedBytes) ||
                !writePod(ofs, pe.meta.compressedBytes) ||
                !writePod(ofs, pe.meta.payloadOffset)) {
                return core::Err(core::ErrorCode::IoError, "Failed writing .cpor directory");
            }
            runningOffset += pe.meta.compressedBytes;
        }

        for (const PendingEntry& pe : merged) {
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
            }
            if (!pe.compressedPayload.empty()) {
                ofs.write(reinterpret_cast<const char*>(pe.compressedPayload.data()),
                          static_cast<std::streamsize>(pe.compressedPayload.size()));
                if (!ofs.good()) {
                    return core::Err(core::ErrorCode::IoError, "Failed writing .cpor payload");
                }
            }
        }
        ofs.flush();
        if (!ofs.good()) {
            return core::Err(core::ErrorCode::IoError, "Failed flushing .cpor file");
        }
    }

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Object removal cancelled");
    }

    {
        std::scoped_lock lock(mutex_);
        if (!atomicReplaceFile(tempPath, finalPath)) {
            return core::Err(core::ErrorCode::IoError, "Atomic rename failed for .cpor file");
        }
        guard.committed = true;

        // Invalidate stale index & RAM slots for this key (indices shifted when merging!)
        loadedIndices_.erase(std::string(cacheKey));
        const std::string prefix = std::string(cacheKey) + "#";
        for (auto it = ramPatches_.begin(); it != ramPatches_.end();) {
            if (it->first.starts_with(prefix)) {
                usedMemoryBytes_ -= std::min(usedMemoryBytes_, it->second.patch->byteSize());
                lruKeys_.erase(it->second.lruIt);
                it = ramPatches_.erase(it);
            } else {
                ++it;
            }
        }

        for (std::size_t i = 0; i < merged.size(); ++i) {
            if (!merged[i].livePatch) continue;
            const std::size_t sz = merged[i].livePatch->byteSize();
            if (sz <= maxMemoryBytes_) {
                evictMemoryUntilFitsLocked(sz);
                const std::string rKey = makeRamSlotKey(cacheKey, i);
                lruKeys_.push_front(rKey);
                ramPatches_.emplace(rKey, RamEntry{merged[i].livePatch, lruKeys_.begin()});
                usedMemoryBytes_ += sz;
            }
        }
    }

    enforceDiskQuota(cacheKey);
    return static_cast<std::uint64_t>(std::filesystem::file_size(finalPath, ec));
}

std::shared_ptr<const ObjectRemovalPatch> ObjectRemovalCache::lookupPatch(
    std::string_view cacheKey,
    std::uint64_t expectedSourceFileSize,
    std::int64_t expectedSourceLastWriteTicks,
    const core::RationalTime& targetSourcePts) {
    std::scoped_lock lock(mutex_);
    const ParsedIndex* idx = ensureIndexLoadedLocked(cacheKey);
    if (idx == nullptr || idx->entries.empty()) {
        return nullptr;
    }
    if (expectedSourceFileSize > 0 &&
        (idx->sourceFileSize != expectedSourceFileSize ||
         idx->sourceLastWriteTicks != expectedSourceLastWriteTicks)) {
        return nullptr;
    }

    const core::RationalTime queryPts =
        targetSourcePts + core::RationalTime{2, core::Rational{1000, 1}};
    const auto upper = std::upper_bound(
        idx->entries.begin(),
        idx->entries.end(),
        queryPts,
        [](const core::RationalTime& t, const DiskEntry& e) { return t < e.pts; });

    if (upper == idx->entries.begin()) {
        if ((idx->entries.front().pts - targetSourcePts).toSecondsDouble() > 0.05) {
            return nullptr;
        }
    }
    const std::size_t chosenIdx =
        (upper == idx->entries.begin())
            ? 0U
            : static_cast<std::size_t>(std::distance(idx->entries.begin(), upper - 1));

    const DiskEntry& de = idx->entries[chosenIdx];
    const double frameEndSec = (de.pts + de.duration).toSecondsDouble() + 0.05;
    if (targetSourcePts.toSecondsDouble() > frameEndSec) {
        return nullptr; // Outside processed preview/partial range!
    }

    const std::string rKey = makeRamSlotKey(cacheKey, chosenIdx);
    if (const auto hit = ramPatches_.find(rKey); hit != ramPatches_.end()) {
        lruKeys_.splice(lruKeys_.begin(), lruKeys_, hit->second.lruIt);
        return hit->second.patch;
    }

    auto patch = std::make_shared<ObjectRemovalPatch>();
    patch->format = (de.pixelFormat == 1) ? media::VideoPixelFormat::P010LE
                                          : media::VideoPixelFormat::NV12;
    patch->refWidth = idx->refWidth;
    patch->refHeight = idx->refHeight;
    patch->patchX = de.patchX;
    patch->patchY = de.patchY;
    patch->patchW = de.patchW;
    patch->patchH = de.patchH;
    patch->pts = de.pts;
    patch->duration = de.duration;

    if (de.patchW > 0 && de.patchH > 0) {
        const std::size_t bpp = (patch->format == media::VideoPixelFormat::P010LE) ? 2U : 1U;
        const std::size_t yBytes = static_cast<std::size_t>(de.patchW) * bpp * de.patchH;
        const std::size_t uvBytes = static_cast<std::size_t>(de.patchW) * bpp * (de.patchH / 2U);
        const std::size_t aBytes = static_cast<std::size_t>(de.patchW) * de.patchH;
        const std::size_t expectedRaw = yBytes + uvBytes + aBytes;
        if (de.uncompressedBytes != expectedRaw || de.compressedBytes == 0) {
            return nullptr;
        }

        std::ifstream ifs(idx->filePath, std::ios::binary);
        if (!ifs.is_open()) return nullptr;
        ifs.seekg(static_cast<std::streamoff>(de.payloadOffset), std::ios::beg);
        std::vector<std::uint8_t> compBuf(de.compressedBytes);
        ifs.read(reinterpret_cast<char*>(compBuf.data()),
                 static_cast<std::streamsize>(de.compressedBytes));
        if (!ifs.good()) return nullptr;

        std::vector<std::uint8_t> rawBuf(expectedRaw);
        uLongf destLen = static_cast<uLongf>(expectedRaw);
        if (uncompress(rawBuf.data(),
                       &destLen,
                       compBuf.data(),
                       static_cast<uLong>(compBuf.size())) != Z_OK ||
            destLen != expectedRaw) {
            return nullptr;
        }

        patch->planeY.assign(rawBuf.data(), rawBuf.data() + yBytes);
        patch->planeUV.assign(rawBuf.data() + yBytes, rawBuf.data() + yBytes + uvBytes);
        patch->blendAlpha.assign(rawBuf.data() + yBytes + uvBytes, rawBuf.data() + expectedRaw);
    }

    const std::size_t sz = patch->byteSize();
    if (sz <= maxMemoryBytes_) {
        evictMemoryUntilFitsLocked(sz);
        lruKeys_.push_front(rKey);
        ramPatches_.emplace(rKey, RamEntry{patch, lruKeys_.begin()});
        usedMemoryBytes_ += sz;
    }
    return patch;
}

namespace {

[[nodiscard]] float samplePatchU8Bilinear(const std::uint8_t* plane,
                                          int w,
                                          int h,
                                          int strideElem,
                                          int channels,
                                          int chanIdx,
                                          float sx,
                                          float sy) noexcept {
    const float cx = std::clamp(sx, 0.0f, static_cast<float>(w - 1));
    const float cy = std::clamp(sy, 0.0f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);

    const auto at = [&](int x, int y) noexcept -> float {
        return static_cast<float>(
                   plane[(static_cast<std::size_t>(y) * strideElem + x) * channels + chanIdx]) /
               255.0f;
    };
    const float top = at(x0, y0) + fx * (at(x1, y0) - at(x0, y0));
    const float bot = at(x0, y1) + fx * (at(x1, y1) - at(x0, y1));
    return top + fy * (bot - top);
}

[[nodiscard]] float samplePatchPlaneNorm(const ObjectRemovalPatch& patch,
                                         bool isUv,
                                         int uvChan,
                                         float sx,
                                         float sy) noexcept {
    const int w = static_cast<int>(isUv ? patch.patchW / 2U : patch.patchW);
    const int h = static_cast<int>(isUv ? patch.patchH / 2U : patch.patchH);
    const int channels = isUv ? 2 : 1;
    const int cIdx = isUv ? uvChan : 0;

    if (patch.format == media::VideoPixelFormat::NV12) {
        const std::uint8_t* base = isUv ? patch.planeUV.data() : patch.planeY.data();
        return samplePatchU8Bilinear(base, w, h, w, channels, cIdx, sx, sy);
    }

    const auto* base16 = reinterpret_cast<const std::uint16_t*>(
        isUv ? patch.planeUV.data() : patch.planeY.data());
    const float cx = std::clamp(sx, 0.0f, static_cast<float>(w - 1));
    const float cy = std::clamp(sy, 0.0f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(cx);
    const int y0 = static_cast<int>(cy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = cx - static_cast<float>(x0);
    const float fy = cy - static_cast<float>(y0);

    const auto at16 = [&](int x, int y) noexcept -> float {
        return static_cast<float>(
                   base16[(static_cast<std::size_t>(y) * w + x) * channels + cIdx]) /
               65535.0f;
    };
    const float top = at16(x0, y0) + fx * (at16(x1, y0) - at16(x0, y0));
    const float bot = at16(x0, y1) + fx * (at16(x1, y1) - at16(x0, y1));
    return top + fy * (bot - top);
}

} // namespace

std::shared_ptr<const media::VideoFrame> ObjectRemovalCache::applyPatchToFrame(
    const std::shared_ptr<const media::VideoFrame>& frame,
    const ObjectRemovalPatch& patch) {
    if (!frame || frame->width < 2U || frame->height < 2U || frame->planeY.empty() ||
        patch.patchW == 0U || patch.patchH == 0U || patch.refWidth == 0U || patch.refHeight == 0U) {
        return frame;
    }

    auto out = std::make_shared<media::VideoFrame>(*frame);

    // Exact 1:1 fast path when frame resolution & pixel format match `patch`!
    if (frame->width == patch.refWidth && frame->height == patch.refHeight &&
        frame->format == patch.format &&
        patch.patchX + patch.patchW <= frame->width &&
        patch.patchY + patch.patchH <= frame->height) {
        const std::uint32_t pw = patch.patchW;
        const std::uint32_t ph = patch.patchH;
        if (frame->format == media::VideoPixelFormat::NV12) {
            for (std::uint32_t py = 0; py < ph; ++py) {
                std::uint8_t* dstY =
                    out->planeY.data() + static_cast<std::size_t>(patch.patchY + py) * out->strideY + patch.patchX;
                const std::uint8_t* srcY = patch.planeY.data() + static_cast<std::size_t>(py) * pw;
                const std::uint8_t* aRow = patch.blendAlpha.data() + static_cast<std::size_t>(py) * pw;
                for (std::uint32_t px = 0; px < pw; ++px) {
                    const std::uint32_t a = aRow[px];
                    if (a == 0U) continue;
                    if (a == 255U) {
                        dstY[px] = srcY[px];
                    } else {
                        dstY[px] = static_cast<std::uint8_t>(
                            (dstY[px] * (255U - a) + srcY[px] * a + 127U) / 255U);
                    }
                }
            }
            const std::uint32_t uvw = pw / 2U;
            const std::uint32_t uvh = ph / 2U;
            for (std::uint32_t uvy = 0; uvy < uvh; ++uvy) {
                std::uint8_t* dstUV =
                    out->planeUV.data() +
                    static_cast<std::size_t>(patch.patchY / 2U + uvy) * out->strideUV + patch.patchX;
                const std::uint8_t* srcUV = patch.planeUV.data() + static_cast<std::size_t>(uvy) * pw;
                const std::uint8_t* a0 = patch.blendAlpha.data() + static_cast<std::size_t>(uvy * 2U) * pw;
                const std::uint8_t* a1 = a0 + pw;
                for (std::uint32_t uvx = 0; uvx < uvw; ++uvx) {
                    const std::uint32_t a =
                        (static_cast<std::uint32_t>(a0[uvx * 2U]) + a0[uvx * 2U + 1U] +
                         a1[uvx * 2U] + a1[uvx * 2U + 1U] + 2U) >> 2U;
                    if (a == 0U) continue;
                    dstUV[uvx * 2U] = static_cast<std::uint8_t>(
                        (dstUV[uvx * 2U] * (255U - a) + srcUV[uvx * 2U] * a + 127U) / 255U);
                    dstUV[uvx * 2U + 1U] = static_cast<std::uint8_t>(
                        (dstUV[uvx * 2U + 1U] * (255U - a) + srcUV[uvx * 2U + 1U] * a + 127U) / 255U);
                }
            }
            return out;
        }
    }

    // Resolution-independent path (e.g. applying a 4K patch to a 540p proxy, or P010LE conversion)
    const double scaleX = static_cast<double>(frame->width) / static_cast<double>(patch.refWidth);
    const double scaleY = static_cast<double>(frame->height) / static_cast<double>(patch.refHeight);
    const int dstX0 = std::max(0, static_cast<int>(std::floor(patch.patchX * scaleX)) & ~1);
    const int dstY0 = std::max(0, static_cast<int>(std::floor(patch.patchY * scaleY)) & ~1);
    const int dstX1 = std::min(static_cast<int>(frame->width),
                               (static_cast<int>(std::ceil((patch.patchX + patch.patchW) * scaleX)) + 1) & ~1);
    const int dstY1 = std::min(static_cast<int>(frame->height),
                               (static_cast<int>(std::ceil((patch.patchY + patch.patchH) * scaleY)) + 1) & ~1);

    const bool dst10Bit = (frame->format == media::VideoPixelFormat::P010LE);
    const float invScaleX = static_cast<float>(1.0 / scaleX);
    const float invScaleY = static_cast<float>(1.0 / scaleY);

    for (int dy = dstY0; dy < dstY1; ++dy) {
        const float py = (static_cast<float>(dy) + 0.5f) * invScaleY - static_cast<float>(patch.patchY) - 0.5f;
        std::uint8_t* rowYBytes = out->planeY.data() + static_cast<std::size_t>(dy) * out->strideY;
        auto* rowY16 = reinterpret_cast<std::uint16_t*>(rowYBytes);
        for (int dx = dstX0; dx < dstX1; ++dx) {
            const float px = (static_cast<float>(dx) + 0.5f) * invScaleX - static_cast<float>(patch.patchX) - 0.5f;
            if (px < -0.5f || py < -0.5f ||
                px > static_cast<float>(patch.patchW) - 0.5f ||
                py > static_cast<float>(patch.patchH) - 0.5f) {
                continue;
            }
            const float a = samplePatchU8Bilinear(
                patch.blendAlpha.data(),
                static_cast<int>(patch.patchW),
                static_cast<int>(patch.patchH),
                static_cast<int>(patch.patchW),
                1,
                0,
                px,
                py);
            if (a <= 1.0f / 255.0f) continue;
            const float healedY = samplePatchPlaneNorm(patch, false, 0, px, py);
            if (!dst10Bit) {
                const float origY = static_cast<float>(rowYBytes[dx]) / 255.0f;
                rowYBytes[dx] = static_cast<std::uint8_t>(
                    std::clamp((origY * (1.0f - a) + healedY * a) * 255.0f + 0.5f, 0.0f, 255.0f));
            } else {
                const float origY = static_cast<float>(rowY16[dx]) / 65535.0f;
                rowY16[dx] = static_cast<std::uint16_t>(
                    std::clamp((origY * (1.0f - a) + healedY * a) * 65535.0f + 0.5f, 0.0f, 65535.0f));
            }
        }
    }

    for (int uvy = dstY0 / 2; uvy < dstY1 / 2; ++uvy) {
        const float pyLuma = (static_cast<float>(uvy * 2 + 1)) * invScaleY - static_cast<float>(patch.patchY) - 0.5f;
        const float pyUv = ((static_cast<float>(uvy) + 0.5f) * 2.0f * invScaleY - static_cast<float>(patch.patchY)) * 0.5f - 0.5f;
        std::uint8_t* rowUVBytes = out->planeUV.data() + static_cast<std::size_t>(uvy) * out->strideUV;
        auto* rowUV16 = reinterpret_cast<std::uint16_t*>(rowUVBytes);
        for (int uvx = dstX0 / 2; uvx < dstX1 / 2; ++uvx) {
            const float pxLuma = (static_cast<float>(uvx * 2 + 1)) * invScaleX - static_cast<float>(patch.patchX) - 0.5f;
            if (pxLuma < -0.5f || pyLuma < -0.5f ||
                pxLuma > static_cast<float>(patch.patchW) - 0.5f ||
                pyLuma > static_cast<float>(patch.patchH) - 0.5f) {
                continue;
            }
            const float a = samplePatchU8Bilinear(
                patch.blendAlpha.data(),
                static_cast<int>(patch.patchW),
                static_cast<int>(patch.patchH),
                static_cast<int>(patch.patchW),
                1,
                0,
                pxLuma,
                pyLuma);
            if (a <= 1.0f / 255.0f) continue;
            const float pxUv = ((static_cast<float>(uvx) + 0.5f) * 2.0f * invScaleX - static_cast<float>(patch.patchX)) * 0.5f - 0.5f;
            const float hU = samplePatchPlaneNorm(patch, true, 0, pxUv, pyUv);
            const float hV = samplePatchPlaneNorm(patch, true, 1, pxUv, pyUv);
            if (!dst10Bit) {
                const float oU = static_cast<float>(rowUVBytes[uvx * 2]) / 255.0f;
                const float oV = static_cast<float>(rowUVBytes[uvx * 2 + 1]) / 255.0f;
                rowUVBytes[uvx * 2] = static_cast<std::uint8_t>(
                    std::clamp((oU * (1.0f - a) + hU * a) * 255.0f + 0.5f, 0.0f, 255.0f));
                rowUVBytes[uvx * 2 + 1] = static_cast<std::uint8_t>(
                    std::clamp((oV * (1.0f - a) + hV * a) * 255.0f + 0.5f, 0.0f, 255.0f));
            } else {
                const float oU = static_cast<float>(rowUV16[uvx * 2]) / 65535.0f;
                const float oV = static_cast<float>(rowUV16[uvx * 2 + 1]) / 65535.0f;
                rowUV16[uvx * 2] = static_cast<std::uint16_t>(
                    std::clamp((oU * (1.0f - a) + hU * a) * 65535.0f + 0.5f, 0.0f, 65535.0f));
                rowUV16[uvx * 2 + 1] = static_cast<std::uint16_t>(
                    std::clamp((oV * (1.0f - a) + hV * a) * 65535.0f + 0.5f, 0.0f, 65535.0f));
            }
        }
    }

    return out;
}

std::shared_ptr<const media::VideoFrame> ObjectRemovalCache::applyCachedRemovalToFrame(
    const core::ObjectRemovalSettings& settings,
    const std::filesystem::path& originalSourcePath,
    const std::shared_ptr<const media::VideoFrame>& frame,
    bool allowPreviewDraft,
    const std::filesystem::path& lamaModelPath) {
    if (!frame || !settings.active() || originalSourcePath.empty()) {
        return frame;
    }

    std::uint64_t srcSize = settings.sourceFileSizeSnapshot;
    std::int64_t srcTicks = settings.sourceLastWriteTicksSnapshot;
    if (srcSize == 0) {
        std::tie(srcSize, srcTicks) = core::captureMediaFileSignature(originalSourcePath);
    }

    const std::string fullKey =
        computeCacheKey(originalSourcePath, srcSize, srcTicks, settings, 0, lamaModelPath);
    if (const auto fullPatch = lookupPatch(fullKey, srcSize, srcTicks, frame->pts)) {
        return applyPatchToFrame(frame, *fullPatch);
    }

    if (allowPreviewDraft) {
        const std::string draftKey =
            computeCacheKey(originalSourcePath, srcSize, srcTicks, settings, 720, lamaModelPath);
        if (const auto draftPatch = lookupPatch(draftKey, srcSize, srcTicks, frame->pts)) {
            return applyPatchToFrame(frame, *draftPatch);
        }
    }
    return frame;
}

void ObjectRemovalCache::removeCacheForKey(std::string_view cacheKey) {
    if (cacheKey.empty()) return;
    std::scoped_lock lock(mutex_);
    const std::filesystem::path path = cacheFilePathForKey(cacheKey);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    loadedIndices_.erase(std::string(cacheKey));

    const std::string prefix = std::string(cacheKey) + "#";
    for (auto it = ramPatches_.begin(); it != ramPatches_.end();) {
        if (it->first.starts_with(prefix)) {
            usedMemoryBytes_ -= std::min(usedMemoryBytes_, it->second.patch->byteSize());
            lruKeys_.erase(it->second.lruIt);
            it = ramPatches_.erase(it);
        } else {
            ++it;
        }
    }
}

void ObjectRemovalCache::evictMemoryUntilFitsLocked(std::size_t incomingBytes) {
    while (!lruKeys_.empty() && usedMemoryBytes_ + incomingBytes > maxMemoryBytes_) {
        const std::string oldest = lruKeys_.back();
        lruKeys_.pop_back();
        if (const auto it = ramPatches_.find(oldest); it != ramPatches_.end()) {
            usedMemoryBytes_ -= std::min(usedMemoryBytes_, it->second.patch->byteSize());
            ramPatches_.erase(it);
            ++memoryEvictions_;
        }
    }
}

void ObjectRemovalCache::setMaxMemoryBytes(std::size_t maxBytes) {
    std::scoped_lock lock(mutex_);
    maxMemoryBytes_ = maxBytes;
    evictMemoryUntilFitsLocked(0);
}

void ObjectRemovalCache::setMaxDiskBytes(std::uint64_t maxBytes) {
    {
        std::scoped_lock lock(mutex_);
        maxDiskBytes_ = maxBytes;
    }
    enforceDiskQuota();
}

void ObjectRemovalCache::enforceDiskQuota(std::string_view protectedCacheKey) {
    if (diskCacheDir_.empty()) return;

    std::uint64_t quota = 0;
    {
        std::scoped_lock lock(mutex_);
        quota = maxDiskBytes_;
    }

    struct DiskFile {
        std::filesystem::path path;
        std::string stem;
        std::uint64_t bytes = 0;
        std::filesystem::file_time_type mtime{};
    };

    std::error_code ec;
    std::vector<DiskFile> items;
    std::uint64_t totalDisk = 0;
    for (const auto& entry : std::filesystem::directory_iterator(diskCacheDir_, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".cpor") {
            continue;
        }
        const auto sz = static_cast<std::uint64_t>(entry.file_size(ec));
        const auto mt = entry.last_write_time(ec);
        if (!ec) {
            totalDisk += sz;
            items.push_back(DiskFile{entry.path(), fsPathToUtf8(entry.path().stem()), sz, mt});
        }
    }

    if (totalDisk <= quota) {
        return;
    }

    std::sort(items.begin(), items.end(), [](const DiskFile& a, const DiskFile& b) {
        return a.mtime < b.mtime;
    });

    std::scoped_lock lock(mutex_);
    for (const DiskFile& item : items) {
        if (totalDisk <= quota) break;
        if (!protectedCacheKey.empty() && item.stem == protectedCacheKey && totalDisk - item.bytes < quota &&
            items.size() == 1U) {
            // Even if a single file exceeds a tiny quota, enforce strict ceiling unless protected mid-write
        }
        if (!protectedCacheKey.empty() && item.stem == protectedCacheKey) {
            continue;
        }
        if (std::filesystem::remove(item.path, ec) && !ec) {
            totalDisk -= std::min(totalDisk, item.bytes);
            loadedIndices_.erase(item.stem);
            ++diskEvictions_;
        }
    }
    // If `protectedCacheKey` was omitted and totalDisk still > quota, also remove remaining
    if (protectedCacheKey.empty() && totalDisk > quota) {
        for (const DiskFile& item : items) {
            if (totalDisk <= quota) break;
            if (std::filesystem::exists(item.path, ec) && std::filesystem::remove(item.path, ec) && !ec) {
                totalDisk -= std::min(totalDisk, item.bytes);
                loadedIndices_.erase(item.stem);
                ++diskEvictions_;
            }
        }
    }
}

void ObjectRemovalCache::clearMemory() {
    std::scoped_lock lock(mutex_);
    ramPatches_.clear();
    lruKeys_.clear();
    usedMemoryBytes_ = 0;
}

std::size_t ObjectRemovalCache::maxMemoryBytes() const {
    std::scoped_lock lock(mutex_);
    return maxMemoryBytes_;
}

std::size_t ObjectRemovalCache::usedMemoryBytes() const {
    std::scoped_lock lock(mutex_);
    return usedMemoryBytes_;
}

std::uint64_t ObjectRemovalCache::maxDiskBytes() const {
    std::scoped_lock lock(mutex_);
    return maxDiskBytes_;
}

std::uint64_t ObjectRemovalCache::usedDiskBytes() const {
    if (diskCacheDir_.empty()) return 0;
    std::error_code ec;
    std::uint64_t total = 0;
    for (const auto& entry : std::filesystem::directory_iterator(diskCacheDir_, ec)) {
        if (ec) break;
        if (entry.is_regular_file(ec) && entry.path().extension() == ".cpor") {
            const auto sz = static_cast<std::uint64_t>(entry.file_size(ec));
            if (!ec) total += sz;
        }
    }
    return total;
}

std::uint64_t ObjectRemovalCache::diskEvictionCount() const {
    std::scoped_lock lock(mutex_);
    return diskEvictions_;
}

std::uint64_t ObjectRemovalCache::memoryEvictionCount() const {
    std::scoped_lock lock(mutex_);
    return memoryEvictions_;
}

} // namespace cutpro::ai
