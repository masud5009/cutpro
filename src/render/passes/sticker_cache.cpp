#include <cutpro/render/passes/sticker_cache.h>

#include <cutpro/render/rhi/rhi_context.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointF>
#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QPolygonF>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace cutpro::render {

namespace {

[[nodiscard]] QString fsPathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] std::string fsPathToKey(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::shared_ptr<const RgbaImageFrame> qImageToRgbaFrame(const QImage& raw) {
    if (raw.isNull() || raw.width() <= 0 || raw.height() <= 0) {
        return nullptr;
    }

    QImage scaled = raw;
    if (scaled.width() > 1024 || scaled.height() > 1024) {
        scaled = scaled.scaled(1024, 1024, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    const QImage premul = scaled.convertToFormat(QImage::Format_RGBA8888_Premultiplied);

    auto frame = std::make_shared<RgbaImageFrame>();
    frame->width = static_cast<std::uint32_t>(premul.width());
    frame->height = static_cast<std::uint32_t>(premul.height());
    frame->strideBytes = frame->width * 4U;
    frame->referenceCanvasWidth = 1920.0f;
    frame->referenceCanvasHeight = 1080.0f;
    frame->premulRgbaPixels.resize(
        static_cast<std::size_t>(frame->strideBytes) * frame->height);

    for (int y = 0; y < premul.height(); ++y) {
        std::memcpy(frame->premulRgbaPixels.data() +
                        static_cast<std::size_t>(y) * frame->strideBytes,
                    premul.constScanLine(y),
                    frame->strideBytes);
    }
    return frame;
}

[[nodiscard]] std::filesystem::path locateBuiltInStickerSvg(std::string_view fileName) {
    const QString qRel = QStringLiteral("assets/stickers/") +
                         QString::fromUtf8(fileName.data(), static_cast<qsizetype>(fileName.size()));

    QStringList roots;
    if (QCoreApplication::instance() != nullptr) {
        const QString appDir = QCoreApplication::applicationDirPath();
        roots << appDir << (appDir + QStringLiteral("/.."))
              << (appDir + QStringLiteral("/../.."));
    }
    roots << QDir::currentPath();

    for (const QString& r : roots) {
        const QString candidate = QDir(r).filePath(qRel);
        if (QFileInfo::exists(candidate)) {
            const QByteArray u8 = candidate.toUtf8();
            return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
        }
    }
    return {};
}

[[nodiscard]] QImage renderProceduralBuiltInFrame(std::string_view stickerId,
                                                  int frameIndex,
                                                  int totalFrames) {
    if (stickerId == "builtin:pulse_ring") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        const float t = static_cast<float>(frameIndex) / static_cast<float>(std::max(1, totalFrames));
        const float outerR = 32.0f + 52.0f * t;
        const int outerAlpha = static_cast<int>(std::lround(235.0f * (1.0f - 0.75f * t)));

        p.setPen(QPen(QColor(56, 189, 248, outerAlpha), 8.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(90.0, 90.0), outerR, outerR);

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(16, 185, 129, 235));
        p.drawEllipse(QPointF(90.0, 90.0), 22.0 + 6.0 * std::sin(t * 2.0f * std::numbers::pi_v<float>),
                      22.0 + 6.0 * std::sin(t * 2.0f * std::numbers::pi_v<float>));
        return img;
    }

    if (stickerId == "builtin:star_burst") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPolygonF star;
        for (int i = 0; i < 10; ++i) {
            const double ang =
                -0.5 * std::numbers::pi + static_cast<double>(i) * (std::numbers::pi / 5.0);
            const double rad = (i % 2 == 0) ? 78.0 : 36.0;
            star << QPointF(90.0 + std::cos(ang) * rad, 90.0 + std::sin(ang) * rad);
        }
        p.setPen(QPen(QColor(234, 88, 12), 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(250, 204, 21));
        p.drawPolygon(star);
        return img;
    }

    if (stickerId == "builtin:arrow_highlight") {
        QImage img(220, 160, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath curve;
        curve.moveTo(22.0, 136.0);
        curve.cubicTo(36.0, 62.0, 92.0, 38.0, 158.0, 44.0);
        p.strokePath(curve, QPen(QColor(56, 189, 248), 14.0, Qt::SolidLine, Qt::RoundCap));
        QPolygonF head;
        head << QPointF(146.0, 18.0) << QPointF(202.0, 48.0) << QPointF(144.0, 76.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(56, 189, 248));
        p.drawPolygon(head);
        return img;
    }

    // Default: "builtin:rec_badge"
    QImage img(220, 84, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(239, 68, 68), 4.0));
    p.setBrush(QColor(24, 24, 27, 224));
    p.drawRoundedRect(QRectF(4.0, 4.0, 212.0, 76.0), 22.0, 22.0);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(239, 68, 68));
    p.drawEllipse(QPointF(44.0, 42.0), 14.0, 14.0);
    QFont f(QStringLiteral("Segoe UI"));
    f.setPixelSize(34);
    f.setBold(true);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(72.0, 4.0, 136.0, 76.0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("REC"));
    return img;
}

} // namespace

