#include "controllers/export_controller.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path toFsPath(const QString& s) {
    const QByteArray u8 = s.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString fromFsPath(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] QString fromStdString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] QString phaseToLabel(export_engine::ExportPhase phase) {
    switch (phase) {
        case export_engine::ExportPhase::Initializing:
            return QStringLiteral("Initializing...");
        case export_engine::ExportPhase::Encoding:
            return QStringLiteral("Rendering & Encoding...");
        case export_engine::ExportPhase::Finalizing:
            return QStringLiteral("Finalizing container...");
        case export_engine::ExportPhase::Completed:
            return QStringLiteral("Completed");
        case export_engine::ExportPhase::Cancelled:
            return QStringLiteral("Cancelled");
        case export_engine::ExportPhase::Failed:
        default:
            return QStringLiteral("Failed");
    }
}

} // namespace

ExportController::ExportController(ProjectController& projectController,
                                   PlaybackController& playbackController,
                                   QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      session_(std::make_unique<export_engine::ExportSession>()),
      selectedPresetId_(QStringLiteral("mp4_1080p")),
      phaseText_(QStringLiteral("Idle")),
      statusText_(QStringLiteral("Ready to export")) {
    refreshDefaultOutputPath();
}

ExportController::~ExportController() {
    shutdown();
}

void ExportController::shutdown() {
    if (session_) {
        session_->cancel();
        session_->wait();
    }
}

QVariantList ExportController::presets() const {
    QVariantList out;
    for (const auto& p : presetRegistry_.presets()) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), fromStdString(p.id));
        item.insert(QStringLiteral("name"), fromStdString(p.name));
        item.insert(QStringLiteral("description"), fromStdString(p.description));
        item.insert(QStringLiteral("extension"), fromStdString(p.recommendedExtension));
        out.push_back(std::move(item));
    }
    return out;
}

void ExportController::setSelectedPresetId(const QString& presetId) {
    if (selectedPresetId_ == presetId || presetId.trimmed().isEmpty()) {
        return;
    }
    if (!presetRegistry_.findPreset(presetId.toUtf8().toStdString()).has_value()) {
        return;
    }
    selectedPresetId_ = presetId;
    syncOutputExtensionWithPreset();
    Q_EMIT presetChanged();
}

QString ExportController::selectedPresetDescription() const {
    const auto opt = presetRegistry_.findPreset(selectedPresetId_.toUtf8().toStdString());
    return opt.has_value() ? fromStdString(opt->description) : QString();
}

QString ExportController::recommendedExtension() const {
    const auto opt = presetRegistry_.findPreset(selectedPresetId_.toUtf8().toStdString());
    return opt.has_value() ? fromStdString(opt->recommendedExtension) : QStringLiteral(".mp4");
}

void ExportController::setOutputFilePath(const QString& path) {
    if (outputFilePath_ == path) {
        return;
    }
    outputFilePath_ = path;
    Q_EMIT outputFilePathChanged();
}

void ExportController::setOutputFileUrl(const QUrl& fileUrl) {
    QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (local.isEmpty()) {
        return;
    }
    const QString ext = recommendedExtension();
    if (!ext.isEmpty() && !local.endsWith(ext, Qt::CaseInsensitive)) {
        local += ext;
    }
    setOutputFilePath(QDir::toNativeSeparators(local));
}

void ExportController::refreshDefaultOutputPath() {
    QString baseDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (baseDir.isEmpty()) {
        baseDir = QDir::tempPath();
    }
    QString cleanTitle = projectController_.projectName().trimmed();
    cleanTitle.replace(QLatin1Char(' '), QLatin1Char('_'));
    if (cleanTitle.isEmpty()) {
        cleanTitle = QStringLiteral("CutPro_Export");
    }
    const QString fullPath =
        QDir(baseDir).filePath(cleanTitle + QStringLiteral("_export") + recommendedExtension());
    setOutputFilePath(QDir::toNativeSeparators(fullPath));
}

void ExportController::syncOutputExtensionWithPreset() {
    if (outputFilePath_.trimmed().isEmpty()) {
        refreshDefaultOutputPath();
        return;
    }
    const QFileInfo fi(outputFilePath_);
    const QString newPath =
        QDir(fi.absolutePath()).filePath(fi.completeBaseName() + recommendedExtension());
    setOutputFilePath(QDir::toNativeSeparators(newPath));
}

void ExportController::setUseCustomRange(bool enabled) {
    if (useCustomRange_ == enabled) {
        return;
    }
    useCustomRange_ = enabled;
    if (useCustomRange_) {
        if (const auto snap = projectController_.snapshotPublisher().acquire()) {
            const double totalSec = snap->totalDuration().toSecondsDouble();
            if (totalSec > 0.0) {
                rangeInSeconds_ = 0.0;
                rangeOutSeconds_ = totalSec;
            }
        }
    }
    Q_EMIT rangeChanged();
}

void ExportController::setRangeInSeconds(double sec) {
    const double clamped = std::max(0.0, sec);
    if (std::abs(rangeInSeconds_ - clamped) < 1e-6) {
        return;
    }
    rangeInSeconds_ = clamped;
    if (rangeOutSeconds_ <= rangeInSeconds_) {
        rangeOutSeconds_ = rangeInSeconds_ + 0.1;
    }
    Q_EMIT rangeChanged();
}

