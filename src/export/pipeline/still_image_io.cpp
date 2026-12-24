#include <cutpro/export/pipeline/still_image_io.h>

#include <cutpro/media/decode/video_decoder.h>

#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QImageWriter>
#include <QtGui/QPainter>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cutpro::export_engine {

namespace {

[[nodiscard]] QString toQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()), static_cast<qsizetype>(u8.size()));
}

// For the formats Qt has no reader for, such as WebP and TIFF
[[nodiscard]] core::Result<ai::Picture> readWithFfmpeg(const std::filesystem::path& path) {
    media::VideoDecoderOptions options;
    options.hwMode = media::HwAccelMode::ForceSoftware;
    auto decoder = media::VideoDecoder::open(path, options);
    if (!decoder) return core::Err(decoder.error().code, decoder.error().message);
    const auto decoded = (*decoder)->decodeFrameAt(core::RationalTime{0, core::Rational{1, 1}});
    if (!decoded) return core::Err(decoded.error().code, decoded.error().message);
    const media::VideoFrame& f = **decoded;
    if (f.format != media::VideoPixelFormat::NV12) return core::Err(core::ErrorCode::DecodeError, "The picture has an unusual pixel format");
    const bool full = f.colorSpace.range == core::ColorRange::Full;
    const double kr = f.colorSpace.matrix == core::MatrixCoefficients::BT601 ? 0.299 : f.colorSpace.matrix == core::MatrixCoefficients::BT2020NCL ? 0.2627 : 0.2126;
    const double kb = f.colorSpace.matrix == core::MatrixCoefficients::BT601 ? 0.114 : f.colorSpace.matrix == core::MatrixCoefficients::BT2020NCL ? 0.0593 : 0.0722;
    ai::Picture out(f.width, f.height);
    if (const auto ok = ai::checkPicture(out); !ok) return core::Err(ok.error().code, ok.error().message);
    const auto byte = [](double v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0, 255.0) + 0.5); };
    for (std::uint32_t y = 0; y < f.height; ++y) {
        const std::uint8_t* luma = &f.planeY[static_cast<std::size_t>(y) * f.strideY];
        const std::uint8_t* chroma = &f.planeUV[static_cast<std::size_t>(y / 2) * f.strideUV];
        std::uint8_t* d = out.row(y);
        for (std::uint32_t x = 0; x < f.width; ++x, d += 4) {
            const double l = full ? luma[x] : (luma[x] - 16.0) * 255.0 / 219.0;
            const double scale = full ? 1.0 : 255.0 / 224.0;
            const double cb = (chroma[x / 2 * 2] - 128.0) * scale;
            const double cr = (chroma[x / 2 * 2 + 1] - 128.0) * scale;
            const double r = l + 2.0 * (1.0 - kr) * cr;
            const double b = l + 2.0 * (1.0 - kb) * cb;
            d[0] = byte(r);
            d[1] = byte((l - kr * r - kb * b) / (1.0 - kr - kb));
            d[2] = byte(b);
            if (!f.planeA.empty()) d[3] = f.planeA[static_cast<std::size_t>(y) * f.width + x];
        }
    }
    return out;
}

} // namespace

core::Result<ai::Picture> readStillImage(const std::filesystem::path& path) {
    QImageReader reader(toQString(path));
    reader.setAutoTransform(true);
    reader.setDecideFormatFromContent(true);
    reader.setAllocationLimit(1024); // MiB; the picture is checked right after
    const QSize size = reader.size();
    if (size.isValid()) {
        const double pixels = static_cast<double>(size.width()) * size.height();
        const double shrink = std::sqrt(static_cast<double>(ai::Picture::kMaxPixels) / std::max(1.0, pixels));
        if (shrink < 1.0) {
            reader.setScaledSize(QSize(std::max(1, static_cast<int>(size.width() * shrink)), std::max(1, static_cast<int>(size.height() * shrink))));
        }
    }
    QImage image = reader.read();
    if (image.isNull()) {
        if (auto other = readWithFfmpeg(path)) return other;
        return core::Err(core::ErrorCode::DecodeError, "The picture cannot be read: " + reader.errorString().toStdString());
    }
    image.convertTo(QImage::Format_RGBA8888);
    ai::Picture out(static_cast<std::uint32_t>(image.width()), static_cast<std::uint32_t>(image.height()));
    for (int y = 0; y < image.height(); ++y) {
        std::memcpy(out.row(static_cast<std::uint32_t>(y)), image.constScanLine(y), static_cast<std::size_t>(image.width()) * 4U);
    }
    if (const auto ok = ai::checkPicture(out); !ok) return core::Err(ok.error().code, ok.error().message);
    return out;
}

core::Result<void> writeStillImage(const ai::Picture& picture, const std::filesystem::path& path, const StillSaveOptions& options) {
    if (const auto ok = ai::checkPicture(picture); !ok) return ok;
    const QString name = toQString(path);
    const QString extension = name.section(QLatin1Char('.'), -1).toLower();
    const bool jpeg = extension == QLatin1String("jpg") || extension == QLatin1String("jpeg");
    if (!jpeg && extension != QLatin1String("png")) {
        return core::Err(core::ErrorCode::InvalidArgument, "Pictures are saved as .png or .jpg");
    }
    std::error_code ec;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
    const bool clear = picture.hasTransparency();
    const QImage view(picture.rgba.data(), static_cast<int>(picture.width), static_cast<int>(picture.height),
                      static_cast<qsizetype>(picture.width) * 4, QImage::Format_RGBA8888);
    QImage image = view;
    if (jpeg && clear) {
        image = QImage(view.size(), QImage::Format_RGB888);
        image.fill(Qt::white);
        QPainter(&image).drawImage(0, 0, view);
    } else if (!clear) {
        image = view.convertedTo(QImage::Format_RGB888);
    }
    QSaveFile file(name);
    if (!file.open(QIODevice::WriteOnly)) {
        return core::Err(core::ErrorCode::IoError, "The picture cannot be saved: " + file.errorString().toStdString());
    }
    QImageWriter writer(&file, jpeg ? "jpg" : "png");
    if (jpeg) {
        writer.setQuality(std::clamp(options.jpegQuality, 1, 100));
    } else if (options.fast) {
        writer.setCompression(10); // Of 100
    }
    if (!writer.write(image)) {
        return core::Err(core::ErrorCode::IoError, "The picture cannot be saved: " + writer.errorString().toStdString());
    }
    if (!file.commit()) {
        return core::Err(core::ErrorCode::IoError, "The picture cannot be saved: " + file.errorString().toStdString());
    }
    return core::Result<void>::ok();
}

} // namespace cutpro::export_engine
