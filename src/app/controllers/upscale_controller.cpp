#include "controllers/upscale_controller.h"

#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/clip_edit_ops.h>
#include <cutpro/media/probe/media_prober.h>

#include <QDesktopServices>
#include <QDir>
#include <QMetaObject>
#include <QProcess>

#include <algorithm>
#include <cmath>
#include <utility>

namespace cutpro::app {

namespace fs = std::filesystem;

namespace {

[[nodiscard]] QString formatSecondsPlain(double seconds) {
    if (!(seconds >= 0.5) || !std::isfinite(seconds)) {
        return {};
    }
    const int s = std::max(1, static_cast<int>(std::llround(seconds)));
    if (s < 60) {
        return QStringLiteral("%1 s").arg(s);
    }
    const int m = s / 60;
    const int r = s % 60;
    if (m < 60) {
        return r == 0 ? QStringLiteral("%1 min").arg(m)
                      : QStringLiteral("%1 min %2 s").arg(m).arg(r);
    }
    const int h = m / 60;
    const int mr = m % 60;
    return QStringLiteral("%1 h %2 min").arg(h).arg(mr);
}

[[nodiscard]] fs::path uniqueSiblingPath(const fs::path& desired) {
    std::error_code ec;
    if (!fs::exists(desired, ec)) {
        return desired;
    }
    const fs::path dir = desired.parent_path();
    const std::u16string stem = desired.stem().u16string();
    const std::u16string ext = desired.extension().u16string();
    for (int i = 2; i < 1000; ++i) {
        const fs::path cand = dir / (stem + u"_" + QString::number(i).toStdU16String() + ext);
        if (!fs::exists(cand, ec)) {
            return cand;
        }
    }
    return desired;
}

} // namespace

UpscaleController::UpscaleController(ProjectController& projectController,
                                     MediaBinModel& mediaBinModel,
                                     PlaybackController& playbackController,
                                     TimelineController& timelineController,
                                     QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      timelineController_(timelineController) {
    playbackActive_.store(playbackController_.isPlaying(), std::memory_order_release);
    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this](bool playing) {
        playbackActive_.store(playing, std::memory_order_release);
    });
    refreshModelStatus();
}

UpscaleController::~UpscaleController() {
    shutdown();
}

void UpscaleController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    pauseFlag_.store(false, std::memory_order_release);
    if (probeWorker_.joinable()) {
        probeWorker_.request_stop();
        probeWorker_.join();
    }
    if (jobWorker_.joinable()) {
        jobWorker_.request_stop();
        jobWorker_.join();
    }
}

QString UpscaleController::sourceName() const {
    return hasSource_ ? QString::fromStdU16String(sourceFilePath_.filename().u16string()) : QString();
}

QString UpscaleController::sourcePath() const {
    return hasSource_ ? QString::fromStdU16String(sourceFilePath_.u16string()) : QString();
}

QString UpscaleController::sourceSummary() const {
    if (!hasSource_ || !sourceAsset_.video.has_value()) {
        return QStringLiteral("No video chosen");
    }
    const auto& v = *sourceAsset_.video;
    const double fps = (v.nominalFps.den > 0) ? (static_cast<double>(v.nominalFps.num) / v.nominalFps.den) : 30.0;
    const QString vfrTag = v.isVfr ? QStringLiteral(" · VFR") : QString();
    const QString rotTag = (std::abs(v.rotationDegrees % 180) >= 45)
                               ? QStringLiteral(" · rotated %1°").arg(v.rotationDegrees)
                               : QString();
    const double dur = sourceAsset_.duration.toSecondsDouble();
    return QStringLiteral("%1 x %2 · %3 fps%4 · %5%6")
        .arg(v.width)
        .arg(v.height)
        .arg(QString::number(fps, 'f', 2))
        .arg(vfrTag)
        .arg(formatSecondsPlain(dur))
        .arg(rotTag);
}

QString UpscaleController::outputSummary() const {
    if (!hasSource_ || !sourceAsset_.video.has_value()) {
        return QString();
    }
    const auto& v = *sourceAsset_.video;
    const auto target = export_engine::computeUpscaleTargetSize(v.width, v.height, scaleFactor_);
    if (target.cappedAt4K) {
        return QStringLiteral("%1 x %2 (capped at 4K)").arg(target.width).arg(target.height);
    }
    return QStringLiteral("%1 x %2").arg(target.width).arg(target.height);
}

bool UpscaleController::cappedAt4K() const {
    if (!hasSource_ || !sourceAsset_.video.has_value()) {
        return false;
    }
    const auto& v = *sourceAsset_.video;
    return export_engine::computeUpscaleTargetSize(v.width, v.height, scaleFactor_).cappedAt4K;
}

