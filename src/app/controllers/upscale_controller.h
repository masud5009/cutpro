#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/model/media_asset.h>
#include <cutpro/export/pipeline/video_upscaler.h>

#include <QObject>
#include <QString>
#include <QUrl>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <thread>

namespace cutpro::app {

// Background video upscaling controller ("Upscale Video") for either the selected timeline clip
// or any video file chosen by the user.
// - Standard quality: first-party tiled GPU edge-aware scaling + sharpening & noise control.
// - High quality: optional user-installed BSD-3-Clause Real-ESRGAN `.onnx` in `<appData>/models/images`.
// - Never downloads models; never modifies originals; preserves audio, rotation, color info & VFR.
// - Preview measures real speed on this computer and reports an honest full-video ETA.
class UpscaleController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool hasSource READ hasSource NOTIFY stateChanged)
    Q_PROPERTY(bool hasSourceClip READ hasSourceClip NOTIFY stateChanged)
    Q_PROPERTY(QString sourceName READ sourceName NOTIFY stateChanged)
    Q_PROPERTY(QString sourcePath READ sourcePath NOTIFY stateChanged)
    Q_PROPERTY(QString sourceSummary READ sourceSummary NOTIFY stateChanged)
    Q_PROPERTY(QString outputSummary READ outputSummary NOTIFY stateChanged)
    Q_PROPERTY(bool cappedAt4K READ cappedAt4K NOTIFY stateChanged)

    Q_PROPERTY(int scaleFactor READ scaleFactor WRITE setScaleFactor NOTIFY stateChanged) // 2 or 4
    Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY stateChanged)             // 0=Standard, 1=High
    Q_PROPERTY(double sharpness READ sharpness WRITE setSharpness NOTIFY stateChanged)
    Q_PROPERTY(double noiseControl READ noiseControl WRITE setNoiseControl NOTIFY stateChanged)

    Q_PROPERTY(bool modelAvailable READ modelAvailable NOTIFY stateChanged)
    Q_PROPERTY(QString modelFolder READ modelFolder CONSTANT)
    Q_PROPERTY(QString modelFileName READ modelFileName NOTIFY stateChanged)

    Q_PROPERTY(QString outputFolder READ outputFolder NOTIFY stateChanged) // Empty = next to project or original
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(bool isPreview READ isPreview NOTIFY statusChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString remainingTimeText READ remainingTimeText NOTIFY statusChanged)
    Q_PROPERTY(QString estimateText READ estimateText NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

    Q_PROPERTY(QString lastOutputPath READ lastOutputPath NOTIFY statusChanged)
    Q_PROPERTY(bool hasFinishedOutput READ hasFinishedOutput NOTIFY statusChanged)
    Q_PROPERTY(bool canReplaceClip READ canReplaceClip NOTIFY statusChanged)
    Q_PROPERTY(QString lastPreviewPath READ lastPreviewPath NOTIFY statusChanged)

public:
    UpscaleController(ProjectController& projectController,
                      MediaBinModel& mediaBinModel,
                      PlaybackController& playbackController,
                      TimelineController& timelineController,
                      QObject* parent = nullptr);
    ~UpscaleController() override;

    [[nodiscard]] bool hasSource() const noexcept { return hasSource_; }
    [[nodiscard]] bool hasSourceClip() const noexcept { return !sourceClipId_.empty(); }
    [[nodiscard]] QString sourceName() const;
    [[nodiscard]] QString sourcePath() const;
    [[nodiscard]] QString sourceSummary() const;
    [[nodiscard]] QString outputSummary() const;
    [[nodiscard]] bool cappedAt4K() const;

    [[nodiscard]] int scaleFactor() const noexcept { return scaleFactor_; }
    void setScaleFactor(int factor);
    [[nodiscard]] int quality() const noexcept { return quality_; }
    void setQuality(int q);
    [[nodiscard]] double sharpness() const noexcept { return sharpness_; }
    void setSharpness(double v);
    [[nodiscard]] double noiseControl() const noexcept { return noiseControl_; }
    void setNoiseControl(double v);

    [[nodiscard]] bool modelAvailable() const noexcept { return !modelPath_.empty(); }
    [[nodiscard]] QString modelFolder() const;
    [[nodiscard]] QString modelFileName() const;

    [[nodiscard]] QString outputFolder() const { return outputFolder_; }
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] bool isPreview() const noexcept { return isPreview_; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString remainingTimeText() const { return remainingTimeText_; }
    [[nodiscard]] QString estimateText() const { return estimateText_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    [[nodiscard]] QString lastOutputPath() const { return lastOutputPath_; }
    [[nodiscard]] bool hasFinishedOutput() const { return !lastOutputPath_.isEmpty(); }
    [[nodiscard]] bool canReplaceClip() const;
    [[nodiscard]] QString lastPreviewPath() const { return lastPreviewPath_; }

    Q_INVOKABLE void openForSelectedClip();
    Q_INVOKABLE void chooseFileUrl(const QUrl& url);
    Q_INVOKABLE void setOutputFolderUrl(const QUrl& url);
    Q_INVOKABLE void clearOutputFolder();
    Q_INVOKABLE void refreshModelStatus();

    Q_INVOKABLE bool startPreview();
    Q_INVOKABLE bool startUpscale();
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool replaceClipWithOutput();
    Q_INVOKABLE void showInFolder(const QString& path);

    void shutdown();

    void setDiskSpaceQueryForTesting(std::function<std::uint64_t(const std::filesystem::path&)> fn) {
        diskSpaceOverride_ = std::move(fn);
    }

Q_SIGNALS:
    void stateChanged();
    void statusChanged();

private:
    void loadSourceInfoAsync(const std::filesystem::path& path, const core::ClipId& clipId, const core::SequenceId& seqId);
    [[nodiscard]] std::filesystem::path computeOutputPath(bool previewOnly) const;
    bool runJob(bool previewOnly);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    bool hasSource_ = false;
    core::ClipId sourceClipId_;
    core::SequenceId sourceSeqId_;
    std::filesystem::path sourceFilePath_;
    core::MediaAsset sourceAsset_;
    std::filesystem::path modelPath_;

    int scaleFactor_ = 2;
    int quality_ = 0; // 0 = Standard, 1 = High (Real-ESRGAN)
    double sharpness_ = 0.45;
    double noiseControl_ = 0.35;
    QString outputFolder_;

    bool busy_ = false;
    bool isPreview_ = false;
    bool paused_ = false;
    double progress_ = 0.0;
    QString remainingTimeText_;
    QString estimateText_;
    QString statusText_;
    bool statusIsError_ = false;
    QString lastOutputPath_;
    QString lastPreviewPath_;

    std::atomic<bool> pauseFlag_{false};
    std::atomic<bool> playbackActive_{false};
    std::function<std::uint64_t(const std::filesystem::path&)> diskSpaceOverride_;
    std::jthread probeWorker_;
    std::jthread jobWorker_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
