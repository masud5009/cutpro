#include <cutpro/media/proxy/proxy_disk_cache.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutpro::media {

namespace {

constexpr std::string_view kProxyFilePrefix = "px_";

[[nodiscard]] std::string toUtf8String(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t c : u8) {
        out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] std::uint64_t fnv1a64(std::string_view data,
                                    std::uint64_t seed = 14695981039346656037ULL) noexcept {
    std::uint64_t h = seed;
    for (const unsigned char b : data) {
        h ^= static_cast<std::uint64_t>(b);
        h *= 1099511628211ULL;
    }
    return h;
}

[[nodiscard]] std::string toHex64(std::uint64_t v) {
    std::array<char, 17> buf{};
    std::snprintf(buf.data(), buf.size(), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf.data(), 16);
}

[[nodiscard]] bool isTempProxyFilename(std::string_view filename) noexcept {
    return filename.find(".tmp.") != std::string_view::npos;
}

[[nodiscard]] bool atomicReplaceFile(const std::filesystem::path& fromPath,
                                     const std::filesystem::path& toPath) noexcept {
#ifdef _WIN32
    return MoveFileExW(fromPath.c_str(),
                       toPath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(fromPath, toPath, ec);
    return !ec;
#endif
}

} // namespace

ProxyDiskCache::ProxyDiskCache(std::filesystem::path cacheDir, std::uint64_t maxDiskBytes)
    : cacheDir_(std::move(cacheDir)), maxDiskBytes_(maxDiskBytes) {
    std::error_code ec;
    if (!cacheDir_.empty()) {
        std::filesystem::create_directories(cacheDir_, ec);
    }
    std::scoped_lock lock(mutex_);
    scanExistingFilesLocked();
}

void ProxyDiskCache::scanExistingFilesLocked() {
    if (cacheDir_.empty()) {
        return;
    }

    std::error_code ec;
    if (!std::filesystem::exists(cacheDir_, ec)) {
        return;
    }

    struct DiskItem {
        std::string key;
        std::filesystem::path path;
        std::uint64_t bytes = 0;
        std::filesystem::file_time_type mtime{};
    };
    std::vector<DiskItem> found;

    for (const auto& dirEntry : std::filesystem::directory_iterator(cacheDir_, ec)) {
        if (ec) {
            break;
        }
        std::error_code itemEc;
        if (!dirEntry.is_regular_file(itemEc)) {
            continue;
        }
        const std::string fname = toUtf8String(dirEntry.path().filename());
        if (isTempProxyFilename(fname)) {
            std::filesystem::remove(dirEntry.path(), itemEc);
            continue;
        }

        const std::string key = extractCacheKeyFromProxyPath(dirEntry.path());
        if (key.empty()) {
            continue;
        }
        const auto sz = dirEntry.file_size(itemEc);
        if (itemEc) {
            continue;
        }
        const auto mt = dirEntry.last_write_time(itemEc);
        found.push_back(DiskItem{key, dirEntry.path(), sz, mt});
    }

    // Sort oldest -> newest so pushing front puts newest at MRU front and oldest at LRU back
    std::sort(found.begin(), found.end(), [](const DiskItem& a, const DiskItem& b) {
        return a.mtime < b.mtime;
    });

    for (DiskItem& item : found) {
        lruKeys_.push_front(item.key);
        Entry e;
        e.cacheKey = item.key;
        e.proxyPath = std::move(item.path);
        e.sizeBytes = item.bytes;
        e.lruIt = lruKeys_.begin();
        entries_.emplace(item.key, std::move(e));
        usedDiskBytes_ += item.bytes;
    }

    evictUnpinnedUntilFitsLocked(0);
}

std::size_t ProxyDiskCache::cleanupTempFiles() {
    std::scoped_lock lock(mutex_);
    if (cacheDir_.empty()) {
        return 0;
    }

    std::error_code ec;
    std::size_t removed = 0;
    for (const auto& dirEntry : std::filesystem::directory_iterator(cacheDir_, ec)) {
        if (ec) {
            break;
        }
        std::error_code itemEc;
        if (!dirEntry.is_regular_file(itemEc)) {
            continue;
        }
        const std::string fname = toUtf8String(dirEntry.path().filename());
        if (isTempProxyFilename(fname)) {
            if (std::filesystem::remove(dirEntry.path(), itemEc)) {
                ++removed;
            }
        }
    }
    return removed;
}

core::Result<SourceFileSignature> ProxyDiskCache::readSourceSignature(
    const std::filesystem::path& sourcePath) {
    if (sourcePath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Source media path is empty");
    }

    std::error_code ec;
    if (!std::filesystem::exists(sourcePath, ec) || ec) {
        return core::Err(core::ErrorCode::IoError, "Source media file does not exist");
    }

    std::filesystem::path canonical = std::filesystem::weakly_canonical(sourcePath, ec);
    if (ec || canonical.empty()) {
        ec.clear();
        canonical = sourcePath.lexically_normal();
    }

    const std::uint64_t sizeBytes = std::filesystem::file_size(sourcePath, ec);
    if (ec) {
        return core::Err(core::ErrorCode::IoError, "Failed to read source media file size");
    }

    const auto mtime = std::filesystem::last_write_time(sourcePath, ec);
    if (ec) {
        return core::Err(core::ErrorCode::IoError, "Failed to read source media last-write time");
    }

    SourceFileSignature sig;
    sig.canonicalUtf8Path = toUtf8String(canonical);
    sig.fileSizeBytes = sizeBytes;
    sig.lastWriteTicks = static_cast<std::int64_t>(mtime.time_since_epoch().count());
    return sig;
}

std::string ProxyDiskCache::computeSourceFingerprintHex(const SourceFileSignature& sig) {
    const std::string payload = sig.canonicalUtf8Path + "|" + std::to_string(sig.fileSizeBytes) +
                                "|" + std::to_string(sig.lastWriteTicks);
    return toHex64(fnv1a64(payload));
}

std::string ProxyDiskCache::computeCacheKey(const SourceFileSignature& sig,
                                            const ProxyProfile& profile) {
    const std::string srcHex = computeSourceFingerprintHex(sig);
    const std::string profPayload =
        std::to_string(profile.maxHeight) + "|" + std::to_string(profile.gopSize) + "|" +
        std::to_string(profile.maxBFrames) + "|" + std::to_string(profile.targetBitrateBps) + "|" +
        profile.containerExt;
    const std::string profHex = toHex64(fnv1a64(profPayload, 0x9E3779B97F4A7C15ULL)).substr(0, 8);
    return srcHex + "_" + profHex;
}

core::Result<std::string> ProxyDiskCache::computeCacheKeyForFile(
    const std::filesystem::path& sourcePath,
    const ProxyProfile& profile) {
    auto sigRes = readSourceSignature(sourcePath);
    if (!sigRes) {
        return core::Err(sigRes.error().code, sigRes.error().message);
    }
    return computeCacheKey(sigRes.value(), profile);
}

std::string ProxyDiskCache::extractCacheKeyFromProxyPath(const std::filesystem::path& proxyPath) {
    const std::string stem = toUtf8String(proxyPath.stem());
    if (stem.rfind(kProxyFilePrefix, 0) == 0 && stem.size() > kProxyFilePrefix.size()) {
        return stem.substr(kProxyFilePrefix.size());
    }
    return {};
}

bool ProxyDiskCache::isProxyFileCurrentForSource(const std::filesystem::path& sourcePath,
                                                 const std::filesystem::path& proxyPath,
                                                 const ProxyProfile* expectedProfile) {
    if (proxyPath.empty()) {
        return false;
    }

    std::error_code ec;
    if (!std::filesystem::exists(proxyPath, ec) || ec) {
        return false;
    }
    const auto proxySize = std::filesystem::file_size(proxyPath, ec);
    if (ec || proxySize == 0) {
        return false;
    }

    auto sigRes = readSourceSignature(sourcePath);
    if (!sigRes) {
        return false;
    }

    const std::string embeddedKey = extractCacheKeyFromProxyPath(proxyPath);
    if (!embeddedKey.empty()) {
        if (expectedProfile != nullptr) {
            return embeddedKey == computeCacheKey(sigRes.value(), *expectedProfile);
        }
        const std::string expectedSrcPrefix = computeSourceFingerprintHex(sigRes.value()) + "_";
        return embeddedKey.rfind(expectedSrcPrefix, 0) == 0;
    }

    // Manual/external proxy path: ensure proxy is not older than a modified source file
    const auto proxyMtime = std::filesystem::last_write_time(proxyPath, ec);
    const auto srcMtime = std::filesystem::last_write_time(sourcePath, ec);
    if (!ec && proxyMtime < srcMtime) {
        return false;
    }
    return true;
}

std::string ProxyDiskCache::makeSourceSlotKey(std::string_view canonicalUtf8Path,
                                              const ProxyProfile& profile) {
    return std::string(canonicalUtf8Path) + "#" + std::to_string(profile.maxHeight) + "#" +
           std::to_string(profile.gopSize) + "#" + profile.containerExt;
}

std::optional<std::filesystem::path> ProxyDiskCache::lookupValidProxy(
    const std::filesystem::path& sourcePath,
    const ProxyProfile& profile) {
    const auto sigRes = readSourceSignature(sourcePath);
    if (!sigRes) {
        return std::nullopt;
    }

    const SourceFileSignature& sig = sigRes.value();
    const std::string expectedKey = computeCacheKey(sig, profile);
    const std::string slotKey = makeSourceSlotKey(sig.canonicalUtf8Path, profile);

    std::scoped_lock lock(mutex_);

    // If a prior proxy existed for this exact (sourcePath, profile) with an older signature,
    // invalidate and remove that stale proxy immediately if unpinned.
    if (const auto slotIt = latestKeyBySourceSlot_.find(slotKey);
        slotIt != latestKeyBySourceSlot_.end() && slotIt->second != expectedKey) {
        const std::string staleKey = slotIt->second;
        latestKeyBySourceSlot_.erase(slotIt);
        ++staleInvalidations_;

        if (const auto staleIt = entries_.find(staleKey);
            staleIt != entries_.end() && staleIt->second.pinCount == 0) {
            std::error_code rmEc;
            std::filesystem::remove(staleIt->second.proxyPath, rmEc);
            usedDiskBytes_ = (staleIt->second.sizeBytes <= usedDiskBytes_)
                                 ? (usedDiskBytes_ - staleIt->second.sizeBytes)
                                 : 0;
            lruKeys_.erase(staleIt->second.lruIt);
            entries_.erase(staleIt);
        }
    }

    const auto it = entries_.find(expectedKey);
    if (it == entries_.end()) {
        return std::nullopt;
    }

    std::error_code ec;
    if (!std::filesystem::exists(it->second.proxyPath, ec) || ec) {
        if (it->second.pinCount == 0) {
            usedDiskBytes_ =
                (it->second.sizeBytes <= usedDiskBytes_) ? (usedDiskBytes_ - it->second.sizeBytes) : 0;
            lruKeys_.erase(it->second.lruIt);
            entries_.erase(it);
        }
        return std::nullopt;
    }

    lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
    latestKeyBySourceSlot_[slotKey] = expectedKey;
    return it->second.proxyPath;
}

std::filesystem::path ProxyDiskCache::makeTempPath(std::string_view cacheKey,
                                                   std::string_view containerExt) {
    std::uint64_t id = 0;
    {
        std::scoped_lock lock(mutex_);
        id = tempCounter_++;
        std::error_code ec;
        std::filesystem::create_directories(cacheDir_, ec);
    }

    std::string ext(containerExt);
    if (!ext.empty() && ext.front() != '.') {
        ext.insert(ext.begin(), '.');
    }
    const std::string fname = std::string(kProxyFilePrefix) + std::string(cacheKey) + ext +
                              ".tmp." + std::to_string(id);
    return cacheDir_ / std::u8string(fname.begin(), fname.end());
}

void ProxyDiskCache::evictUnpinnedUntilFitsLocked(std::uint64_t incomingBytes) {
    if ((usedDiskBytes_ + incomingBytes) <= maxDiskBytes_) {
        return;
    }

    // Walk from LRU back toward MRU front, evicting unpinned entries
    for (auto rIt = lruKeys_.rbegin();
         rIt != lruKeys_.rend() && (usedDiskBytes_ + incomingBytes) > maxDiskBytes_;) {
        const std::string victimKey = *rIt;
        const auto eIt = entries_.find(victimKey);
        if (eIt == entries_.end()) {
            auto baseIt = std::next(rIt).base();
            baseIt = lruKeys_.erase(baseIt);
            rIt = std::reverse_iterator(baseIt);
            continue;
        }
        if (eIt->second.pinCount > 0) {
            ++rIt;
            continue;
        }

        std::error_code rmEc;
        std::filesystem::remove(eIt->second.proxyPath, rmEc);
        usedDiskBytes_ =
            (eIt->second.sizeBytes <= usedDiskBytes_) ? (usedDiskBytes_ - eIt->second.sizeBytes) : 0;
        if (eIt->second.sourceSig.has_value()) {
            const std::string slot =
                makeSourceSlotKey(eIt->second.sourceSig->canonicalUtf8Path, eIt->second.profile);
            if (const auto sIt = latestKeyBySourceSlot_.find(slot);
                sIt != latestKeyBySourceSlot_.end() && sIt->second == victimKey) {
                latestKeyBySourceSlot_.erase(sIt);
            }
        }
        entries_.erase(eIt);
        ++evictions_;

        auto baseIt = std::next(rIt).base();
        baseIt = lruKeys_.erase(baseIt);
        rIt = std::reverse_iterator(baseIt);
    }
}

core::Result<std::filesystem::path> ProxyDiskCache::publishTempFile(
    const std::string& cacheKey,
    const std::filesystem::path& tempPath,
    const SourceFileSignature& sourceSig,
    const ProxyProfile& profile) {
    if (cacheKey.empty() || tempPath.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Invalid cacheKey or tempPath");
    }

    std::error_code ec;
    if (!std::filesystem::exists(tempPath, ec) || ec) {
        return core::Err(core::ErrorCode::IoError, "Temp proxy file does not exist");
    }

    const std::uint64_t fileBytes = std::filesystem::file_size(tempPath, ec);
    if (ec || fileBytes == 0) {
        std::filesystem::remove(tempPath, ec);
        return core::Err(core::ErrorCode::IoError, "Temp proxy file is empty or unreadable");
    }

    std::scoped_lock lock(mutex_);

    // Remove any existing entry for the exact same key (if unpinned) before quota accounting
    std::uint32_t preservedPins = 0;
    if (const auto existing = entries_.find(cacheKey); existing != entries_.end()) {
        preservedPins = existing->second.pinCount;
        usedDiskBytes_ = (existing->second.sizeBytes <= usedDiskBytes_)
                             ? (usedDiskBytes_ - existing->second.sizeBytes)
                             : 0;
        lruKeys_.erase(existing->second.lruIt);
        entries_.erase(existing);
    }

    // Also purge any older stale proxy for the same (sourcePath, profile) if unpinned
    const std::string slotKey = makeSourceSlotKey(sourceSig.canonicalUtf8Path, profile);
    if (const auto slotIt = latestKeyBySourceSlot_.find(slotKey);
        slotIt != latestKeyBySourceSlot_.end() && slotIt->second != cacheKey) {
        const std::string staleKey = slotIt->second;
        latestKeyBySourceSlot_.erase(slotIt);
        ++staleInvalidations_;
        if (const auto staleIt = entries_.find(staleKey);
            staleIt != entries_.end() && staleIt->second.pinCount == 0) {
            std::error_code rmEc;
            std::filesystem::remove(staleIt->second.proxyPath, rmEc);
            usedDiskBytes_ = (staleIt->second.sizeBytes <= usedDiskBytes_)
                                 ? (usedDiskBytes_ - staleIt->second.sizeBytes)
                                 : 0;
            lruKeys_.erase(staleIt->second.lruIt);
            entries_.erase(staleIt);
        }
    }

    evictUnpinnedUntilFitsLocked(fileBytes);
    if ((usedDiskBytes_ + fileBytes) > maxDiskBytes_) {
        std::filesystem::remove(tempPath, ec);
        return core::Err(core::ErrorCode::OutOfRange,
                         "Proxy disk cache quota exceeded (unable to fit new proxy file)");
    }

    std::string ext = profile.containerExt;
    if (!ext.empty() && ext.front() != '.') {
        ext.insert(ext.begin(), '.');
    }
    const std::string finalName = std::string(kProxyFilePrefix) + cacheKey + ext;
    const std::filesystem::path finalPath =
        cacheDir_ / std::u8string(finalName.begin(), finalName.end());

    if (!atomicReplaceFile(tempPath, finalPath)) {
        std::filesystem::remove(tempPath, ec);
        return core::Err(core::ErrorCode::IoError, "Atomic rename of proxy file failed");
    }

    lruKeys_.push_front(cacheKey);
    Entry entry;
    entry.cacheKey = cacheKey;
    entry.proxyPath = finalPath;
    entry.sizeBytes = fileBytes;
    entry.pinCount = preservedPins;
    entry.sourceSig = sourceSig;
    entry.profile = profile;
    entry.lruIt = lruKeys_.begin();

    entries_.emplace(cacheKey, std::move(entry));
    latestKeyBySourceSlot_[slotKey] = cacheKey;
    usedDiskBytes_ += fileBytes;
    return finalPath;
}

bool ProxyDiskCache::pin(std::string_view cacheKey) {
    std::scoped_lock lock(mutex_);
    const auto it = entries_.find(std::string(cacheKey));
    if (it == entries_.end()) {
        return false;
    }
    ++it->second.pinCount;
    lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
    return true;
}

bool ProxyDiskCache::unpin(std::string_view cacheKey) {
    std::scoped_lock lock(mutex_);
    const auto it = entries_.find(std::string(cacheKey));
    if (it == entries_.end() || it->second.pinCount == 0) {
        return false;
    }
    --it->second.pinCount;
    evictUnpinnedUntilFitsLocked(0);
    return true;
}

bool ProxyDiskCache::pinByPath(const std::filesystem::path& proxyPath) {
    const std::string key = extractCacheKeyFromProxyPath(proxyPath);
    return !key.empty() && pin(key);
}

bool ProxyDiskCache::unpinByPath(const std::filesystem::path& proxyPath) {
    const std::string key = extractCacheKeyFromProxyPath(proxyPath);
    return !key.empty() && unpin(key);
}

void ProxyDiskCache::touchByPath(const std::filesystem::path& proxyPath) {
    const std::string key = extractCacheKeyFromProxyPath(proxyPath);
    if (key.empty()) {
        return;
    }
    std::scoped_lock lock(mutex_);
    if (const auto it = entries_.find(key); it != entries_.end()) {
        lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
    }
}

void ProxyDiskCache::setMaxDiskBytes(std::uint64_t maxDiskBytes) {
    std::scoped_lock lock(mutex_);
    maxDiskBytes_ = maxDiskBytes;
    evictUnpinnedUntilFitsLocked(0);
}

void ProxyDiskCache::clearUnpinned() {
    std::scoped_lock lock(mutex_);
    const std::uint64_t savedMax = maxDiskBytes_;
    maxDiskBytes_ = 0;
    evictUnpinnedUntilFitsLocked(0);
    maxDiskBytes_ = savedMax;
}

std::uint64_t ProxyDiskCache::maxDiskBytes() const {
    std::scoped_lock lock(mutex_);
    return maxDiskBytes_;
}

std::uint64_t ProxyDiskCache::usedDiskBytes() const {
    std::scoped_lock lock(mutex_);
    return usedDiskBytes_;
}

std::size_t ProxyDiskCache::entryCount() const {
    std::scoped_lock lock(mutex_);
    return entries_.size();
}

std::size_t ProxyDiskCache::pinnedEntryCount() const {
    std::scoped_lock lock(mutex_);
    std::size_t count = 0;
    for (const auto& [_, e] : entries_) {
        if (e.pinCount > 0) {
            ++count;
        }
    }
    return count;
}

std::uint64_t ProxyDiskCache::evictionCount() const {
    std::scoped_lock lock(mutex_);
    return evictions_;
}

std::uint64_t ProxyDiskCache::staleInvalidationCount() const {
    std::scoped_lock lock(mutex_);
    return staleInvalidations_;
}

} // namespace cutpro::media