void UpscaleController::setScaleFactor(int factor) {
    const int normalized = (factor >= 4) ? 4 : 2;
    if (scaleFactor_ != normalized) {
        scaleFactor_ = normalized;
        estimateText_.clear();
        Q_EMIT stateChanged();
        Q_EMIT statusChanged();
    }
}

void UpscaleController::setQuality(int q) {
    const int normalized = (q == 1) ? 1 : 0;
    if (quality_ != normalized) {
        quality_ = normalized;
        estimateText_.clear();
        refreshModelStatus();
        Q_EMIT stateChanged();
        Q_EMIT statusChanged();
    }
}

void UpscaleController::setSharpness(double v) {
    const double c = std::clamp(v, 0.0, 1.0);
    if (std::abs(sharpness_ - c) > 1e-4) {
        sharpness_ = c;
        Q_EMIT stateChanged();
    }
}

void UpscaleController::setNoiseControl(double v) {
    const double c = std::clamp(v, 0.0, 1.0);
    if (std::abs(noiseControl_ - c) > 1e-4) {
        noiseControl_ = c;
        Q_EMIT stateChanged();
    }
}

QString UpscaleController::modelFolder() const {
    return QString::fromStdU16String(
        ai::imageModelsDirectory(projectController_.appDataRoot()).u16string());
}

QString UpscaleController::modelFileName() const {
    return modelPath_.empty() ? QString()
                              : QString::fromStdU16String(modelPath_.filename().u16string());
}

void UpscaleController::refreshModelStatus() {
    const fs::path folder = ai::imageModelsDirectory(projectController_.appDataRoot());
    const ai::ImageModels found = ai::findImageModels(folder);
    if (modelPath_ != found.enlarge) {
        modelPath_ = found.enlarge;
        Q_EMIT stateChanged();
    }
}

bool UpscaleController::canReplaceClip() const {
    return !busy_ && !sourceClipId_.empty() && !lastOutputPath_.isEmpty();
}

void UpscaleController::openForSelectedClip() {
    refreshModelStatus();
    if (busy_) {
        return;
    }
    const core::SequenceId seqId = projectController_.activeSequenceId();
    const core::ClipId clipId{timelineController_.selectedClipId().toStdString()};
    const core::Project& proj = projectController_.project();
    const auto seqIt = proj.sequences.find(seqId);
    if (seqIt != proj.sequences.end() && !clipId.empty()) {
        for (const core::Track& t : seqIt->second.tracks) {
            if (t.type == core::TrackType::Audio) continue;
            for (const core::Clip& c : t.clips) {
                if (c.id == clipId) {
                    if (const auto* ms = std::get_if<core::MediaClipSource>(&c.source)) {
                        const auto aIt = proj.assets.find(ms->assetId);
                        if (aIt != proj.assets.end() && aIt->second.video.has_value() &&
                            aIt->second.kind != core::MediaKind::Image && !aIt->second.filePath.empty()) {
                            loadSourceInfoAsync(aIt->second.filePath, clipId, seqId);
                            return;
                        }
                    }
                }
            }
        }
    }
    Q_EMIT stateChanged();
}

void UpscaleController::chooseFileUrl(const QUrl& url) {
    if (!url.isLocalFile() || busy_) {
        return;
    }
    loadSourceInfoAsync(fs::path(url.toLocalFile().toStdU16String()), core::ClipId{}, core::SequenceId{});
}

void UpscaleController::loadSourceInfoAsync(const fs::path& path,
                                            const core::ClipId& clipId,
                                            const core::SequenceId& seqId) {
    if (probeWorker_.joinable()) {
        probeWorker_.request_stop();
        probeWorker_.join();
    }
    statusText_ = QStringLiteral("Reading video details...");
    statusIsError_ = false;
    Q_EMIT statusChanged();

    probeWorker_ = std::jthread([this, path, clipId, seqId](std::stop_token stop) {
        if (stop.stop_requested()) return;
        auto probed = media::MediaProber::probeFile(path, core::AssetId{"upscale_src"});
        QMetaObject::invokeMethod(
            this,
            [this, path, clipId, seqId, probed = std::move(probed)]() mutable {
                if (shutDown_) return;
                if (!probed || !probed->asset.video.has_value() ||
                    probed->asset.kind == core::MediaKind::Image) {
                    hasSource_ = false;
                    statusText_ = probed ? QStringLiteral("Choose a video file (not an image or audio file).")
                                         : QString::fromStdString(probed.error().message);
                    statusIsError_ = true;
                    Q_EMIT stateChanged();
                    Q_EMIT statusChanged();
                    return;
                }
                hasSource_ = true;
                sourceFilePath_ = path;
                sourceAsset_ = std::move(probed->asset);
                sourceClipId_ = clipId;
                sourceSeqId_ = seqId;
                lastOutputPath_.clear();
                lastPreviewPath_.clear();
                estimateText_.clear();
                statusText_.clear();
                statusIsError_ = false;
                Q_EMIT stateChanged();
                Q_EMIT statusChanged();
            },
            Qt::QueuedConnection);
    });
}

