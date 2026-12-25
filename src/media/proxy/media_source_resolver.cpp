#include <cutpro/media/proxy/media_source_resolver.h>

#include <utility>

namespace cutpro::media {

std::string frameVariant(const ResolvedMediaSource& source) {
    return source.streamVariantTag + "@" + std::to_string(std::filesystem::hash_value(source.path));
}

MediaSourceResolver::MediaSourceResolver(std::shared_ptr<ProxyDiskCache> diskCache) noexcept
    : diskCache_(std::move(diskCache)) {}

ResolvedMediaSource MediaSourceResolver::resolve(const core::MediaAsset& asset,
                                                 ResolveMode mode,
                                                 bool proxiesEnabled) const {
    const std::uint32_t origW = asset.video.has_value() ? asset.video->width : 0U;
    const std::uint32_t origH = asset.video.has_value() ? asset.video->height : 0U;

    ResolvedMediaSource originalResolved;
    originalResolved.path = asset.filePath;
    originalResolved.streamVariantTag = "original";
    originalResolved.isProxy = false;
    originalResolved.width = origW;
    originalResolved.height = origH;
    originalResolved.normalizedScaleX = 1.0;
    originalResolved.normalizedScaleY = 1.0;

    // Mandatory Rule 3: Export ALWAYS uses full-resolution original media.
    if (mode == ResolveMode::Export) {
        return originalResolved;
    }

    if (!proxiesEnabled || asset.proxy.status != core::ProxyStatus::Ready ||
        asset.proxy.proxyPath.empty()) {
        return originalResolved;
    }

    if (!ProxyDiskCache::isProxyFileCurrentForSource(asset.filePath, asset.proxy.proxyPath)) {
        return originalResolved;
    }

    if (diskCache_) {
        diskCache_->touchByPath(asset.proxy.proxyPath);
    }

    const std::uint32_t proxyW = (asset.proxy.width > 0U) ? asset.proxy.width : origW;
    const std::uint32_t proxyH = (asset.proxy.height > 0U) ? asset.proxy.height : origH;

    ResolvedMediaSource proxyResolved;
    proxyResolved.path = asset.proxy.proxyPath;
    proxyResolved.streamVariantTag = "proxy";
    proxyResolved.isProxy = true;
    proxyResolved.width = proxyW;
    proxyResolved.height = proxyH;
    proxyResolved.normalizedScaleX =
        (origW > 0U && proxyW > 0U) ? (static_cast<double>(proxyW) / static_cast<double>(origW))
                                    : 1.0;
    proxyResolved.normalizedScaleY =
        (origH > 0U && proxyH > 0U) ? (static_cast<double>(proxyH) / static_cast<double>(origH))
                                    : 1.0;
    return proxyResolved;
}

} // namespace cutpro::media
