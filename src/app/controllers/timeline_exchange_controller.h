#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/project_files_controller.h"

#include <cutpro/core/serialization/timeline_interchange.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <stop_token>

namespace cutpro::app {

// Off-UI-thread Timeline Interchange Controller (`File > Import Timeline...` & `File > Export Timeline...`):
// - Exports active sequences to Final Cut Pro 7 XML (`xmeml` version 5) or CMX 3600 EDL (`.edl`),
//   showing a complete report of unsupported/simplified features BEFORE writing.
// - Imports `.xml` and `.edl` timelines on a background worker (probing found media files with
//   `MediaProber`, respecting `std::stop_token` and playback throttling), inserting the imported
//   sequence + new assets as a SINGLE undoable `MacroCommand` without replacing existing work,
//   surfacing missing files through `ProjectFilesController`, and presenting the post-import report.
class TimelineExchangeController : public QObject {
    Q_OBJECT

    // Export properties
    // 0 = Final Cut Pro 7 XML (.xml), 1 = CMX 3600 EDL (.edl)
    Q_PROPERTY(int exportFormat READ exportFormat WRITE setExportFormat NOTIFY exportConfigChanged)
    Q_PROPERTY(bool exportDropFrame READ exportDropFrame WRITE setExportDropFrame NOTIFY exportConfigChanged)
    Q_PROPERTY(bool canChooseDropFrame READ canChooseDropFrame NOTIFY exportConfigChanged)
    Q_PROPERTY(QString sequenceSummary READ sequenceSummary NOTIFY exportConfigChanged)
    Q_PROPERTY(QString exportFilePath READ exportFilePath WRITE setExportFilePath NOTIFY exportPathChanged)
    Q_PROPERTY(QString exportExtension READ exportExtension NOTIFY exportConfigChanged)
    Q_PROPERTY(QVariantList exportReportItems READ exportReportItems NOTIFY exportConfigChanged)
    Q_PROPERTY(int exportReportCount READ exportReportCount NOTIFY exportConfigChanged)
    Q_PROPERTY(bool hasExportOverwriteConflict READ hasExportOverwriteConflict NOTIFY exportStateChanged)
    Q_PROPERTY(QString finishedExportFile READ finishedExportFile NOTIFY exportStateChanged)

    // Import properties
    Q_PROPERTY(QString importFilePath READ importFilePath WRITE setImportFilePath NOTIFY importConfigChanged)
    Q_PROPERTY(bool isImportEdl READ isImportEdl NOTIFY importConfigChanged)
    Q_PROPERTY(QString edlFrameRate READ edlFrameRate WRITE setEdlFrameRate NOTIFY importConfigChanged)
    Q_PROPERTY(QVariantList edlFrameRateChoices READ edlFrameRateChoices CONSTANT)
    Q_PROPERTY(QString edlResolution READ edlResolution WRITE setEdlResolution NOTIFY importConfigChanged)
    Q_PROPERTY(QVariantList edlResolutionChoices READ edlResolutionChoices CONSTANT)
    Q_PROPERTY(bool importSucceeded READ importSucceeded NOTIFY importStateChanged)
    Q_PROPERTY(QString importedSequenceId READ importedSequenceId NOTIFY importStateChanged)
    Q_PROPERTY(QString importedSequenceSummary READ importedSequenceSummary NOTIFY importStateChanged)
    Q_PROPERTY(QVariantList importReportItems READ importReportItems NOTIFY importStateChanged)
    Q_PROPERTY(int importReportCount READ importReportCount NOTIFY importStateChanged)
    Q_PROPERTY(int importedMissingCount READ importedMissingCount NOTIFY importStateChanged)

