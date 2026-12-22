#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"

#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/presets/export_preset_registry.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <memory>

namespace cutpro::app {

// Asynchronous off-UI-thread Export Controller exposing `ExportPresetRegistry` presets,
// optional In/Out range selection, live progress/phase telemetry, cancellation, and
// completion reporting while guaranteeing proxy bypass (`ResolveMode::Export`).
class ExportController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList presets READ presets CONSTANT)
    Q_PROPERTY(QString selectedPresetId READ selectedPresetId WRITE setSelectedPresetId NOTIFY presetChanged)
    Q_PROPERTY(QString selectedPresetDescription READ selectedPresetDescription NOTIFY presetChanged)
    Q_PROPERTY(QString recommendedExtension READ recommendedExtension NOTIFY presetChanged)
    Q_PROPERTY(QString outputFilePath READ outputFilePath WRITE setOutputFilePath NOTIFY outputFilePathChanged)
    Q_PROPERTY(bool useCustomRange READ useCustomRange WRITE setUseCustomRange NOTIFY rangeChanged)
    Q_PROPERTY(double rangeInSeconds READ rangeInSeconds WRITE setRangeInSeconds NOTIFY rangeChanged)
    Q_PROPERTY(double rangeOutSeconds READ rangeOutSeconds WRITE setRangeOutSeconds NOTIFY rangeChanged)
    Q_PROPERTY(bool isExporting READ isExporting NOTIFY exportStateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY exportProgressChanged)
    Q_PROPERTY(QString phaseText READ phaseText NOTIFY exportProgressChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY exportStateChanged)
    Q_PROPERTY(bool lastExportSucceeded READ lastExportSucceeded NOTIFY exportStateChanged)

public:
    ExportController(ProjectController& projectController,
                     PlaybackController& playbackController,
                     QObject* parent = nullptr);
    ~ExportController() override;

    [[nodiscard]] QVariantList presets() const;

    [[nodiscard]] const QString& selectedPresetId() const noexcept { return selectedPresetId_; }
    void setSelectedPresetId(const QString& presetId);

    [[nodiscard]] QString selectedPresetDescription() const;
    [[nodiscard]] QString recommendedExtension() const;

    [[nodiscard]] const QString& outputFilePath() const noexcept { return outputFilePath_; }
    void setOutputFilePath(const QString& path);

    [[nodiscard]] bool useCustomRange() const noexcept { return useCustomRange_; }
    void setUseCustomRange(bool enabled);

    [[nodiscard]] double rangeInSeconds() const noexcept { return rangeInSeconds_; }
    void setRangeInSeconds(double sec);

    [[nodiscard]] double rangeOutSeconds() const noexcept { return rangeOutSeconds_; }
    void setRangeOutSeconds(double sec);

    [[nodiscard]] bool isExporting() const noexcept { return isExporting_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] const QString& phaseText() const noexcept { return phaseText_; }
    [[nodiscard]] const QString& statusText() const noexcept { return statusText_; }
    [[nodiscard]] bool lastExportSucceeded() const noexcept { return lastExportSucceeded_; }

    Q_INVOKABLE void setOutputFileUrl(const QUrl& fileUrl);
    Q_INVOKABLE void refreshDefaultOutputPath();
    Q_INVOKABLE bool startExport();
    Q_INVOKABLE void cancelExport();

    void shutdown();

Q_SIGNALS:
    void presetChanged();
    void outputFilePathChanged();
    void rangeChanged();
    void exportStateChanged();
    void exportProgressChanged();
    void exportFinished(bool succeeded, const QString& outputPath, const QString& message);

private:
    void syncOutputExtensionWithPreset();

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    export_engine::ExportPresetRegistry presetRegistry_;
    std::unique_ptr<export_engine::ExportSession> session_;

    QString selectedPresetId_;
    QString outputFilePath_;
    bool useCustomRange_ = false;
    double rangeInSeconds_ = 0.0;
    double rangeOutSeconds_ = 10.0;

    bool isExporting_ = false;
    double progress_ = 0.0;
    QString phaseText_;
    QString statusText_;
    bool lastExportSucceeded_ = false;
};

} // namespace cutpro::app
