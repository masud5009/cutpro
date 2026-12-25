#include "controllers/export_controller.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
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
            return QStringLiteral("Starting...");
        case export_engine::ExportPhase::Encoding:
            return QStringLiteral("Exporting...");
        case export_engine::ExportPhase::Finalizing:
            return QStringLiteral("Finishing the file...");
        case export_engine::ExportPhase::Completed:
            return QStringLiteral("Completed");
        case export_engine::ExportPhase::Cancelled:
            return QStringLiteral("Cancelled");
        case export_engine::ExportPhase::Failed:
        default:
            return QStringLiteral("Failed");
    }
}

// Without the characters that file names cannot have
[[nodiscard]] QString fileNameOf(const QString& title, const QString& fallback) {
    QString name = title.trimmed();
    static const QRegularExpression kNotAllowed(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    name.remove(kNotAllowed);
    name.replace(QLatin1Char(' '), QLatin1Char('_'));
    while (name.endsWith(QLatin1Char('.'))) name.chop(1);
    return name.isEmpty() ? fallback : name.left(120);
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
    options_.setOptions(presetRegistry_.findPreset("mp4_1080p")->options);
    connect(&options_, &ExportOptionsModel::changed, this, [this] {
        syncOutputExtension();
        Q_EMIT presetChanged();
    });
    connect(&projectController_, &ProjectController::snapshotPublished, this, [this] {
        if (windowOpen_ && !isExporting_) updateSource();
    });
    connect(this, &ExportController::rangeChanged, this, [this] {
        if (windowOpen_) updateSource();
    });
    refreshDefaultOutputPath();
}

ExportController::~ExportController() {
    shutdown();
}

void ExportController::openWindow() {
    windowOpen_ = true;
    if (!isExporting_) {
        progress_ = 0.0;
        phaseText_.clear();
        remainingText_.clear();
        statusText_.clear();
        finishedFile_.clear();
        lastExportSucceeded_ = false;
        refreshDefaultOutputPath();
        Q_EMIT exportProgressChanged();
        Q_EMIT exportStateChanged();
        updateSource();
    }
    options_.setActive(!isExporting_);
}

void ExportController::closeWindow() {
    windowOpen_ = false;
    options_.setActive(false);
}

double ExportController::exportSeconds(const core::SequenceSnapshot& snapshot) const {
    const double all = snapshot.totalDuration().toSecondsDouble();
    if (!useCustomRange_ || rangeOutSeconds_ <= rangeInSeconds_) return all;
    return std::max(0.0, std::min(all, rangeOutSeconds_) - rangeInSeconds_);
}

void ExportController::updateSource() {
    if (const auto snapshot = projectController_.snapshotPublisher().acquire()) {
        export_engine::ExportSource source;
        source.width = snapshot->width();
        source.height = snapshot->height();
        source.frameRate = snapshot->frameRate();
        source.seconds = exportSeconds(*snapshot);
        options_.setSource(source);
    }
    Q_EMIT presetWarningsChanged();
}

bool ExportController::presetChangedByUser() const {
    const auto preset = presetRegistry_.findPreset(selectedPresetId_.toStdString());
    return preset.has_value() && !(preset->options == options_.options());
}

void ExportController::resetPreset() {
    if (const auto preset = presetRegistry_.findPreset(selectedPresetId_.toStdString())) {
        options_.setOptions(preset->options);
    }
}

bool ExportController::canMakeUpright() const {
    const auto preset = presetRegistry_.findPreset(selectedPresetId_.toStdString());
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    return preset.has_value() && preset->wantsUpright && snapshot && snapshot->width() > snapshot->height();
}

void ExportController::makeUpright() {
    if (!isExporting_ && canMakeUpright()) {
        (void)projectController_.applyCanvasPreset(QStringLiteral("9x16_1080p"));
        updateSource();
    }
}

QStringList ExportController::presetWarnings() const {
    QStringList list;
    const auto preset = presetRegistry_.findPreset(selectedPresetId_.toStdString());
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    if (!preset.has_value() || !snapshot) return list;
    if (canMakeUpright()) {
        list << QStringLiteral("These platforms show upright videos, and the project is wide.");
    }
    const double seconds = exportSeconds(*snapshot);
    if (preset->maxSeconds > 0.0 && seconds > preset->maxSeconds + 0.05) {
        list << QStringLiteral("The video is %1 long. This preset is for up to %2.").arg(durationText(seconds), durationText(preset->maxSeconds));
    }
    return list;
}

void ExportController::shutdown() {
    options_.shutdown();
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
        item.insert(QStringLiteral("group"), p.group == export_engine::PresetGroup::General  ? QStringLiteral("Video")
                                             : p.group == export_engine::PresetGroup::Social ? QStringLiteral("Social media")
                                                                                             : QStringLiteral("Sound only"));
        out.push_back(std::move(item));
    }
    return out;
}