    // Shared background worker state
    Q_PROPERTY(bool isBusy READ isBusy NOTIFY busyChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    TimelineExchangeController(ProjectController& projectController,
                               PlaybackController& playbackController,
                               ProjectFilesController& projectFilesController,
                               QObject* parent = nullptr);
    ~TimelineExchangeController() override;

    // Export getters / setters
    [[nodiscard]] int exportFormat() const noexcept { return static_cast<int>(exportFormat_); }
    void setExportFormat(int fmt);
    [[nodiscard]] bool exportDropFrame() const noexcept { return exportDropFrame_; }
    void setExportDropFrame(bool on);
    [[nodiscard]] bool canChooseDropFrame() const noexcept;
    [[nodiscard]] QString sequenceSummary() const;
    [[nodiscard]] const QString& exportFilePath() const noexcept { return exportFilePath_; }
    void setExportFilePath(const QString& path);
    [[nodiscard]] QString exportExtension() const;
    [[nodiscard]] const QVariantList& exportReportItems() const noexcept {
        return exportReportItems_;
    }
    [[nodiscard]] int exportReportCount() const noexcept {
        return static_cast<int>(exportReportItems_.size());
    }
    [[nodiscard]] bool hasExportOverwriteConflict() const noexcept {
        return hasExportOverwriteConflict_;
    }
    [[nodiscard]] const QString& finishedExportFile() const noexcept {
        return finishedExportFile_;
    }

    // Import getters / setters
    [[nodiscard]] const QString& importFilePath() const noexcept { return importFilePath_; }
    void setImportFilePath(const QString& path);
    [[nodiscard]] bool isImportEdl() const noexcept;
    [[nodiscard]] const QString& edlFrameRate() const noexcept { return edlFrameRate_; }
    void setEdlFrameRate(const QString& rateKey);
    [[nodiscard]] QVariantList edlFrameRateChoices() const;
    [[nodiscard]] const QString& edlResolution() const noexcept { return edlResolution_; }
    void setEdlResolution(const QString& resKey);
    [[nodiscard]] QVariantList edlResolutionChoices() const;

    [[nodiscard]] bool importSucceeded() const noexcept { return importSucceeded_; }
    [[nodiscard]] const QString& importedSequenceId() const noexcept {
        return importedSequenceId_;
    }
    [[nodiscard]] const QString& importedSequenceSummary() const noexcept {
        return importedSequenceSummary_;
    }
    [[nodiscard]] const QVariantList& importReportItems() const noexcept {
        return importReportItems_;
    }
    [[nodiscard]] int importReportCount() const noexcept {
        return static_cast<int>(importReportItems_.size());
    }
    [[nodiscard]] int importedMissingCount() const noexcept { return importedMissingCount_; }

    [[nodiscard]] bool isBusy() const noexcept { return busy_; }
    [[nodiscard]] const QString& statusText() const noexcept { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    Q_INVOKABLE void prepareExport();
    Q_INVOKABLE void setExportFileUrl(const QUrl& fileUrl);
    Q_INVOKABLE void clearExportOverwriteConflict();
    Q_INVOKABLE bool startExport(bool allowOverwrite = false);

    Q_INVOKABLE void prepareImport();
    Q_INVOKABLE void setImportFileUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool startImport();

    Q_INVOKABLE void cancel();
    void shutdown();

Q_SIGNALS:
    void exportConfigChanged();
    void exportPathChanged();
    void exportStateChanged();
    void importConfigChanged();
    void importStateChanged();
    void busyChanged();
    void statusChanged();
    void exportFinished(bool succeeded, const QString& primaryOutputPath, const QString& message);
    void importFinished(bool succeeded, const QString& sequenceId, const QString& message);

private:
    void refreshExportInspection();
    void refreshDefaultExportPath();
    void syncExportExtension();
    void setStatus(const QString& text, bool isError);
    [[nodiscard]] core::Rational resolveChosenEdlRate() const noexcept;
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> resolveChosenEdlSize() const noexcept;

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    ProjectFilesController& projectFilesController_;

    core::TimelineInterchangeFormat exportFormat_ = core::TimelineInterchangeFormat::Fcp7Xml;
    bool exportDropFrame_ = true;
    QString exportFilePath_;
    QVariantList exportReportItems_;
    bool hasExportOverwriteConflict_ = false;
    QString finishedExportFile_;

    QString importFilePath_;
    QString edlFrameRate_ = QStringLiteral("project");
    QString edlResolution_ = QStringLiteral("project");
    bool importSucceeded_ = false;
    QString importedSequenceId_;
    QString importedSequenceSummary_;
    QVariantList importReportItems_;
    int importedMissingCount_ = 0;

    bool busy_ = false;
    bool shutDown_ = false;
    std::uint64_t projectEpoch_ = 1;
    QString statusText_;
    bool statusIsError_ = false;
    std::atomic<bool> playing_{false};
    std::stop_source stopSource_;
    QThreadPool worker_; // Bounded single-thread worker
};

} // namespace cutpro::app