void UpscaleController::setOutputFolderUrl(const QUrl& url) {
    if (!url.isLocalFile()) return;
    outputFolder_ = QDir::toNativeSeparators(url.toLocalFile());
    Q_EMIT stateChanged();
}

void UpscaleController::clearOutputFolder() {
    outputFolder_.clear();
    Q_EMIT stateChanged();
}

fs::path UpscaleController::computeOutputPath(bool previewOnly) const {
    fs::path dir;
    if (!outputFolder_.isEmpty()) {
        dir = fs::path(outputFolder_.toStdU16String());
    } else if (!projectController_.currentFilePath().isEmpty()) {
        dir = fs::path(projectController_.currentFilePath().toStdU16String()).parent_path();
    } else {
        dir = sourceFilePath_.parent_path();
    }
    const std::u16string stem = sourceFilePath_.stem().u16string();
    const QString suffix = previewOnly
                               ? QStringLiteral("_preview_%1x.mp4").arg(scaleFactor_)
                               : QStringLiteral("_upscaled_%1x.mp4").arg(scaleFactor_);
    const fs::path base = previewOnly
                              ? (projectController_.appDataRoot() / "cache" / "upscale_preview" /
                                 (stem + suffix.toStdU16String()))
                              : (dir / (stem + suffix.toStdU16String()));
    return previewOnly ? base : uniqueSiblingPath(base);
}

bool UpscaleController::startPreview() {
    return runJob(/*previewOnly=*/true);
}

bool UpscaleController::startUpscale() {
    return runJob(/*previewOnly=*/false);
}

