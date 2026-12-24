#include <cutpro/render/passes/luma_matte_cache.h>

#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>

#include <algorithm>
#include <cstring>
#include <system_error>

namespace cutpro::render {

namespace {

constexpr std::size_t kMaxEntries = 64; // Also bounds the zero-byte "undecodable" entries
constexpr const char* kUnsupportedMessage = "Luma matte must be a readable PNG, JPG or BMP image";

[[nodiscard]] std::shared_ptr<const R8MattePlane> decodeMatte(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    QImageReader reader(QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                                          static_cast<qsizetype>(u8.size())));
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const QByteArray format = reader.format();
    if (format != "png" && format != "jpeg" && format != "jpg" && format != "bmp") {
        return nullptr;
    }
    const QSize limit(LumaMatteCache::kMaxDimension, LumaMatteCache::kMaxDimension);
    const QSize full = reader.size();
    if (full.isValid() &&
        (full.width() > limit.width() || full.height() > limit.height())) {
        reader.setScaledSize(full.scaled(limit, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    }
    QImage img = reader.read();
    if (img.isNull()) {
        return nullptr;
    }
    if (img.width() > limit.width() || img.height() > limit.height()) {
        img = img.scaled(limit, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (img.hasAlphaChannel()) {
        QImage flat(img.size(), QImage::Format_RGB32);
        flat.fill(Qt::black);
        QPainter painter(&flat);
        painter.drawImage(0, 0, img);
        painter.end();
        img = std::move(flat);
    }
    img = img.convertToFormat(QImage::Format_Grayscale8);
    if (img.isNull()) {
        return nullptr;
    }

    auto plane = std::make_shared<R8MattePlane>();
    plane->width = static_cast<std::uint32_t>(img.width());
    plane->height = static_cast<std::uint32_t>(img.height());
    plane->strideBytes = plane->width;
    plane->r8Pixels.resize(static_cast<std::size_t>(plane->width) * plane->height);
    for (int y = 0; y < img.height(); ++y) {
        std::memcpy(plane->r8Pixels.data() + static_cast<std::size_t>(y) * plane->width,
                    img.constScanLine(y),
                    plane->width);
    }
    return plane;
}

} // namespace

LumaMatteCache::LumaMatteCache(std::size_t maxBytes) : maxBytes_(maxBytes) {}

std::size_t LumaMatteCache::maxBytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return maxBytes_;
}

void LumaMatteCache::setMaxBytes(std::size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    maxBytes_ = maxBytes;
    evictToBudgetLocked();
}

std::size_t LumaMatteCache::usedBytes() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return usedBytes_;
}

std::size_t LumaMatteCache::entryCount() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

void LumaMatteCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    usedBytes_ = 0;
}

core::Result<std::shared_ptr<const R8MattePlane>> LumaMatteCache::getOrLoad(
    const std::filesystem::path& imagePath) {
    std::error_code ec;
    if (imagePath.empty() || !std::filesystem::is_regular_file(imagePath, ec)) {
        return core::Err(core::ErrorCode::NotFound, "Luma matte image not found");
    }
    const std::uintmax_t size = std::filesystem::file_size(imagePath, ec);
    if (ec) {
        return core::Err(core::ErrorCode::IoError, "Failed to query luma matte file");
    }
    const auto mtime = std::filesystem::last_write_time(imagePath, ec);
    const std::int64_t ticks =
        ec ? 0 : static_cast<std::int64_t>(mtime.time_since_epoch().count());
    const std::filesystem::path canon = std::filesystem::weakly_canonical(imagePath, ec);
    const std::u8string u8 = (ec ? imagePath : canon).u8string();
    const std::string key = std::string(u8.begin(), u8.end()) + "|sz=" + std::to_string(size) +
                            "|mt=" + std::to_string(ticks);

    std::shared_ptr<const R8MattePlane> plane;
    bool cached = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto it = entries_.find(key); it != entries_.end()) {
            it->second.lastAccessTick = ++accessCounter_;
            plane = it->second.payload;
            cached = true;
        }
    }
    if (!cached) {
        plane = decodeMatte(imagePath); // Outside the lock so other readers never stall
        std::lock_guard<std::mutex> lock(mutex_);
        insertLocked(key, plane);
    }
    if (plane == nullptr) {
        return core::Err(core::ErrorCode::InvalidArgument, kUnsupportedMessage);
    }
    return plane;
}

void LumaMatteCache::insertLocked(const std::string& key,
                                  std::shared_ptr<const R8MattePlane> payload) {
    const std::size_t bytes = (payload != nullptr) ? payload->byteSize() : 0U;
    if (bytes > maxBytes_ || entries_.contains(key)) {
        return;
    }
    entries_.emplace(key, CacheEntry{std::move(payload), bytes, ++accessCounter_});
    usedBytes_ += bytes;
    evictToBudgetLocked();
}

void LumaMatteCache::evictToBudgetLocked() {
    while ((usedBytes_ > maxBytes_ || entries_.size() > kMaxEntries) && !entries_.empty()) {
        const auto oldest =
            std::min_element(entries_.begin(), entries_.end(), [](const auto& a, const auto& b) {
                return a.second.lastAccessTick < b.second.lastAccessTick;
            });
        usedBytes_ -= oldest->second.byteSize;
        entries_.erase(oldest);
    }
}

LumaMatteCache& sharedLumaMatteCache() {
    static LumaMatteCache sInstance;
    return sInstance;
}

} // namespace cutpro::render