void ExportController::setSelectedPresetId(const QString& presetId) {
    if (selectedPresetId_ == presetId || presetId.trimmed().isEmpty()) {
        return;
    }
    const auto preset = presetRegistry_.findPreset(presetId.toUtf8().toStdString());
    if (!preset.has_value()) {
        return;
    }
    selectedPresetId_ = presetId;
    options_.setOptions(preset->options);
    syncOutputExtension();
    Q_EMIT presetChanged();
    Q_EMIT presetWarningsChanged();
}

QString ExportController::selectedPresetDescription() const {
    const auto opt = presetRegistry_.findPreset(selectedPresetId_.toUtf8().toStdString());
    return opt.has_value() ? fromStdString(opt->description) : QString();
}

QString ExportController::recommendedExtension() const {
    return fromStdString(export_engine::extensionOf(options_.options().container));
}

void ExportController::setOutputFilePath(const QString& path) {
    if (outputFilePath_ == path) {
        return;
    }
    outputFilePath_ = path;
    replacesFile_ = QFileInfo(path).isFile();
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
    const QString stem = fileNameOf(projectController_.projectName(), QStringLiteral("CutPro")) + QStringLiteral("_export");
    auto isTaken = [this](const QString& candidate) {
        if (QFileInfo::exists(candidate)) {
            return true;
        }
        return pathReserved_ && pathReserved_(toFsPath(candidate));
    };
    // An earlier export or queued item stays untouched
    QString fullPath = QDir(baseDir).filePath(stem + recommendedExtension());
    for (int n = 2; n < 1000 && isTaken(fullPath); ++n) {
        fullPath = QDir(baseDir).filePath(QStringLiteral("%1_%2%3").arg(stem).arg(n).arg(recommendedExtension()));
    }
    setOutputFilePath(QDir::toNativeSeparators(fullPath));
}