void ExportController::setRangeOutSeconds(double sec) {
    const double clamped = std::max(rangeInSeconds_ + 0.04, sec);
    if (std::abs(rangeOutSeconds_ - clamped) < 1e-6) {
        return;
    }
    rangeOutSeconds_ = clamped;
    Q_EMIT rangeChanged();
}

bool ExportController::startExport() {
    if (isExporting_ || (session_ && session_->isRunning())) {
        return false;
    }

    if (outputFilePath_.trimmed().isEmpty()) {
        statusText_ = QStringLiteral("Please choose an output file path.");
        lastExportSucceeded_ = false;
        Q_EMIT exportStateChanged();
        return false;
    }

    const auto snapshot = projectController_.snapshotPublisher().acquire();
    if (!snapshot || snapshot->totalDuration().value() <= 0) {
        statusText_ = QStringLiteral("Timeline is empty — add at least one clip before exporting.");
        lastExportSucceeded_ = false;
        Q_EMIT exportStateChanged();
        return false;
    }

    const std::filesystem::path targetPath = toFsPath(outputFilePath_);
    auto optSettings = presetRegistry_.makeSettingsFromPreset(
        selectedPresetId_.toUtf8().toStdString(), targetPath);
    if (!optSettings.has_value()) {
        statusText_ = QStringLiteral("Invalid export preset selected.");
        lastExportSucceeded_ = false;
        Q_EMIT exportStateChanged();
        return false;
    }

    export_engine::ExportSettings settings = std::move(*optSettings);
    if (useCustomRange_ && rangeOutSeconds_ > rangeInSeconds_) {
        const core::Rational fps = snapshot->frameRate();
        const auto inFrames =
            static_cast<std::int64_t>(std::llround(rangeInSeconds_ * fps.toDouble()));
        const auto outFrames =
            static_cast<std::int64_t>(std::llround(rangeOutSeconds_ * fps.toDouble()));
        const auto inTime = core::RationalTime::fromFrames(inFrames, fps);
        const auto outTime = core::RationalTime::fromFrames(outFrames, fps);
        if (auto rangeRes = core::TimeRange::fromStartEnd(inTime, outTime); rangeRes.hasValue()) {
            settings.exportRange = rangeRes.value();
        }
    }

    // Pause interactive preview so full GPU/CPU headroom goes to export
    playbackController_.pause();

    isExporting_ = true;
    lastExportSucceeded_ = false;
    progress_ = 0.0;
    phaseText_ = QStringLiteral("Starting export...");
    statusText_ = QStringLiteral("Exporting to %1").arg(outputFilePath_);
    Q_EMIT exportStateChanged();
    Q_EMIT exportProgressChanged();

    QPointer<ExportController> self(this);

    const bool started = session_->startAsync(
        snapshot,
        std::move(settings),
        [self](const export_engine::ExportProgress& prog) {
            if (!self) {
                return;
            }
            const double p = std::clamp(prog.progress01, 0.0, 1.0);
            const QString label =
                (prog.totalFrames > 0 && prog.phase == export_engine::ExportPhase::Encoding)
                    ? QStringLiteral("Encoding frame %1 / %2")
                          .arg(prog.currentFrame)
                          .arg(prog.totalFrames)
                    : phaseToLabel(prog.phase);

            QMetaObject::invokeMethod(
                self,
                [self, p, label]() {
                    if (!self) {
                        return;
                    }
                    self->progress_ = p;
                    self->phaseText_ = label;
                    Q_EMIT self->exportProgressChanged();
                },
                Qt::QueuedConnection);
        },
        [self](core::Result<export_engine::ExportResult> result) {
            if (!self) {
                return;
            }
            const bool ok = result.hasValue();
            const QString outPath = ok ? fromFsPath(result.value().outputPath) : QString();
            const QString msg = ok
                ? QStringLiteral("Export complete (%1 frames, %2)")
                      .arg(result.value().encodedVideoFrames)
                      .arg(fromStdString(result.value().videoEncoderName.empty()
                                             ? result.value().audioEncoderName
                                             : result.value().videoEncoderName))
                : fromStdString(result.error().message);

            QMetaObject::invokeMethod(
                self,
                [self, ok, outPath, msg]() {
                    if (!self) {
                        return;
                    }
                    self->isExporting_ = false;
                    self->lastExportSucceeded_ = ok;
                    self->progress_ = ok ? 1.0 : self->progress_;
                    self->phaseText_ = ok ? QStringLiteral("Completed") : QStringLiteral("Stopped");
                    self->statusText_ = msg;
                    self->projectController_.setStatusMessage(msg);
                    Q_EMIT self->exportProgressChanged();
                    Q_EMIT self->exportStateChanged();
                    Q_EMIT self->exportFinished(ok, outPath, msg);
                },
                Qt::QueuedConnection);
        });

    if (!started) {
        isExporting_ = false;
        statusText_ = QStringLiteral("Failed to launch export worker.");
        Q_EMIT exportStateChanged();
        return false;
    }

    return true;
}

void ExportController::cancelExport() {
    if (session_ && session_->isRunning()) {
        phaseText_ = QStringLiteral("Cancelling...");
        Q_EMIT exportProgressChanged();
        session_->cancel();
    }
}

} // namespace cutpro::app
