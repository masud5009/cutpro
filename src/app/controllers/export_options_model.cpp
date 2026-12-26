#include "controllers/export_options_model.h"

#include <QMetaObject>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace cutpro::app {

using export_engine::ExportContainer;
using export_engine::ExportOptions;
using export_engine::RateMode;
using export_engine::VideoCodecPreference;

namespace {

template <typename T>
struct Named {
    T value;
    const char* name;
    const char* label;
};

constexpr std::array kContainers{Named<ExportContainer>{ExportContainer::Mp4, "mp4", "MP4"}, Named<ExportContainer>{ExportContainer::Mov, "mov", "MOV"},
                                 Named<ExportContainer>{ExportContainer::M4a, "m4a", "M4A (sound)"},
                                 Named<ExportContainer>{ExportContainer::Wav, "wav", "WAV (sound)"}};
constexpr std::array kCodecs{Named<VideoCodecPreference>{VideoCodecPreference::H264, "h264", "H.264"},
                             Named<VideoCodecPreference>{VideoCodecPreference::Hevc, "hevc", "H.265"},
                             Named<VideoCodecPreference>{VideoCodecPreference::Av1, "av1", "AV1"},
                             Named<VideoCodecPreference>{VideoCodecPreference::ProRes, "prores", "ProRes"},
                             Named<VideoCodecPreference>{VideoCodecPreference::None, "none", ""}};
constexpr std::array kRateModes{Named<RateMode>{RateMode::Quality, "quality", ""}, Named<RateMode>{RateMode::Bitrate, "bitrate", ""},
                                Named<RateMode>{RateMode::FileSize, "size", ""}};

template <typename List, typename T>
[[nodiscard]] QString nameOf(const List& list, T value, bool label = false) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const auto& n) { return n.value == value; });
    return it == list.end() ? QString() : QString::fromLatin1(label ? it->label : it->name);
}

// Unknown names keep what was there
template <typename List, typename T>
[[nodiscard]] T valueOf(const List& list, const QString& name, T otherwise) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const auto& n) { return name == QLatin1String(n.name); });
    return it == list.end() ? otherwise : it->value;
}

[[nodiscard]] QVariantMap choice(const QString& value, const QString& label, bool available = true, const QString& why = {}) {
    return {{QStringLiteral("value"), value},
            {QStringLiteral("label"), available ? label : label + QStringLiteral(" - ") + why},
            {QStringLiteral("available"), available}};
}

[[nodiscard]] QString sideLabel(std::uint32_t side) {
    switch (side) {
        case 1440: return QStringLiteral("2K (1440p)");
        case 2160: return QStringLiteral("4K (2160p)");
        default: return QStringLiteral("%1p").arg(side);
    }
}

} // namespace

QString fileSizeText(std::uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / 1e6;
    if (mb >= 1000.0) return QStringLiteral("%1 GB").arg(mb / 1000.0, 0, 'f', 1);
    if (mb >= 10.0) return QStringLiteral("%1 MB").arg(std::lround(mb));
    return QStringLiteral("%1 MB").arg(std::max(0.1, mb), 0, 'f', 1);
}

QString durationText(double seconds) {
    const auto total = static_cast<long long>(std::llround(std::max(0.0, seconds)));
    const QString rest = QStringLiteral("%1").arg(total % 60, 2, 10, QLatin1Char('0'));
    if (total < 3600) return QStringLiteral("%1:%2").arg(total / 60).arg(rest);
    return QStringLiteral("%1:%2:%3").arg(total / 3600).arg(total / 60 % 60, 2, 10, QLatin1Char('0')).arg(rest);
}

QString frameRateText(const core::Rational& rate) {
    return QString::number(std::round(rate.toDouble() * 1000.0) / 1000.0, 'g', 6);
}

ExportOptionsModel::ExportOptionsModel(QString sourceWord, bool sourceIsFile, QObject* parent)
    : QObject(parent), sourceWord_(std::move(sourceWord)), sourceIsFile_(sourceIsFile) {
    refresh();
}

ExportOptionsModel::~ExportOptionsModel() {
    shutdown();
}

void ExportOptionsModel::shutdown() {
    active_ = false;
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
}

void ExportOptionsModel::setOptions(const ExportOptions& options) {
    apply(options);
}

