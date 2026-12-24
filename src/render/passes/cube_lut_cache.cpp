#include <cutpro/render/passes/cube_lut_cache.h>

#include <QtCore/qfloat16.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <system_error>

namespace cutpro::render {

namespace {

[[nodiscard]] std::uint16_t floatToHalfBits(float v) noexcept {
    const qfloat16 hf(v);
    std::uint16_t bits = 0;
    std::memcpy(&bits, &hf, sizeof(bits));
    return bits;
}

[[nodiscard]] std::uint8_t floatToUnorm8(float v) noexcept {
    return static_cast<std::uint8_t>(
        std::clamp(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f), 0L, 255L));
}

[[nodiscard]] std::string makeFileSignatureKey(const std::filesystem::path& p,
                                               std::uintmax_t fileSize,
                                               std::int64_t mtimeTicks) {
    std::error_code ec;
    const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
    const std::u8string u8 = (ec ? p : canon).u8string();
    std::string key(reinterpret_cast<const char*>(u8.data()), u8.size());
    key += "|sz=" + std::to_string(fileSize) + "|mt=" + std::to_string(mtimeTicks);
    return key;
}

} // namespace

CubeLutCache::CubeLutCache(std::size_t maxBytes) : maxBytes_(maxBytes) {}

std::size_t CubeLutCache::maxBytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return maxBytes_;
}

void CubeLutCache::setMaxBytes(std::size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    maxBytes_ = maxBytes;
    evictToBudgetLocked();
}

std::size_t CubeLutCache::usedBytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return usedBytes_;
}

std::size_t CubeLutCache::entryCount() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

void CubeLutCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    usedBytes_ = 0;
}

std::shared_ptr<const PackedCubeLut2D> CubeLutCache::packCubeLut(const core::CubeLut& lut,
                                                                 std::string cacheKey) {
    if (!lut.isValid()) {
        return nullptr;
    }

    const std::uint32_t n = lut.size;
    const std::uint32_t atlasW = n * n;
    const std::uint32_t atlasH = n;
    const std::size_t texelCount = static_cast<std::size_t>(atlasW) * atlasH;

    auto packed = std::make_shared<PackedCubeLut2D>();
    packed->cacheKey = std::move(cacheKey);
    packed->lutSize = n;
    packed->atlasWidth = atlasW;
    packed->atlasHeight = atlasH;
    packed->domainMin = lut.domainMin;
    packed->domainMax = lut.domainMax;
    packed->rgba16fHalfWords.resize(texelCount * 4U, 0U);
    packed->rgba8Pixels.resize(texelCount * 4U, 255U);

    const std::uint16_t oneHalf = floatToHalfBits(1.0f);

    // Pack into 2D strip atlas: `x = ib * N + ir`, `y = ig` -> row-major offset `(ig * atlasW + (ib * N + ir)) * 4`
    for (std::uint32_t ig = 0; ig < n; ++ig) {
        for (std::uint32_t ib = 0; ib < n; ++ib) {
            for (std::uint32_t ir = 0; ir < n; ++ir) {
                const core::Vec3& c = lut.vertexAt(ir, ig, ib);
                const std::size_t dstBase =
                    (static_cast<std::size_t>(ig) * atlasW + (ib * n + ir)) * 4U;

                packed->rgba16fHalfWords[dstBase + 0] = floatToHalfBits(c.x);
                packed->rgba16fHalfWords[dstBase + 1] = floatToHalfBits(c.y);
                packed->rgba16fHalfWords[dstBase + 2] = floatToHalfBits(c.z);
                packed->rgba16fHalfWords[dstBase + 3] = oneHalf;

                packed->rgba8Pixels[dstBase + 0] = floatToUnorm8(c.x);
                packed->rgba8Pixels[dstBase + 1] = floatToUnorm8(c.y);
                packed->rgba8Pixels[dstBase + 2] = floatToUnorm8(c.z);
                packed->rgba8Pixels[dstBase + 3] = 255U;
            }
        }
    }

    return packed;
}

core::Result<std::shared_ptr<const PackedCubeLut2D>> CubeLutCache::getOrLoad(
    const std::filesystem::path& lutPath) {
    if (lutPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Empty .cube LUT path");
    }

    std::error_code ec;
    if (!std::filesystem::exists(lutPath, ec) || !std::filesystem::is_regular_file(lutPath, ec)) {
        return core::Err(core::ErrorCode::NotFound, ".cube LUT file not found");
    }

    const std::uintmax_t fsize = std::filesystem::file_size(lutPath, ec);
    if (ec) {
        return core::Err(core::ErrorCode::IoError, "Failed to query .cube LUT file size");
    }
    const auto ftime = std::filesystem::last_write_time(lutPath, ec);
    const std::int64_t mtimeTicks =
        ec ? 0 : static_cast<std::int64_t>(ftime.time_since_epoch().count());

    const std::string key = makeFileSignatureKey(lutPath, fsize, mtimeTicks);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = entries_.find(key);
        if (it != entries_.end()) {
            it->second.lastAccessTick = ++accessCounter_;
            return it->second.payload;
        }
    }

    // Parse & pack outside the lock so concurrent readers are never stalled
    auto parsedRes = core::CubeLut::parseFromFile(lutPath);
    if (!parsedRes) {
        return core::Err(parsedRes.error().code, parsedRes.error().message);
    }

    auto packed = packCubeLut(parsedRes.value(), key);
    if (!packed) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to pack 3D LUT 2D atlas");
    }

    const std::size_t entryBytes = packed->byteSize();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto existingIt = entries_.find(key);
        if (existingIt != entries_.end()) {
            existingIt->second.lastAccessTick = ++accessCounter_;
            return existingIt->second.payload;
        }

        if (entryBytes <= maxBytes_) {
            entries_.emplace(key, CacheEntry{packed, entryBytes, ++accessCounter_});
            usedBytes_ += entryBytes;
            evictToBudgetLocked();
        }
    }

    return packed;
}

void CubeLutCache::evictToBudgetLocked() {
    while (usedBytes_ > maxBytes_ && !entries_.empty()) {
        auto oldestIt = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.lastAccessTick < oldestIt->second.lastAccessTick) {
                oldestIt = it;
            }
        }
        usedBytes_ = (usedBytes_ >= oldestIt->second.byteSize)
                         ? (usedBytes_ - oldestIt->second.byteSize)
                         : 0U;
        entries_.erase(oldestIt);
    }
}

CubeLutCache& sharedCubeLutCache() {
    static CubeLutCache sInstance(16ULL * 1024ULL * 1024ULL);
    return sInstance;
}

} // namespace cutpro::render
