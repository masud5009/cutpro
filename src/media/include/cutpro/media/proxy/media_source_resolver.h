#pragma once

#include <cutpro/core/model/media_asset.h>
#include <cutpro/media/proxy/proxy_disk_cache.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace cutpro::media {

enum class ResolveMode : std::uint8_t {
    Preview = 0,
    Export = 1,
};

struct ResolvedMediaSource {
    std::filesystem::path path;
    std::string streamVariantTag = "original"; // "original" or "proxy"
    bool isProxy = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    double normalizedScaleX = 1.0;
    double normalizedScaleY = 1.0;

    [[nodiscard]] friend bool operator==(const ResolvedMediaSource&,
                                         const ResolvedMediaSource&) noexcept = default;
};

// Tells the frames of one file from those of another in a cache, also when an asset gets another file
[[nodiscard]] std::string frameVariant(const ResolvedMediaSource& source);

// Thread-safe resolver mapping canonical `MediaAsset` references to either proxy streams
// (during interactive preview when ready, enabled, and valid) or full-resolution original media
// (unconditionally during `ResolveMode::Export`, or whenever proxy is disabled/missing/stale).
// Never alters timeline `RationalTime` coordinates or clip durations.
class MediaSourceResolver {
public:
    explicit MediaSourceResolver(std::shared_ptr<ProxyDiskCache> diskCache = nullptr) noexcept;

    [[nodiscard]] ResolvedMediaSource resolve(const core::MediaAsset& asset,
                                              ResolveMode mode,
                                              bool proxiesEnabled) const;

private:
    std::shared_ptr<ProxyDiskCache> diskCache_;
};

} // namespace cutpro::media