StickerCache::StickerCache(std::size_t maxCacheBytes) : maxBytes_(maxCacheBytes) {}

std::vector<BuiltInStickerInfo> StickerCache::builtInStickers() {
    return {
        BuiltInStickerInfo{"builtin:rec_badge", "REC Studio Badge", false},
        BuiltInStickerInfo{"builtin:star_burst", "Gold Star Burst", false},
        BuiltInStickerInfo{"builtin:arrow_highlight", "Neon Callout Arrow", false},
        BuiltInStickerInfo{"builtin:pulse_ring", "Animated Pulse Ring", true},
    };
}

std::vector<std::string> StickerCache::supportedImageFormats() {
    ensureGuiPlatformInitialized();
    const QList<QByteArray> formats = QImageReader::supportedImageFormats();
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(formats.size()));
    for (const QByteArray& fmt : formats) {
        out.emplace_back(fmt.constData(), static_cast<std::size_t>(fmt.size()));
    }
    return out;
}

void StickerCache::setMaxBytes(std::size_t maxBytes) {
    std::scoped_lock lock(mutex_);
    maxBytes_ = maxBytes;
    evictUntilFitsLocked(0);
}

void StickerCache::clear() {
    std::scoped_lock lock(mutex_);
    cache_.clear();
    lruKeys_.clear();
    usedBytes_ = 0;
}

std::size_t StickerCache::maxBytes() const {
    std::scoped_lock lock(mutex_);
    return maxBytes_;
}

std::size_t StickerCache::usedBytes() const {
    std::scoped_lock lock(mutex_);
    return usedBytes_;
}

std::size_t StickerCache::entryCount() const {
    std::scoped_lock lock(mutex_);
    return cache_.size();
}

std::uint64_t StickerCache::hitCount() const {
    std::scoped_lock lock(mutex_);
    return hits_;
}

std::uint64_t StickerCache::missCount() const {
    std::scoped_lock lock(mutex_);
    return misses_;
}

std::uint64_t StickerCache::evictionCount() const {
    std::scoped_lock lock(mutex_);
    return evictions_;
}

void StickerCache::evictUntilFitsLocked(std::size_t incomingBytes) {
    while (!lruKeys_.empty() && (usedBytes_ + incomingBytes > maxBytes_)) {
        const std::string oldestKey = lruKeys_.back();
        lruKeys_.pop_back();
        if (const auto it = cache_.find(oldestKey); it != cache_.end()) {
            usedBytes_ -= std::min(usedBytes_, it->second.sequence.byteSize());
            cache_.erase(it);
            ++evictions_;
        }
    }
}