void ExportOptionsModel::setSource(const export_engine::ExportSource& source) {
    source_ = source;
    refresh();
    Q_EMIT changed();
}

void ExportOptionsModel::setActive(bool active) {
    active_ = active;
    if (active_) {
        checkSupport();
    } else if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void ExportOptionsModel::apply(ExportOptions next) {
    next = export_engine::normalized(next);
    if (next == options_) return;
    options_ = next;
    refresh();
    Q_EMIT changed();
}

QString ExportOptionsModel::container() const { return nameOf(kContainers, options_.container); }
QString ExportOptionsModel::codec() const { return nameOf(kCodecs, options_.videoCodec); }
QString ExportOptionsModel::rateMode() const { return nameOf(kRateModes, options_.rateMode); }

void ExportOptionsModel::setContainer(const QString& value) {
    ExportOptions o = options_;
    o.container = valueOf(kContainers, value, o.container);
    apply(o);
}

void ExportOptionsModel::setCodec(const QString& value) {
    ExportOptions o = options_;
    o.videoCodec = valueOf(kCodecs, value, o.videoCodec);
    apply(o);
}

void ExportOptionsModel::setResolution(const QString& value) {
    bool ok = false;
    const uint side = value.toUInt(&ok);
    if (!ok) return;
    ExportOptions o = options_;
    o.shortSide = side;
    apply(o);
}

QString ExportOptionsModel::frameRate() const {
    return options_.frameRate.num == 0 ? QStringLiteral("0") : QStringLiteral("%1/%2").arg(options_.frameRate.num).arg(options_.frameRate.den);
}

void ExportOptionsModel::setFrameRate(const QString& value) {
    ExportOptions o = options_;
    if (value == QLatin1String("0")) {
        o.frameRate = {0, 1};
    } else {
        const auto it = std::find_if(export_engine::kFrameRates.begin(), export_engine::kFrameRates.end(),
                                     [&](const core::Rational& r) { return value == QStringLiteral("%1/%2").arg(r.num).arg(r.den); });
        if (it == export_engine::kFrameRates.end()) return;
        o.frameRate = *it;
    }
    apply(o);
}

void ExportOptionsModel::setRateMode(const QString& value) {
    ExportOptions o = options_;
    o.rateMode = valueOf(kRateModes, value, o.rateMode);
    if (o.rateMode == RateMode::Bitrate && options_.rateMode == RateMode::Quality) { // Starts from what the quality gave
        if (const auto s = export_engine::resolveExport(options_, source_); s && s->hasVideo()) {
            o.bitrateMbps = std::round(static_cast<double>(s->videoBitrateBps) / 1e5) / 10.0;
        }
    }
    apply(o);
}

void ExportOptionsModel::setQuality(int value) {
    ExportOptions o = options_;
    o.quality = value;
    apply(o);
}

void ExportOptionsModel::setBitrateMbps(double value) {
    ExportOptions o = options_;
    o.bitrateMbps = value;
    apply(o);
}

void ExportOptionsModel::setFileMegabytes(double value) {
    ExportOptions o = options_;
    o.fileMegabytes = value;
    apply(o);
}

void ExportOptionsModel::setAudioKbps(const QString& value) {
    bool ok = false;
    const uint kbps = value.toUInt(&ok);
    if (!ok) return;
    ExportOptions o = options_;
    o.audioKbps = kbps;
    apply(o);
}

void ExportOptionsModel::setIncludeAudio(bool on) {
    ExportOptions o = options_;
    o.includeAudio = on;
    apply(o);
}

bool ExportOptionsModel::ratePicked() const noexcept {
    return hasPicture() && options_.videoCodec != VideoCodecPreference::ProRes;
}

bool ExportOptionsModel::compressedSound() const noexcept {
    return options_.container != ExportContainer::Wav && options_.videoCodec != VideoCodecPreference::ProRes && options_.includeAudio;
}

QString ExportOptionsModel::qualityText() const {
    if (options_.videoCodec == VideoCodecPreference::ProRes) {
        return options_.quality < 40 ? QStringLiteral("422 LT") : (options_.quality < 80 ? QStringLiteral("422") : QStringLiteral("422 HQ"));
    }
    if (options_.quality < 30) return QStringLiteral("Small file");
    if (options_.quality < 55) return QStringLiteral("Good");
    return options_.quality < 80 ? QStringLiteral("High") : QStringLiteral("Best");
}

QString ExportOptionsModel::summary() const {
    const auto s = export_engine::resolveExport(options_, source_);
    if (!s) return {};
    QStringList parts;
    if (s->hasVideo()) {
        parts << QStringLiteral("%1 x %2").arg(s->width).arg(s->height) << QStringLiteral("%1 fps").arg(frameRateText(s->frameRate))
              << nameOf(kCodecs, s->videoCodec, true) << QStringLiteral("%1 Mbps").arg(static_cast<double>(s->videoBitrateBps) / 1e6, 0, 'f', 1);
    }
    if (!s->hasAudio()) {
        parts << QStringLiteral("no sound");
    } else if (s->audioCodec == export_engine::AudioCodecPreference::PcmS16Le) {
        parts << QStringLiteral("uncompressed sound");
    } else {
        parts << QStringLiteral("AAC %1 kbps").arg(s->audioBitrateBps / 1000);
    }
    return parts.join(QStringLiteral("  /  "));
}

QString ExportOptionsModel::sizeText() const {
    const auto s = export_engine::resolveExport(options_, source_);
    if (!s || source_.seconds <= 0.0) return {};
    return QStringLiteral("About %1 for %2").arg(fileSizeText(export_engine::estimatedBytes(s.value(), source_.seconds)), durationText(source_.seconds));
}

export_engine::UnsupportedEncoderAdvice ExportOptionsModel::currentEncoderAdvice() const {
    const auto s = export_engine::resolveExport(options_, source_);
    if (!s || !s->hasVideo()) {
        return {};
    }
    const auto encoder = export_engine::knownEncoder({s->videoCodec, {s->width, s->height}, s->frameRate});
    if (!encoder.has_value() || !encoder->empty()) {
        return {};
    }
    std::vector<VideoCodecPreference> availableAlts;
    for (const VideoCodecPreference cand : {VideoCodecPreference::H264,
                                            VideoCodecPreference::Hevc,
                                            VideoCodecPreference::ProRes,
                                            VideoCodecPreference::Av1}) {
        if (cand == s->videoCodec) {
            continue;
        }
        const auto altKnown = export_engine::knownEncoder({cand, {s->width, s->height}, s->frameRate});
        if (altKnown.has_value() && !altKnown->empty()) {
            availableAlts.push_back(cand);
        }
    }
    return export_engine::adviseUnsupportedEncoder(
        s->videoCodec, s->container, {s->width, s->height}, s->frameRate, availableAlts);
}

QString ExportOptionsModel::problem() const {
    const auto s = export_engine::resolveExport(options_, source_);
    if (!s) return QString::fromStdString(s.error().message);
    const auto advice = currentEncoderAdvice();
    return QString::fromStdString(advice.message);
}

QString ExportOptionsModel::suggestedCodec() const {
    const auto advice = currentEncoderAdvice();
    return advice.suggestedCodec.has_value() ? nameOf(kCodecs, *advice.suggestedCodec) : QString();
}

QString ExportOptionsModel::suggestedCodecLabel() const {
    const auto advice = currentEncoderAdvice();
    if (!advice.suggestedCodec.has_value()) {
        return {};
    }
    QString label = nameOf(kCodecs, *advice.suggestedCodec, true);
    if (advice.suggestedContainer.has_value() && *advice.suggestedContainer != options_.container) {
        label += QStringLiteral(" (") + nameOf(kContainers, *advice.suggestedContainer, true) +
                 QStringLiteral(")");
    }
    return label;
}

void ExportOptionsModel::useSuggestedCodec() {
    const auto advice = currentEncoderAdvice();
    if (!advice.suggestedCodec.has_value()) {
        return;
    }
    ExportOptions next = options_;
    if (advice.suggestedContainer.has_value()) {
        next.container = *advice.suggestedContainer;
    }
    next.videoCodec = *advice.suggestedCodec;
    apply(std::move(next));
}

QString ExportOptionsModel::note() const {
    // A project can hold media with more pixels and pictures than it shows; a file has what it has
    if (!sourceIsFile_ || !hasPicture() || source_.seconds <= 0.0) return {};
    if (options_.shortSide > std::min(source_.width, source_.height)) {
        return QStringLiteral("Larger than the original: the picture does not get sharper.");
    }
    if (options_.frameRate.num > 0 && options_.frameRate.toDouble() > source_.frameRate.toDouble() * 1.02) {
        return QStringLiteral("More pictures per second than the original: they repeat, so motion does not get smoother.");
    }
    return {};
}

QVariantList ExportOptionsModel::containers() const {
    QVariantList list;
    for (const auto& c : kContainers) list.push_back(choice(QString::fromLatin1(c.name), QString::fromLatin1(c.label)));
    return list;
}

// Rebuilds the lists and the questions behind them.
void ExportOptionsModel::refresh() {
    questions_.clear();
    const core::Rational rate = options_.frameRate.num > 0 ? options_.frameRate : export_engine::usualFrameRate(source_.frameRate);
    const auto available = [&](VideoCodecPreference codec, std::uint32_t side) {
        const export_engine::EncoderQuestion q{codec, export_engine::scaledSize(source_.width, source_.height, side), rate};
        questions_.push_back(q);
        const auto known = export_engine::knownEncoder(q);
        return !known.has_value() || !known->empty(); // Nothing is ruled out before it was tried
    };
    QVariantList codecs;
    QVariantList sizes;
    if (hasPicture()) {
        (void)available(options_.videoCodec, options_.shortSide);
        for (const VideoCodecPreference codec : export_engine::codecsOf(options_.container)) {
            codecs.push_back(choice(nameOf(kCodecs, codec), nameOf(kCodecs, codec, true), available(codec, options_.shortSide),
                                      QStringLiteral("not on this computer")));
        }
        // Also probe ProRes (MOV) so we can suggest it when MP4 codecs are unavailable.
        const auto currentKnown = export_engine::knownEncoder(
            {options_.videoCodec, export_engine::scaledSize(source_.width, source_.height, options_.shortSide), rate});
        if (currentKnown.has_value() && currentKnown->empty() &&
            options_.videoCodec != VideoCodecPreference::ProRes) {
            (void)available(VideoCodecPreference::ProRes, options_.shortSide);
        }
        const QString why = QStringLiteral("not with ") + nameOf(kCodecs, options_.videoCodec, true);
        sizes.push_back(choice(QStringLiteral("0"), sourceWord_, available(options_.videoCodec, 0), why));
        for (const std::uint32_t side : export_engine::kShortSides) {
            sizes.push_back(choice(QString::number(side), sideLabel(side), available(options_.videoCodec, side), why));
        }
    }
    QVariantList rates;
    rates.push_back(choice(QStringLiteral("0"), sourceWord_));
    for (const core::Rational& r : export_engine::kFrameRates) {
        rates.push_back(choice(QStringLiteral("%1/%2").arg(r.num).arg(r.den), QString::number(std::round(r.toDouble() * 100.0) / 100.0)));
    }
    if (codecs != codecs_ || sizes != resolutions_ || rates != frameRates_) {
        codecs_ = std::move(codecs);
        resolutions_ = std::move(sizes);
        frameRates_ = std::move(rates);
        Q_EMIT choicesChanged();
    }
    checkSupport();
}

void ExportOptionsModel::checkSupport() {
    if (!active_ || checking_) return;
    std::vector<export_engine::EncoderQuestion> open;
    std::copy_if(questions_.begin(), questions_.end(), std::back_inserter(open),
                 [](const export_engine::EncoderQuestion& q) { return !export_engine::knownEncoder(q).has_value(); });
    if (open.empty()) return;
    checking_ = true;
    Q_EMIT choicesChanged();
    if (worker_.joinable()) worker_.join(); // Has finished: `checking_` was false
    worker_ = std::jthread([this, open = std::move(open)](std::stop_token stop) {
        for (const auto& question : open) {
            if (stop.stop_requested()) break;
            (void)export_engine::findEncoder(question);
        }
        QMetaObject::invokeMethod(this, [this] {
            checking_ = false;
            Q_EMIT choicesChanged();
            refresh(); // Starts again if the choices moved on in the meantime
            Q_EMIT changed();
        }, Qt::QueuedConnection);
    });
}

} // namespace cutpro::app
