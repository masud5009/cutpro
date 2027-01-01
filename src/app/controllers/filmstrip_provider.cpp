#include "controllers/filmstrip_provider.h"

#include <cutpro/core/model/project.h>
#include <cutpro/core/time/rational_time.h>

#include <QUrl>

#include <algorithm>
#include <cmath>
#include <system_error>

namespace cutpro::app {

namespace {

[[nodiscard]] QImage toQImageCopy(const media::ThumbnailImage& thumb) {
    if (thumb.width == 0 || thumb.height == 0 ||
        thumb.rgbaPixels.size() < static_cast<std::size_t>(thumb.width) * thumb.height * 4U) {
        return {};
    }
    QImage view(thumb.rgbaPixels.data(),
                static_cast<int>(thumb.width),
                static_cast<int>(thumb.height),
                static_cast<int>(thumb.width * 4U),
                QImage::Format_RGBA8888);
    return view.copy();
}

[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> normalizeTileSize(const QSize& req) noexcept {
    int w = (req.isValid() && req.width() > 0) ? req.width() : 128;
    int h = (req.isValid() && req.height() > 0) ? req.height() : 72;
    w = std::clamp(w, 48, 160);
    h = std::clamp(h, 28, 96);
    w = (w / 2) * 2;
    h = (h / 2) * 2;
    return {static_cast<std::uint32_t>(std::max(48, w)),
            static_cast<std::uint32_t>(std::max(28, h))};
}

class ScopedDecodeSlot {
public:
    explicit ScopedDecodeSlot(FilmstripProvider::SharedState& st) : state_(st) {
        std::unique_lock lock(state_.decodeMutex);
        state_.decodeCv.wait(lock, [&]() {
            return state_.shutDown.load(std::memory_order_acquire) ||
                   state_.activeDecodes < FilmstripProvider::kMaxConcurrentDecodes;
        });
        if (!state_.shutDown.load(std::memory_order_acquire)) {
            ++state_.activeDecodes;
            acquired_ = true;
        }
    }

    ~ScopedDecodeSlot() {
        if (acquired_) {
            {
                std::scoped_lock lock(state_.decodeMutex);
                --state_.activeDecodes;
            }
            state_.decodeCv.notify_one();
        }
    }

    [[nodiscard]] bool acquired() const noexcept { return acquired_; }

private:
    FilmstripProvider::SharedState& state_;
    bool acquired_ = false;
};

class FilmstripImageProvider final : public QQuickImageProvider {
public:
    explicit FilmstripImageProvider(std::shared_ptr<FilmstripProvider::SharedState> state)
        : QQuickImageProvider(QQuickImageProvider::Image,
                              QQuickImageProvider::ForceAsynchronousImageLoading),
          state_(std::move(state)) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override {
        if (!state_ || state_->shutDown.load(std::memory_order_acquire)) {
            return {};
        }

        const QString clean = id.section(QLatin1Char('?'), 0, 0);
        const int slash = clean.lastIndexOf(QLatin1Char('/'));
        if (slash <= 0 || slash + 1 >= clean.size()) {
            return {};
        }

        const std::string assetId =
            QUrl::fromPercentEncoding(clean.left(slash).toUtf8()).toStdString();
        bool okMs = false;
        const std::int64_t rawMs = clean.mid(slash + 1).toLongLong(&okMs);
        if (assetId.empty() || !okMs) {
            return {};
        }

        FilmstripProvider::AssetEntry entry;
        {
            std::scoped_lock lock(state_->mutex);
            const auto it = state_->assets.find(assetId);
            if (it == state_->assets.end()) {
                return {};
            }
            entry = it->second;
        }

        std::int64_t clampedMs = std::max<std::int64_t>(0, rawMs);
        if (entry.isImage) {
            clampedMs = 0;
        } else if (entry.durationMs > 100) {
            clampedMs = std::min<std::int64_t>(clampedMs, entry.durationMs - 50);
        }

        const auto [w, h] = normalizeTileSize(requestedSize);
        const core::AssetId typedId{assetId};
        const core::RationalTime ts{clampedMs, core::Rational{1000, 1}};

        if (const auto hit = state_->cache.getCached(typedId, ts, w, h, entry.inputProfile)) {
            QImage img = toQImageCopy(*hit);
            if (size != nullptr) {
                *size = img.size();
            }
            return img;
        }

        if (entry.filePath.empty()) {
            return {};
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(entry.filePath, ec) || ec) {
            return {};
        }

        ScopedDecodeSlot slot(*state_);
        if (!slot.acquired() || state_->shutDown.load(std::memory_order_acquire)) {
            return {};
        }

        // Re-check cache in case another worker decoded this bucket while we waited for a slot.
        if (const auto hit = state_->cache.getCached(typedId, ts, w, h, entry.inputProfile)) {
            QImage img = toQImageCopy(*hit);
            if (size != nullptr) {
                *size = img.size();
            }
            return img;
        }

        auto res = media::ThumbnailCache::extractThumbnail(
            entry.filePath, ts, w, h, {}, entry.inputProfile);
        if (!res || res.value() == nullptr) {
            return {};
        }
        state_->cache.putCached(typedId, res.value());
        QImage img = toQImageCopy(*res.value());
        if (size != nullptr) {
            *size = img.size();
        }
        return img;
    }

private:
    std::shared_ptr<FilmstripProvider::SharedState> state_;
};

} // namespace

FilmstripProvider::FilmstripProvider() : state_(std::make_shared<SharedState>()) {}

FilmstripProvider::~FilmstripProvider() {
    shutdown();
}

void FilmstripProvider::syncFromProject(const core::Project& project) {
    if (!state_ || state_->shutDown.load(std::memory_order_acquire)) {
        return;
    }
    std::unordered_map<std::string, AssetEntry> next;
    std::vector<core::AssetId> invalidated;
    next.reserve(project.assets.size());
    for (const auto& [id, asset] : project.assets) {
        if (!asset.video.has_value() || asset.filePath.empty()) {
            continue;
        }
        AssetEntry entry;
        entry.filePath = asset.filePath;
        entry.inputProfile = core::resolveAssetInputColorProfile(asset);
        entry.durationMs = std::max<std::int64_t>(
            0, static_cast<std::int64_t>(std::llround(asset.duration.toSecondsDouble() * 1000.0)));
        entry.isImage = (asset.kind == core::MediaKind::Image);
        next.emplace(id.value(), std::move(entry));
    }
    {
        std::scoped_lock lock(state_->mutex);
        for (const auto& [key, oldEntry] : state_->assets) {
            const auto it = next.find(key);
            if (it == next.end() || it->second.filePath != oldEntry.filePath ||
                it->second.inputProfile != oldEntry.inputProfile) {
                invalidated.emplace_back(key);
            }
        }
        state_->assets = std::move(next);
    }
    for (const auto& id : invalidated) {
        state_->cache.invalidateAsset(id);
    }
}

void FilmstripProvider::invalidateAsset(const core::AssetId& assetId) {
    if (!state_) {
        return;
    }
    state_->cache.invalidateAsset(assetId);
}

void FilmstripProvider::shutdown() {
    if (!state_) {
        return;
    }
    bool expected = false;
    if (!state_->shutDown.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    state_->decodeCv.notify_all();
    {
        std::scoped_lock lock(state_->mutex);
        state_->assets.clear();
    }
    state_->cache.clear();
}

QImage FilmstripProvider::requestFrame(const QString& id, QSize* size, const QSize& requestedSize) {
    FilmstripImageProvider helper(state_);
    return helper.requestImage(id, size, requestedSize);
}

std::size_t FilmstripProvider::cacheUsedBytes() const {
    return state_ ? state_->cache.usedBytes() : 0;
}

QQuickImageProvider* FilmstripProvider::createImageProvider() const {
    return new FilmstripImageProvider(state_);
}

} // namespace cutpro::app