StickerCache::DecodedAnimationSequence StickerCache::decodeStickerSource(
    const std::string& stickerId,
    const std::filesystem::path& filePath) {
    ensureGuiPlatformInitialized();
    DecodedAnimationSequence seq;

    // 1. Animated built-in procedural sticker
    if (stickerId == "builtin:pulse_ring") {
        constexpr int kFrames = 10;
        constexpr double kFrameDt = 1.0 / 12.0;
        double cum = 0.0;
        for (int i = 0; i < kFrames; ++i) {
            auto f = qImageToRgbaFrame(renderProceduralBuiltInFrame(stickerId, i, kFrames));
            if (f) {
                cum += kFrameDt;
                seq.frames.push_back(std::move(f));
                seq.cumulativeEndSeconds.push_back(cum);
            }
        }
        seq.totalDurationSeconds = cum;
        return seq;
    }

    // Resolve SVG path for static built-ins when `filePath` is empty
    std::filesystem::path effectivePath = filePath;
    if (effectivePath.empty() && stickerId.starts_with("builtin:")) {
        if (stickerId == "builtin:rec_badge") {
            effectivePath = locateBuiltInStickerSvg("rec_badge.svg");
        } else if (stickerId == "builtin:star_burst") {
            effectivePath = locateBuiltInStickerSvg("star_burst.svg");
        } else if (stickerId == "builtin:arrow_highlight") {
            effectivePath = locateBuiltInStickerSvg("arrow_highlight.svg");
        }
    }

    if (!effectivePath.empty()) {
        const QString qPath = fsPathToQString(effectivePath);

        // 2. Sprite-sheet `.json` animated sticker descriptor
        if (qPath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
            QFile jf(qPath);
            if (jf.open(QIODevice::ReadOnly)) {
                const QJsonDocument doc = QJsonDocument::fromJson(jf.readAll());
                if (doc.isObject()) {
                    const QJsonObject obj = doc.object();
                    const QString relImg = obj.value(QStringLiteral("image")).toString();
                    const int cols = std::max(1, obj.value(QStringLiteral("columns")).toInt(1));
                    const int rows = std::max(1, obj.value(QStringLiteral("rows")).toInt(1));
                    const int count =
                        std::max(1, obj.value(QStringLiteral("frameCount")).toInt(cols * rows));
                    const double fps =
                        std::clamp(obj.value(QStringLiteral("fps")).toDouble(12.0), 1.0, 120.0);

                    const QString sheetPath =
                        QFileInfo(qPath).dir().filePath(relImg);
                    const QImage sheet(sheetPath);
                    if (!sheet.isNull() && sheet.width() >= cols && sheet.height() >= rows) {
                        const int cellW = sheet.width() / cols;
                        const int cellH = sheet.height() / rows;
                        const double dt = 1.0 / fps;
                        double cum = 0.0;
                        for (int idx = 0; idx < std::min(count, cols * rows); ++idx) {
                            const int c = idx % cols;
                            const int r = idx / cols;
                            const QImage sub = sheet.copy(c * cellW, r * cellH, cellW, cellH);
                            if (auto f = qImageToRgbaFrame(sub)) {
                                cum += dt;
                                seq.frames.push_back(std::move(f));
                                seq.cumulativeEndSeconds.push_back(cum);
                            }
                        }
                        seq.totalDurationSeconds = cum;
                        if (!seq.frames.empty()) {
                            return seq;
                        }
                    }
                }
            }
        } else {
            // 3. Multi-frame animated GIF or static PNG/JPEG/SVG/BMP via `QImageReader`
            QImageReader reader(qPath);
            reader.setAutoTransform(true);
            if (reader.canRead()) {
                double cum = 0.0;
                constexpr int kMaxAnimatedStickerFrames = 180;
                for (int i = 0; i < kMaxAnimatedStickerFrames; ++i) {
                    const QImage img = reader.read();
                    if (img.isNull()) {
                        break;
                    }
                    const int delayMs = reader.nextImageDelay();
                    const double dt = (delayMs > 0) ? (static_cast<double>(delayMs) / 1000.0)
                                                    : (1.0 / 12.0);
                    if (auto f = qImageToRgbaFrame(img)) {
                        cum += dt;
                        seq.frames.push_back(std::move(f));
                        seq.cumulativeEndSeconds.push_back(cum);
                    }
                    if (!reader.jumpToNextImage()) {
                        break;
                    }
                }
                if (seq.frames.size() <= 1) {
                    seq.totalDurationSeconds = 0.0;
                } else {
                    seq.totalDurationSeconds = cum;
                }
                if (!seq.frames.empty()) {
                    return seq;
                }
            }
        }
    }

    // 4. Procedural fallback for built-in IDs if run outside repo/install working directory
    if (stickerId.starts_with("builtin:")) {
        if (auto f = qImageToRgbaFrame(renderProceduralBuiltInFrame(stickerId, 0, 1))) {
            seq.frames.push_back(std::move(f));
            seq.cumulativeEndSeconds.push_back(0.0);
        }
    }

    return seq;
}