void ExportController::syncOutputExtension() {
    if (outputFilePath_.trimmed().isEmpty()) {
        refreshDefaultOutputPath();
        return;
    }
    const QFileInfo fi(outputFilePath_);
    if (QLatin1Char('.') + fi.suffix().toLower() == recommendedExtension()) {
        return;
    }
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

bool ExportController::refuse(const QString& why) {
    statusText_ = why;
    lastExportSucceeded_ = false;
    finishedFile_.clear();
    Q_EMIT exportStateChanged();
    return false;
}

bool ExportController::startExport() {
    if (isExporting_ || (session_ && session_->isRunning())) {
        return false;
    }

    if (otherJob_ && otherJob_()) {
        return refuse(QStringLiteral("Another export or conversion is running. Add this export to the queue, or wait until it is done."));
    }
    if (outputFilePath_.trimmed().isEmpty()) {
        return refuse(QStringLiteral("Choose where to save the file."));
    }
    if (pathReserved_ && pathReserved_(toFsPath(outputFilePath_))) {
        return refuse(QStringLiteral("Another entry in the export queue already uses this file name. Choose a different name."));
    }
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    if (!snapshot || snapshot->totalDuration().value() <= 0) {
        return refuse(QStringLiteral("The timeline is empty. Add a clip first."));
    }
    updateSource();
    if (const QString problem = options_.problem(); !problem.isEmpty()) {
        return refuse(problem);
    }
    export_engine::ExportSource source;
    source.width = snapshot->width();
    source.height = snapshot->height();
    source.frameRate = snapshot->frameRate();
    source.seconds = exportSeconds(*snapshot);
    auto resolved = export_engine::resolveExport(options_.options(), source);
    if (!resolved) {
        return refuse(fromStdString(resolved.error().message));
    }
    export_engine::ExportSettings settings = std::move(resolved.value());
    settings.outputPath = toFsPath(outputFilePath_);
    settings.appDataRoot = projectController_.appDataRoot();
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
    options_.setActive(false);

    isExporting_ = true;
    lastExportSucceeded_ = false;
    finishedFile_.clear();
    remainingText_.clear();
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
            QString label =
                (prog.totalFrames > 0 && prog.phase == export_engine::ExportPhase::Encoding)
                    ? QStringLiteral("Frame %1 of %2").arg(prog.currentFrame).arg(prog.totalFrames)
                    : phaseToLabel(prog.phase);
            if (prog.attempt > 1) {
                label += QStringLiteral(" (making it smaller, try %1)").arg(prog.attempt);
            }
            QString left;
            if (prog.phase == export_engine::ExportPhase::Encoding && prog.elapsedSeconds > 2.0 && p > 0.02) {
                left = QStringLiteral("About %1 left").arg(durationText(prog.elapsedSeconds * (1.0 - p) / p));
            }

            QMetaObject::invokeMethod(
                self,
                [self, p, label, left]() {
                    if (!self) {
                        return;
                    }
                    self->progress_ = p;
                    self->phaseText_ = label;
                    self->remainingText_ = left;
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
            QString msg;
            if (!ok) {
                msg = fromStdString(result.error().message);
            } else {
                const export_engine::ExportResult& done = result.value();
                msg = done.encodedVideoFrames > 0
                          ? QStringLiteral("Done: %1 x %2, %3").arg(done.width).arg(done.height).arg(fileSizeText(done.fileBytes))
                          : QStringLiteral("Done: %1").arg(fileSizeText(done.fileBytes));
                if (!done.withinMaxFileBytes) {
                    msg += QStringLiteral(". This is the smallest file that was possible.");
                }
            }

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
                    self->remainingText_.clear();
                    self->finishedFile_ = outPath;
                    self->replacesFile_ = QFileInfo(self->outputFilePath_).isFile();
                    self->options_.setActive(self->windowOpen_);
                    Q_EMIT self->outputFilePathChanged();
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
        return refuse(QStringLiteral("The export did not start. Try again."));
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

void ExportController::setAlphaMatteCache(std::shared_ptr<ai::AlphaMatteCache> cache) {
    alphaMatteCache_ = std::move(cache);
}

void ExportController::setObjectRemovalCache(std::shared_ptr<ai::ObjectRemovalCache> cache) {
    objectRemovalCache_ = std::move(cache);
}

bool ExportController::setCoverFrameAtPlayhead() {
    return projectController_.setCoverFrameTime(playbackController_.currentTime());
}

QString ExportController::defaultCoverOutputPath(const QString& extension) const {
    QString baseDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (baseDir.isEmpty()) {
        baseDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    }
    if (baseDir.isEmpty()) {
        baseDir = QDir::tempPath();
    }
    QString cleanTitle = projectController_.projectName().trimmed();
    cleanTitle.replace(QLatin1Char(' '), QLatin1Char('_'));
    if (cleanTitle.isEmpty()) {
        cleanTitle = QStringLiteral("CutPro");
    }
    QString ext = extension.trimmed();
    if (ext.isEmpty()) {
        ext = QStringLiteral(".png");
    } else if (!ext.startsWith(QLatin1Char('.'))) {
        ext.prepend(QLatin1Char('.'));
    }
    return QDir::toNativeSeparators(
        QDir(baseDir).filePath(cleanTitle + QStringLiteral("_cover") + ext));
}

bool ExportController::exportCoverImageUrl(const QUrl& fileUrl) {
    QString local = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (local.trimmed().isEmpty()) {
        return false;
    }
    if (!local.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive) &&
        !local.endsWith(QStringLiteral(".jpg"), Qt::CaseInsensitive) &&
        !local.endsWith(QStringLiteral(".jpeg"), Qt::CaseInsensitive)) {
        local += QStringLiteral(".png");
    }
    return exportCoverImage(QDir::toNativeSeparators(local));
}

bool ExportController::exportCoverImage(const QString& outputPath) {
    if (outputPath.trimmed().isEmpty()) {
        projectController_.setStatusMessage(QStringLiteral("Cover export path cannot be empty"));
        return false;
    }

    const auto snapshot = projectController_.snapshotPublisher().acquire();
    if (!snapshot) {
        projectController_.setStatusMessage(QStringLiteral("No active sequence snapshot for cover export"));
        return false;
    }

    playbackController_.pause();

    export_engine::CoverExportOptions opts;
    opts.outputPath = toFsPath(outputPath.trimmed());
    opts.matteCache = alphaMatteCache_.get();
    opts.objectRemovalCache = objectRemovalCache_.get();
    opts.appDataRoot = projectController_.appDataRoot();
    if (!snapshot->coverFrameTimestamp().has_value()) {
        opts.timestampOverride = playbackController_.currentTime();
    }

    const auto res = export_engine::CoverFrameExporter::exportCoverImage(*snapshot, opts);
    if (!res.hasValue()) {
        const QString err =
            QStringLiteral("Cover export failed: ") + fromStdString(res.error().message);
        projectController_.setStatusMessage(err);
        Q_EMIT coverImageExported(false, QString(), err);
        return false;
    }

    const QString savedPath = fromFsPath(res.value().outputPath);
    const QString okMsg =
        QStringLiteral("Exported cover image (%1×%2): %3")
            .arg(res.value().width)
            .arg(res.value().height)
            .arg(QFileInfo(savedPath).fileName());
    projectController_.setStatusMessage(okMsg);
    Q_EMIT coverImageExported(true, savedPath, okMsg);
    return true;
}

} // namespace cutpro::app
