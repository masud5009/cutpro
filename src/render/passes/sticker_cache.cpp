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
#include <string_view>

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
    const float t = static_cast<float>(frameIndex) / static_cast<float>(std::max(1, totalFrames));

    if (stickerId == "builtin:pulse_ring") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        const float outerR = 32.0f + 52.0f * t;
        const int outerAlpha = static_cast<int>(std::lround(235.0f * (1.0f - 0.75f * t)));

        p.setPen(QPen(QColor(56, 189, 248, outerAlpha), 8.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(90.0, 90.0), outerR, outerR);

        p.setPen(Qt::NoPen);
        p.setBrush(QColor(16, 185, 129, 235));
        p.drawEllipse(QPointF(90.0, 90.0),
                      22.0 + 6.0 * std::sin(t * 2.0f * std::numbers::pi_v<float>),
                      22.0 + 6.0 * std::sin(t * 2.0f * std::numbers::pi_v<float>));
        return img;
    }

    if (stickerId == "builtin:progress_ring") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        p.setPen(QPen(QColor(30, 41, 59, 210), 12.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QRectF(26.0, 26.0, 128.0, 128.0));

        const int startDeg16 = static_cast<int>(std::lround((90.0f - t * 360.0f) * 16.0f));
        const int spanDeg16 =
            static_cast<int>(std::lround((-75.0f - 210.0f * std::sin(t * std::numbers::pi_v<float>)) * 16.0f));
        QPen arcPen(QColor(56, 189, 248), 12.0);
        arcPen.setCapStyle(Qt::RoundCap);
        p.setPen(arcPen);
        p.drawArc(QRectF(26.0, 26.0, 128.0, 128.0), startDeg16, spanDeg16);
        return img;
    }

    if (stickerId == "builtin:check_burst") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        const float pop = std::min(1.0f, t * 1.8f);
        const float badgeR = 46.0f * (0.45f + 0.55f * pop);
        p.setPen(QPen(QColor(110, 231, 183, 240), 4.0));
        p.setBrush(QColor(16, 185, 129, 235));
        p.drawEllipse(QPointF(90.0, 90.0), badgeR, badgeR);

        QPainterPath check;
        check.moveTo(68.0, 92.0);
        if (t >= 0.18f) {
            const float u1 = std::min(1.0f, (t - 0.18f) / 0.25f);
            check.lineTo(68.0 + 15.0 * u1, 92.0 + 15.0 * u1);
            if (t >= 0.43f) {
                const float u2 = std::min(1.0f, (t - 0.43f) / 0.32f);
                check.lineTo(83.0 + 31.0 * u2, 107.0 - 33.0 * u2);
            }
            p.strokePath(
                check, QPen(Qt::white, 9.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        }

        if (t > 0.30f) {
            const float rayU = (t - 0.30f) / 0.70f;
            const int rayAlpha = static_cast<int>(std::lround(230.0f * (1.0f - rayU)));
            p.setPen(QPen(QColor(52, 211, 153, rayAlpha), 4.5, Qt::SolidLine, Qt::RoundCap));
            for (int r = 0; r < 8; ++r) {
                const double a = r * (std::numbers::pi / 4.0);
                const double r0 = 54.0 + 16.0 * rayU;
                const double r1 = 64.0 + 26.0 * rayU;
                p.drawLine(QPointF(90.0 + std::cos(a) * r0, 90.0 + std::sin(a) * r0),
                           QPointF(90.0 + std::cos(a) * r1, 90.0 + std::sin(a) * r1));
            }
        }
        return img;
    }

    if (stickerId == "builtin:countdown_321") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        const int digit = (t < (1.0f / 3.0f)) ? 3 : ((t < (2.0f / 3.0f)) ? 2 : 1);
        const float subPhase = std::fmod(t * 3.0f, 1.0f);

        p.setPen(QPen(QColor(37, 42, 54), 6.0));
        p.setBrush(QColor(15, 23, 42, 232));
        p.drawEllipse(QRectF(20.0, 20.0, 140.0, 140.0));

        QPen sweepPen(QColor(59, 130, 246), 6.0);
        sweepPen.setCapStyle(Qt::RoundCap);
        p.setPen(sweepPen);
        p.drawArc(QRectF(20.0, 20.0, 140.0, 140.0),
                  90 * 16,
                  -static_cast<int>(std::lround((1.0f - subPhase) * 360.0f * 16.0f)));

        QFont f(QStringLiteral("Segoe UI"));
        f.setPixelSize(68);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(20.0, 18.0, 140.0, 140.0), Qt::AlignCenter, QString::number(digit));
        return img;
    }

    if (stickerId == "builtin:lower_third_bar") {
        QImage img(360, 92, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(59, 130, 246), 2.5));
        p.setBrush(QColor(18, 22, 34, 235));
        p.drawRoundedRect(QRectF(10.0, 14.0, 340.0, 64.0), 12.0, 12.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(56, 189, 248));
        p.drawRoundedRect(QRectF(22.0, 26.0, 6.0, 40.0), 3.0, 3.0);
        p.setBrush(QColor(241, 245, 249));
        p.drawRoundedRect(QRectF(40.0, 29.0, 168.0, 14.0), 4.0, 4.0);
        p.setBrush(QColor(96, 165, 250, 215));
        p.drawRoundedRect(QRectF(40.0, 51.0, 108.0, 10.0), 3.0, 3.0);
        return img;
    }

    if (stickerId == "builtin:callout_pointer") {
        QImage img(260, 160, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(20, 184, 166));
        p.drawEllipse(QPointF(34.0, 126.0), 10.0, 10.0);
        p.setPen(QPen(QColor(45, 212, 191), 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(34.0, 126.0), 18.0, 18.0);
        QPainterPath line;
        line.moveTo(46.0, 114.0);
        line.lineTo(102.0, 50.0);
        line.lineTo(238.0, 50.0);
        p.strokePath(line, QPen(QColor(45, 212, 191), 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        return img;
    }

    if (stickerId == "builtin:subscribe_badge") {
        QImage img(280, 88, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(252, 165, 165), 2.5));
        p.setBrush(QColor(220, 38, 38));
        p.drawRoundedRect(QRectF(8.0, 10.0, 264.0, 68.0), 34.0, 34.0);
        QPolygonF tri;
        tri << QPointF(48.0, 30.0) << QPointF(74.0, 44.0) << QPointF(48.0, 58.0);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawPolygon(tri);
        QFont f(QStringLiteral("Segoe UI"));
        f.setPixelSize(26);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(86.0, 10.0, 176.0, 68.0), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("SUBSCRIBE"));
        return img;
    }

    if (stickerId == "builtin:like_burst") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(147, 197, 253), 4.0));
        p.setBrush(QColor(29, 78, 216));
        p.drawEllipse(QPointF(90.0, 90.0), 68.0, 68.0);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(58.0, 84.0, 16.0, 40.0), 4.0, 4.0);
        p.drawRoundedRect(QRectF(78.0, 78.0, 46.0, 46.0), 8.0, 8.0);
        p.drawRoundedRect(QRectF(84.0, 54.0, 18.0, 32.0), 7.0, 7.0);
        return img;
    }

    if (stickerId == "builtin:bell_ring") {
        QImage img(180, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(251, 191, 36), 4.0));
        p.setBrush(QColor(30, 41, 59));
        p.drawEllipse(QPointF(90.0, 90.0), 70.0, 70.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(251, 191, 36));
        p.drawRoundedRect(QRectF(58.0, 52.0, 64.0, 56.0), 28.0, 28.0);
        p.drawRoundedRect(QRectF(46.0, 102.0, 88.0, 12.0), 5.0, 5.0);
        p.setBrush(QColor(253, 230, 138));
        p.drawEllipse(QPointF(90.0, 124.0), 10.0, 10.0);
        return img;
    }

    if (stickerId == "builtin:focus_brackets") {
        QImage img(240, 240, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath br;
        br.moveTo(28.0, 76.0); br.lineTo(28.0, 28.0); br.lineTo(76.0, 28.0);
        br.moveTo(164.0, 28.0); br.lineTo(212.0, 28.0); br.lineTo(212.0, 76.0);
        br.moveTo(212.0, 164.0); br.lineTo(212.0, 212.0); br.lineTo(164.0, 212.0);
        br.moveTo(76.0, 212.0); br.lineTo(28.0, 212.0); br.lineTo(28.0, 164.0);
        p.strokePath(br, QPen(QColor(56, 189, 248), 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setPen(QPen(Qt::white, 3.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(104.0, 120.0), QPointF(136.0, 120.0));
        p.drawLine(QPointF(120.0, 104.0), QPointF(120.0, 136.0));
        return img;
    }

    if (stickerId == "builtin:neon_frame") {
        QImage img(280, 180, QImage::Format_RGBA8888_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(168, 85, 247), 6.0));
        p.drawRoundedRect(QRectF(14.0, 14.0, 252.0, 152.0), 16.0, 16.0);
        p.setPen(QPen(QColor(56, 189, 248), 2.5));
        p.drawRoundedRect(QRectF(22.0, 22.0, 236.0, 136.0), 11.0, 11.0);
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

// Animated stickers that move one of the drawings. Every motion ends where it began.
enum class StickerMotion : std::uint8_t { Beat, Float, Burst, Spin, Twinkle, Ring, Blink, Slide, Pop, Dots, Swing, Flicker, Fly, Bounce };

struct MovingSticker {
    std::string_view id;
    std::string_view svg;
    StickerMotion motion;
    int frames;
    double seconds;
};

constexpr MovingSticker kMovingStickers[] = {
    {"builtin:anim_heartbeat", "heart", StickerMotion::Beat, 16, 1.0},
    {"builtin:anim_floating_hearts", "heart", StickerMotion::Float, 24, 2.0},
    {"builtin:anim_balloons", "balloon_bunch", StickerMotion::Swing, 24, 2.4},
    {"builtin:anim_confetti", "confetti_burst", StickerMotion::Burst, 20, 1.6},
    {"builtin:anim_spinning_star", "star_burst", StickerMotion::Spin, 18, 1.8},
    {"builtin:anim_sparkles", "sparkle_trio", StickerMotion::Twinkle, 16, 1.6},
    {"builtin:anim_bell", "bell_ring", StickerMotion::Ring, 20, 1.6},
    {"builtin:anim_live", "live_badge", StickerMotion::Blink, 16, 1.2},
    {"builtin:anim_swipe_up", "swipe_up", StickerMotion::Slide, 16, 1.2},
    {"builtin:anim_subscribe", "subscribe_badge", StickerMotion::Pop, 20, 1.6},
    {"builtin:anim_typing", "typing_dots", StickerMotion::Dots, 18, 1.2},
    {"builtin:anim_sale", "sale_burst", StickerMotion::Swing, 20, 1.6},
    {"builtin:anim_fire", "fire", StickerMotion::Flicker, 12, 0.8},
    {"builtin:anim_rocket", "rocket", StickerMotion::Fly, 16, 1.2},
    {"builtin:anim_sun", "sun", StickerMotion::Spin, 18, 3.0},
    {"builtin:anim_down_arrow", "down_arrow", StickerMotion::Bounce, 16, 1.0},
};

[[nodiscard]] QImage renderMovingSticker(const QImage& drawing, StickerMotion motion, double t) {
    constexpr double kTurn = 2.0 * std::numbers::pi;
    constexpr double kFill = 0.80; // Leaves room to move in
    const QSizeF size = QSizeF(drawing.size());
    QImage img(drawing.size(), QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const auto draw = [&](double dx, double dy, double degrees, double sx, double sy, double opacity,
                          QPointF pivot = {0.5, 0.5}) {
        p.save();
        p.setOpacity(std::clamp(opacity, 0.0, 1.0));
        p.translate(size.width() * (0.5 + dx + (pivot.x() - 0.5) * kFill), size.height() * (0.5 + dy + (pivot.y() - 0.5) * kFill));
        p.rotate(degrees);
        p.scale(sx * kFill, sy * kFill);
        p.drawImage(QPointF(-size.width() * pivot.x(), -size.height() * pivot.y()), drawing);
        p.restore();
    };
    const double wave = std::sin(kTurn * t);
    switch (motion) {
        case StickerMotion::Beat: {
            const double beat = std::exp(-std::pow((t - 0.15) / 0.07, 2.0)) + 0.6 * std::exp(-std::pow((t - 0.42) / 0.08, 2.0));
            draw(0.0, 0.0, 0.0, 1.0 + 0.2 * beat, 1.0 + 0.2 * beat, 1.0);
            break;
        }
        case StickerMotion::Float:
            for (int i = 0; i < 5; ++i) {
                const double u = std::fmod(t + i * 0.2, 1.0);
                const double s = 0.22 + 0.07 * (i % 3);
                draw(-0.3 + 0.15 * i + 0.04 * std::sin(kTurn * (u + i * 0.3)), 0.42 - 0.84 * u, 8.0 * std::sin(kTurn * u), s, s,
                     std::min({1.0, u * 6.0, (1.0 - u) * 3.0}));
            }
            break;
        case StickerMotion::Burst: {
            const double open = 1.0 - std::pow(1.0 - t, 3.0);
            draw(0.0, 0.10 * t * t, 25.0 * t, 0.15 + 1.05 * open, 0.15 + 1.05 * open, (1.0 - t) * 2.5);
            break;
        }
        case StickerMotion::Spin:
            draw(0.0, 0.0, 360.0 * t, 1.0, 1.0, 1.0);
            break;
        case StickerMotion::Twinkle:
            draw(0.0, 0.0, 6.0 * wave, 0.86 + 0.20 * wave, 0.86 + 0.20 * wave, 0.80 + 0.20 * std::cos(kTurn * t));
            break;
        case StickerMotion::Ring:
            draw(0.0, 0.0, 24.0 * std::sin(kTurn * 5.0 * t) * std::max(0.0, 1.0 - 1.6 * t), 1.0, 1.0, 1.0);
            break;
        case StickerMotion::Blink:
            draw(0.0, 0.0, 0.0, 1.0 + 0.05 * wave, 1.0 + 0.05 * wave, 0.72 + 0.28 * std::cos(kTurn * t));
            break;
        case StickerMotion::Slide:
            draw(0.0, -0.07 * std::abs(std::sin(std::numbers::pi * t)), 0.0, 1.0, 1.0, 1.0);
            break;
        case StickerMotion::Pop: {
            const double press = std::exp(-std::pow((t - 0.35) / 0.08, 2.0)) - 0.7 * std::exp(-std::pow((t - 0.52) / 0.09, 2.0));
            draw(0.0, 0.0, 0.0, 1.0 - 0.12 * press, 1.0 - 0.12 * press, 1.0);
            break;
        }
        case StickerMotion::Dots: {
            draw(0.0, 0.0, 0.0, 1.0, 1.0, 1.0);
            const auto spot = [&](double x, double y) {
                return QPointF(size.width() * (0.5 + (x / 220.0 - 0.5) * kFill), size.height() * (0.5 + (y / 130.0 - 0.5) * kFill));
            };
            p.setPen(Qt::NoPen);
            for (int i = 0; i < 3; ++i) { // Lights up one dot after another
                const double glow = std::max(0.0, std::sin(kTurn * (t - i / 6.0)));
                p.setBrush(QColor(37, 99, 235, static_cast<int>(255.0 * glow)));
                p.drawEllipse(spot(72.0 + 38.0 * i, 57.0), 10.5 + 2.0 * glow, 10.5 + 2.0 * glow);
            }
            break;
        }
        case StickerMotion::Swing:
            draw(0.0, 0.03 * std::sin(2.0 * kTurn * t), 7.0 * wave, 1.0, 1.0, 1.0, {0.5, 0.9});
            break;
        case StickerMotion::Flicker:
            draw(0.0, 0.0, 2.5 * wave, 1.0 + 0.05 * std::sin(2.0 * kTurn * t), 1.0 + 0.10 * std::cos(kTurn * t), 1.0, {0.5, 0.95});
            break;
        case StickerMotion::Fly:
            draw(0.04 * wave + 0.015 * std::sin(3.0 * kTurn * t), -0.04 * wave + 0.015 * std::cos(3.0 * kTurn * t), 0.0, 1.0, 1.0, 1.0);
            break;
        case StickerMotion::Bounce:
            draw(0.0, 0.09 - 0.17 * std::abs(std::sin(std::numbers::pi * t)), 0.0, 1.0, 1.0, 1.0);
            break;
    }
    return img;
}

} // namespace

StickerCache::StickerCache(std::size_t maxCacheBytes) : maxBytes_(maxCacheBytes) {}

std::vector<BuiltInStickerInfo> StickerCache::builtInStickers() {
    static const std::vector<BuiltInStickerInfo> kStickers{
        {"builtin:rec_badge", "REC Studio Badge", false, "Social", "record camera live", "rec_badge"},
        {"builtin:star_burst", "Gold Star Burst", false, "Celebration", "rating award", "star_burst"},
        {"builtin:subscribe_badge", "Subscribe Pill", false, "Social", "channel video", "subscribe_badge"},
        {"builtin:like_burst", "Thumbs Up Badge", false, "Social", "like good", "like_burst"},
        {"builtin:bell_ring", "Notification Bell", false, "Social", "alert reminder", "bell_ring"},
        {"builtin:arrow_highlight", "Neon Callout Arrow", false, "Elements", "pointer look", "arrow_highlight"},
        {"builtin:lower_third_bar", "Studio Lower Third", false, "Elements", "name bar", "lower_third_bar"},
        {"builtin:callout_pointer", "Tech Callout Pointer", false, "Elements", "line label", "callout_pointer"},
        {"builtin:focus_brackets", "Viewfinder Brackets", false, "Elements", "camera frame", "focus_brackets"},
        {"builtin:neon_frame", "Cyber Neon Frame", false, "Elements", "border", "neon_frame"},
        {"builtin:follow_button", "Follow Button", false, "Social", "subscribe profile", "follow_button"},
        {"builtin:play_button", "Play Button", false, "Social", "video start", "play_button"},
        {"builtin:share_arrow", "Share Arrow", false, "Social", "send repost", "share_arrow"},
        {"builtin:comment_bubble", "Comment Bubble", false, "Social", "chat message", "comment_bubble"},
        {"builtin:hashtag", "Hashtag", false, "Social", "tag trend", "hashtag"},
        {"builtin:live_badge", "Live Badge", false, "Social", "stream on air", "live_badge"},
        {"builtin:swipe_up", "Swipe Up", false, "Social", "story link", "swipe_up"},
        {"builtin:link_in_bio", "Link in Bio", false, "Social", "profile website", "link_in_bio"},
        {"builtin:like_counter", "1K Likes", false, "Social", "heart count", "like_counter"},
        {"builtin:heart", "Heart", false, "Love", "like red valentine", "heart"},
        {"builtin:heart_pair", "Two Hearts", false, "Love", "valentine couple", "heart_pair"},
        {"builtin:love_letter", "Love Letter", false, "Love", "mail invitation heart", "love_letter"},
        {"builtin:wedding_rings", "Wedding Rings", false, "Love", "marriage engagement gold", "wedding_rings"},
        {"builtin:rose", "Rose", false, "Love", "flower valentine red", "rose"},
        {"builtin:balloon_bunch", "Balloons", false, "Celebration", "birthday party", "balloon_bunch"},
        {"builtin:birthday_cake", "Birthday Cake", false, "Celebration", "candles party food", "birthday_cake"},
        {"builtin:gift_box", "Gift Box", false, "Celebration", "present birthday christmas", "gift_box"},
        {"builtin:party_hat", "Party Hat", false, "Celebration", "birthday", "party_hat"},
        {"builtin:party_popper", "Party Popper", false, "Celebration", "confetti birthday new year", "party_popper"},
        {"builtin:champagne", "Champagne", false, "Celebration", "cheers toast wedding new year", "champagne"},
        {"builtin:crown", "Crown", false, "Celebration", "king queen winner", "crown"},
        {"builtin:trophy", "Trophy", false, "Celebration", "winner award cup sport", "trophy"},
        {"builtin:sale_burst", "Sale Burst", false, "Business", "discount offer shop", "sale_burst"},
        {"builtin:percent_off", "50% Off", false, "Business", "discount sale offer", "percent_off"},
        {"builtin:new_badge", "New Badge", false, "Business", "launch product", "new_badge"},
        {"builtin:shopping_cart", "Shopping Cart", false, "Business", "buy shop store", "shopping_cart"},
        {"builtin:quality_seal", "Quality Seal", false, "Business", "check approved guarantee", "quality_seal"},
        {"builtin:megaphone", "Megaphone", false, "Business", "announcement news", "megaphone"},
        {"builtin:growth_chart", "Growth Chart", false, "Business", "graph sales up", "growth_chart"},
        {"builtin:location_pin", "Location Pin", false, "Business", "map place travel", "location_pin"},
        {"builtin:open_sign", "Open Sign", false, "Business", "shop store", "open_sign"},
        {"builtin:phone_call", "Phone Call", false, "Business", "contact telephone", "phone_call"},
        {"builtin:smile", "Smile", false, "Fun", "face happy", "smile"},
        {"builtin:cool_face", "Cool Face", false, "Fun", "sunglasses", "cool_face"},
        {"builtin:laughing", "Laughing", false, "Fun", "face funny tears", "laughing"},
        {"builtin:fire", "Fire", false, "Fun", "hot flame trend", "fire"},
        {"builtin:lightning", "Lightning", false, "Fun", "bolt energy fast", "lightning"},
        {"builtin:hundred", "100", false, "Fun", "perfect score", "hundred"},
        {"builtin:rocket", "Rocket", false, "Fun", "launch space start", "rocket"},
        {"builtin:sun", "Sun", false, "Fun", "weather summer", "sun"},
        {"builtin:rain_cloud", "Rain Cloud", false, "Fun", "weather", "rain_cloud"},
        {"builtin:flower", "Flower", false, "Fun", "spring pink", "flower"},
        {"builtin:paw_print", "Paw Print", false, "Fun", "pet dog cat", "paw_print"},
        {"builtin:airplane", "Airplane", false, "Fun", "travel flight holiday", "airplane"},
        {"builtin:brush_stroke", "Brush Stroke", false, "Elements", "paint banner background", "brush_stroke"},
        {"builtin:circle_scribble", "Hand-Drawn Circle", false, "Elements", "mark highlight", "circle_scribble"},
        {"builtin:underline_scribble", "Hand-Drawn Underline", false, "Elements", "mark highlight", "underline_scribble"},
        {"builtin:speech_bubble", "Speech Bubble", false, "Elements", "talk comic", "speech_bubble"},
        {"builtin:polaroid_frame", "Polaroid Frame", false, "Elements", "photo border", "polaroid_frame"},
        {"builtin:washi_tape", "Washi Tape", false, "Elements", "scrapbook paper", "washi_tape"},
        {"builtin:quote_marks", "Quote Marks", false, "Elements", "citation", "quote_marks"},
        {"builtin:sparkle_trio", "Sparkles", false, "Elements", "shine star magic", "sparkle_trio"},
        {"builtin:down_arrow", "Down Arrow", false, "Elements", "below pointer", "down_arrow"},
        {"builtin:gold_divider", "Gold Divider", false, "Elements", "line wedding ornament", "gold_divider"},
        {"builtin:pulse_ring", "Animated Pulse Ring", true, "Elements", "tap circle", "pulse_ring"},
        {"builtin:progress_ring", "Animated Progress Ring", true, "Elements", "loading", "progress_ring"},
        {"builtin:check_burst", "Animated Check Burst", true, "Business", "done success", "check_burst"},
        {"builtin:countdown_321", "Countdown 3-2-1", true, "Elements", "timer start", "countdown_321"},
        {"builtin:anim_heartbeat", "Beating Heart", true, "Love", "like valentine", "heart"},
        {"builtin:anim_floating_hearts", "Floating Hearts", true, "Love", "valentine wedding", "heart_pair"},
        {"builtin:anim_balloons", "Floating Balloons", true, "Celebration", "birthday party", "balloon_bunch"},
        {"builtin:anim_confetti", "Confetti Burst", true, "Celebration", "birthday party new year", "confetti_burst"},
        {"builtin:anim_spinning_star", "Spinning Star", true, "Celebration", "award rating", "star_burst"},
        {"builtin:anim_sparkles", "Twinkling Sparkles", true, "Celebration", "shine magic", "sparkle_trio"},
        {"builtin:anim_bell", "Ringing Bell", true, "Social", "notification subscribe", "bell_ring"},
        {"builtin:anim_live", "Blinking Live", true, "Social", "stream on air", "live_badge"},
        {"builtin:anim_swipe_up", "Moving Swipe Up", true, "Social", "story link", "swipe_up"},
        {"builtin:anim_subscribe", "Popping Subscribe", true, "Social", "channel", "subscribe_badge"},
        {"builtin:anim_typing", "Typing Dots", true, "Social", "chat message waiting", "typing_dots"},
        {"builtin:anim_sale", "Swinging Sale", true, "Business", "discount offer", "sale_burst"},
        {"builtin:anim_fire", "Flickering Fire", true, "Fun", "hot flame", "fire"},
        {"builtin:anim_rocket", "Flying Rocket", true, "Fun", "launch space", "rocket"},
        {"builtin:anim_sun", "Turning Sun", true, "Fun", "weather summer", "sun"},
        {"builtin:anim_down_arrow", "Bouncing Arrow", true, "Elements", "look below", "down_arrow"},
    };
    return kStickers;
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

    // 1. Animated built-in procedural stickers / creator elements
    int animFrameCount = 0;
    double animFrameDt = 1.0 / 12.0;
    if (stickerId == "builtin:pulse_ring") {
        animFrameCount = 10;
        animFrameDt = 1.0 / 12.0;
    } else if (stickerId == "builtin:progress_ring") {
        animFrameCount = 16;
        animFrameDt = 1.0 / 16.0;
    } else if (stickerId == "builtin:check_burst") {
        animFrameCount = 14;
        animFrameDt = 1.0 / 14.0;
    } else if (stickerId == "builtin:countdown_321") {
        animFrameCount = 18;
        animFrameDt = 1.0 / 6.0; // 3.0s 3-2-1 countdown!
    }
    if (animFrameCount > 0) {
        double cum = 0.0;
        for (int i = 0; i < animFrameCount; ++i) {
            auto f = qImageToRgbaFrame(renderProceduralBuiltInFrame(stickerId, i, animFrameCount));
            if (f) {
                cum += animFrameDt;
                seq.frames.push_back(std::move(f));
                seq.cumulativeEndSeconds.push_back(cum);
            }
        }
        seq.totalDurationSeconds = cum;
        return seq;
    }

    for (const MovingSticker& moving : kMovingStickers) {
        if (moving.id != stickerId) {
            continue;
        }
        const QImage drawing(fsPathToQString(locateBuiltInStickerSvg(std::string(moving.svg) + ".svg")));
        for (int i = 0; !drawing.isNull() && i < moving.frames; ++i) {
            if (auto f = qImageToRgbaFrame(renderMovingSticker(drawing, moving.motion, static_cast<double>(i) / moving.frames))) {
                seq.frames.push_back(std::move(f));
                seq.cumulativeEndSeconds.push_back(moving.seconds * (i + 1) / moving.frames);
            }
        }
        if (!seq.frames.empty()) {
            seq.totalDurationSeconds = moving.seconds;
            return seq;
        }
    }

    // Resolve SVG path for static built-ins when `filePath` is empty
    std::filesystem::path effectivePath = filePath;
    if (effectivePath.empty() && stickerId.starts_with("builtin:")) {
        const std::string_view bare = std::string_view(stickerId).substr(8);
        effectivePath = locateBuiltInStickerSvg(std::string(bare) + ".svg");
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