std::shared_ptr<const RgbaImageFrame> StickerCache::sampleFrame(
    const core::StickerClipSource& source,
    const core::RationalTime& clipLocalTime,
    const std::filesystem::path& resolvedAssetPath) {
    const std::filesystem::path effectivePath =
        !source.filePath.empty() ? source.filePath : resolvedAssetPath;
    if (source.stickerId.empty() && effectivePath.empty()) {
        return nullptr;
    }

    const std::string key = source.stickerId + "|" + fsPathToKey(effectivePath);

    DecodedAnimationSequence seqCopy;
    bool foundInCache = false;
    {
        std::scoped_lock lock(mutex_);
        if (const auto it = cache_.find(key); it != cache_.end()) {
            lruKeys_.splice(lruKeys_.begin(), lruKeys_, it->second.lruIt);
            seqCopy = it->second.sequence;
            foundInCache = true;
            ++hits_;
        } else {
            ++misses_;
        }
    }

    if (!foundInCache) {
        seqCopy = decodeStickerSource(source.stickerId, effectivePath);
        if (seqCopy.frames.empty()) {
            return nullptr;
        }
        std::scoped_lock lock(mutex_);
        const std::size_t bytes = seqCopy.byteSize();
        if (bytes <= maxBytes_) {
            if (const auto existing = cache_.find(key); existing != cache_.end()) {
                usedBytes_ -= std::min(usedBytes_, existing->second.sequence.byteSize());
                lruKeys_.erase(existing->second.lruIt);
                cache_.erase(existing);
            }
            evictUntilFitsLocked(bytes);
            lruKeys_.push_front(key);
            cache_.emplace(key, CacheEntry{seqCopy, lruKeys_.begin()});
            usedBytes_ += bytes;
        }
    }

    if (seqCopy.frames.empty()) {
        return nullptr;
    }
    if (seqCopy.frames.size() == 1 || seqCopy.totalDurationSeconds <= 1e-5) {
        return seqCopy.frames.front();
    }

    const double rate = std::clamp(source.playbackRate, 0.05, 16.0);
    const double scaledSec = std::max(0.0, clipLocalTime.toSecondsDouble()) * rate;
    const double totalDur = seqCopy.totalDurationSeconds;

    double querySec = scaledSec;
    if (source.loopAnimation) {
        querySec = std::fmod(scaledSec, totalDur);
    } else if (querySec >= totalDur) {
        return seqCopy.frames.back();
    }

    const auto it = std::upper_bound(
        seqCopy.cumulativeEndSeconds.begin(), seqCopy.cumulativeEndSeconds.end(), querySec);
    const std::size_t idx = (it == seqCopy.cumulativeEndSeconds.end())
                                ? (seqCopy.frames.size() - 1U)
                                : static_cast<std::size_t>(std::distance(
                                      seqCopy.cumulativeEndSeconds.begin(), it));
    return seqCopy.frames[std::min(idx, seqCopy.frames.size() - 1U)];
}

core::Vec2 StickerCache::measureNormalizedSize(
    const core::StickerClipSource& source,
    const std::filesystem::path& resolvedAssetPath,
    std::uint32_t sequenceWidth,
    std::uint32_t sequenceHeight) {
    auto frame = sampleFrame(
        source, core::RationalTime{0, core::Rational{30, 1}}, resolvedAssetPath);
    if (!frame || frame->width == 0 || frame->height == 0) {
        return core::Vec2{0.15f, 0.15f};
    }
    const float refW = static_cast<float>(std::max<std::uint32_t>(16U, sequenceWidth));
    const float refH = static_cast<float>(std::max<std::uint32_t>(16U, sequenceHeight));
    const float scale = refH / std::max(1.0f, frame->referenceCanvasHeight);
    return core::Vec2{
        (static_cast<float>(frame->width) * scale) / refW,
        (static_cast<float>(frame->height) * scale) / refH,
    };
}

StickerCache& sharedStickerCache() {
    static StickerCache sInstance(32ULL * 1024ULL * 1024ULL);
    return sInstance;
}

} // namespace cutpro::render
