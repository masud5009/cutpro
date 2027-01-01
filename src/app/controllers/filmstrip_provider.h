#pragma once

#include <cutpro/core/math/log_color_space.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/media/cache/thumbnail_cache.h>

#include <QImage>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace cutpro::core {
struct Project;
} // namespace cutpro::core

namespace cutpro::app {

// Provides asynchronous, viewport-virtualized filmstrip frames for timeline video clips
// (`image://filmstrip/<percent-encoded-asset-id>/<timeMs>`).
// Backed by a bounded 24 MB LRU `media::ThumbnailCache` and capped concurrent decodes so
// scrolling long timelines stays smooth on 8 GB iGPU machines.
class FilmstripProvider {
public:
    static constexpr const char* kImageProviderId = "filmstrip";
    static constexpr std::size_t kMaxCacheBytes = 24ULL * 1024ULL * 1024ULL;
    static constexpr int kMaxConcurrentDecodes = 2;

    struct AssetEntry {
        std::filesystem::path filePath;
        core::InputColorProfile inputProfile = core::InputColorProfile::Rec709;
        std::int64_t durationMs = 0;
        bool isImage = false;
    };

    struct SharedState {
        std::mutex mutex;
        std::unordered_map<std::string, AssetEntry> assets;
        std::atomic<bool> shutDown{false};
        media::ThumbnailCache cache{kMaxCacheBytes};

        std::mutex decodeMutex;
        std::condition_variable decodeCv;
        int activeDecodes = 0;
    };

    FilmstripProvider();
    ~FilmstripProvider();

    FilmstripProvider(const FilmstripProvider&) = delete;
    FilmstripProvider& operator=(const FilmstripProvider&) = delete;

    void syncFromProject(const core::Project& project);
    void invalidateAsset(const core::AssetId& assetId);
    void shutdown();

    [[nodiscard]] QImage requestFrame(const QString& id, QSize* size, const QSize& requestedSize);
    [[nodiscard]] std::size_t cacheUsedBytes() const;
    [[nodiscard]] QQuickImageProvider* createImageProvider() const;

private:
    std::shared_ptr<SharedState> state_;
};

} // namespace cutpro::app