bool UpscaleController::runJob(bool previewOnly) {
    refreshModelStatus();
    if (busy_ || !hasSource_ || shutDown_) {
        return false;
    }
    if (quality_ == 1 && modelPath_.empty()) {
        statusText_ = QStringLiteral("Real-ESRGAN model not found. Place a BSD-3-Clause .onnx file containing 'esrgan' in %1")
                          .arg(modelFolder());
        statusIsError_ = true;
        Q_EMIT statusChanged();
        return false;
    }
    if (jobWorker_.joinable()) {
        jobWorker_.join();
    }

    const fs::path outPath = computeOutputPath(previewOnly);
    export_engine::UpscaleRequest req;
    req.inputPath = sourceFilePath_;
    req.outputPath = outPath;
    req.scaleFactor = scaleFactor_;
    req.quality = (quality_ == 1) ? export_engine::UpscaleQuality::High
                                  : export_engine::UpscaleQuality::Standard;
    req.sharpness = static_cast<float>(sharpness_);
    req.noiseControl = static_cast<float>(noiseControl_);
    req.modelPath = modelPath_;
    req.previewOnly = previewOnly;
    req.previewStartSeconds = 0.0;
    req.previewSeconds = 2.0;
    req.pauseFlag = &pauseFlag_;
    req.playbackActive = &playbackActive_;
    req.queryAvailableBytes = diskSpaceOverride_;

    pauseFlag_.store(false, std::memory_order_release);
    busy_ = true;
    isPreview_ = previewOnly;
    paused_ = false;
    progress_ = 0.0;
    remainingTimeText_.clear();
    statusText_ = previewOnly ? QStringLiteral("Creating short preview...") : QStringLiteral("Starting upscale...");
    statusIsError_ = false;
    if (!previewOnly) {
        lastOutputPath_.clear();
    }
    Q_EMIT statusChanged();

    jobWorker_ = std::jthread([this, req, previewOnly](std::stop_token stop) {
        auto res = export_engine::upscaleVideoFile(
            req,
            [this](const export_engine::UpscaleProgress& p) {
                QMetaObject::invokeMethod(
                    this,
                    [this, p] {
                        if (shutDown_ || !busy_) return;
                        progress_ = p.progress01;
                        paused_ = p.paused;
                        remainingTimeText_ = p.paused ? QStringLiteral("Paused")
                                                      : (p.remainingSeconds >= 0.5
                                                             ? QStringLiteral("About %1 left").arg(formatSecondsPlain(p.remainingSeconds))
                                                             : QString());
                        statusText_ = QString::fromStdString(p.stageText);
                        if (p.measuredFps > 0.0 && !p.paused) {
                            statusText_ += QStringLiteral(" · %1 fps").arg(QString::number(p.measuredFps, 'f', 1));
                        }
                        Q_EMIT statusChanged();
                    },
                    Qt::QueuedConnection);
            },
            stop);

        QMetaObject::invokeMethod(
            this,
            [this, res = std::move(res), previewOnly]() mutable {
                if (shutDown_) return;
                busy_ = false;
                paused_ = false;
                pauseFlag_.store(false, std::memory_order_release);
                remainingTimeText_.clear();

                if (!res) {
                    const bool stopped = (res.error().code == core::ErrorCode::Cancelled);
                    statusText_ = stopped ? QStringLiteral("Cancelled. Unfinished files were removed.")
                                          : QString::fromStdString(res.error().message);
                    statusIsError_ = !stopped;
                    Q_EMIT statusChanged();
                    return;
                }

                progress_ = 1.0;
                statusIsError_ = false;
                const QString backend = QString::fromStdString(res->usedBackend);
                const QString etaStr = formatSecondsPlain(res->estimatedFullSeconds);
                if (previewOnly) {
                    lastPreviewPath_ = QString::fromStdU16String(res->outputPath.u16string());
                    estimateText_ = QStringLiteral("Measured on this PC: %1 fps (%2). Estimated full video time: %3.")
                                        .arg(QString::number(res->measuredFps, 'f', 1))
                                        .arg(backend)
                                        .arg(etaStr.isEmpty() ? QStringLiteral("under 1 s") : etaStr);
                    statusText_ = QStringLiteral("Preview ready (%1 x %2).").arg(res->dstWidth).arg(res->dstHeight);
                } else {
                    lastOutputPath_ = QString::fromStdU16String(res->outputPath.u16string());
                    estimateText_ = QStringLiteral("Finished with %1 at %2 fps.").arg(backend).arg(QString::number(res->measuredFps, 'f', 1));
                    statusText_ = QStringLiteral("Saved %1 x %2 video.").arg(res->dstWidth).arg(res->dstHeight);
                }
                Q_EMIT statusChanged();
            },
            Qt::QueuedConnection);
    });
    return true;
}

void UpscaleController::togglePause() {
    if (!busy_) return;
    const bool next = !pauseFlag_.load(std::memory_order_acquire);
    pauseFlag_.store(next, std::memory_order_release);
    paused_ = next;
    statusText_ = next ? QStringLiteral("Pausing after current frame...") : QStringLiteral("Resuming...");
    Q_EMIT statusChanged();
}

void UpscaleController::cancel() {
    pauseFlag_.store(false, std::memory_order_release);
    if (jobWorker_.joinable()) {
        jobWorker_.request_stop();
    }
}

bool UpscaleController::replaceClipWithOutput() {
    if (!canReplaceClip()) {
        return false;
    }
    const core::SequenceId seqId = sourceSeqId_.empty() ? projectController_.activeSequenceId() : sourceSeqId_;
    const core::ClipId clipId = sourceClipId_;
    const fs::path outPath(lastOutputPath_.toStdU16String());

    MediaBinModel::ImportRequest req;
    req.path = outPath;
    req.place = [this, seqId, clipId](const core::MediaAsset& newAsset) -> std::unique_ptr<core::ICommand> {
        return std::make_unique<core::EditTracksCommand>(
            seqId,
            "Replace Clip with Upscaled Video",
            [seqId, clipId, newAssetId = newAsset.id](core::Project& proj) -> core::Result<void> {
                auto done = core::replaceClipMedia(proj, seqId, clipId, newAssetId, core::ReplaceClipOptions{});
                if (!done) {
                    return core::Err(done.error().code, done.error().message);
                }
                return core::Result<void>::ok();
            });
    };
    mediaBinModel_.importFile(std::move(req));
    statusText_ = QStringLiteral("Replacing clip source with upscaled video...");
    statusIsError_ = false;
    Q_EMIT statusChanged();
    return true;
}

void UpscaleController::showInFolder(const QString& path) {
    if (path.isEmpty()) return;
#ifdef _WIN32
    QProcess::startDetached(
        QStringLiteral("explorer.exe"),
        {QStringLiteral("/select,"), QDir::toNativeSeparators(path)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

} // namespace cutpro::app
