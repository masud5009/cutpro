#pragma once

#include "controllers/font_controller.h"
#include "controllers/image_studio_controller.h"
#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/core/commands/media_library_commands.h>
#include <cutpro/core/model/media_library.h>
#include <cutpro/core/serialization/project_collector.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <vector>

namespace cutpro::app {

// The files on the disk that a project needs: tells which are missing, finds them again and copies
// everything into one folder. The disk is only touched on worker threads.
class ProjectFilesController : public QObject {
    Q_OBJECT

    // `{path, name, folder, kind}`
    Q_PROPERTY(QVariantList missing READ missing NOTIFY missingChanged)
    Q_PROPERTY(int missingCount READ missingCount NOTIFY missingChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY stateChanged)
    Q_PROPERTY(QString message READ message NOTIFY stateChanged)
    Q_PROPERTY(bool messageIsError READ messageIsError NOTIFY stateChanged)

    Q_PROPERTY(bool onlyUsed READ onlyUsed WRITE setOnlyUsed NOTIFY collectChanged)
    Q_PROPERTY(QString collectSummary READ collectSummary NOTIFY collectChanged) // "12 files, 3.4 GB"
    Q_PROPERTY(QString collectNote READ collectNote NOTIFY collectChanged)
    Q_PROPERTY(bool collecting READ collecting NOTIFY collectChanged)
    Q_PROPERTY(double collectProgress READ collectProgress NOTIFY collectProgressChanged)
    Q_PROPERTY(QString collectMessage READ collectMessage NOTIFY collectChanged)
    Q_PROPERTY(bool collectFailed READ collectFailed NOTIFY collectChanged)
    Q_PROPERTY(QString collectedFile READ collectedFile NOTIFY collectChanged) // Of the last finished copy
    Q_PROPERTY(QVariantList cloudFolders READ cloudFolders NOTIFY cloudFoldersChanged)
    Q_PROPERTY(bool scanningCloudFolders READ scanningCloudFolders NOTIFY cloudFoldersChanged)

public:
    ProjectFilesController(ProjectController& projectController,
                           MediaBinModel& mediaBinModel,
                           PlaybackController& playbackController,
                           FontController& fontController,
                           ImageStudioController& imageStudioController,
                           QObject* parent = nullptr);
    ~ProjectFilesController() override;

    [[nodiscard]] QVariantList missing() const;
    [[nodiscard]] int missingCount() const noexcept { return static_cast<int>(missing_.size()); }
    [[nodiscard]] bool searching() const noexcept { return searching_; }
    [[nodiscard]] const QString& message() const noexcept { return message_; }
    [[nodiscard]] bool messageIsError() const noexcept { return messageIsError_; }

    [[nodiscard]] bool onlyUsed() const noexcept { return onlyUsed_; }
    void setOnlyUsed(bool on);
    [[nodiscard]] const QString& collectSummary() const noexcept { return collectSummary_; }
    [[nodiscard]] const QString& collectNote() const noexcept { return collectNote_; }
    [[nodiscard]] bool collecting() const noexcept { return collecting_; }
    [[nodiscard]] double collectProgress() const noexcept { return collectProgress_; }
    [[nodiscard]] const QString& collectMessage() const noexcept { return collectMessage_; }
    [[nodiscard]] bool collectFailed() const noexcept { return collectFailed_; }
    [[nodiscard]] const QString& collectedFile() const noexcept { return collectedFile_; }
    [[nodiscard]] QVariantList cloudFolders() const { return cloudFolders_; }
    [[nodiscard]] bool scanningCloudFolders() const noexcept { return scanningCloudFolders_; }

    // Looks again which files are there
    Q_INVOKABLE void check();
    // Looks for all missing files in a folder and everything below it
    Q_INVOKABLE void searchFolder(const QUrl& folder);
    // Uses another file for a missing one, and finds the others that moved along with it
    Q_INVOKABLE void chooseFile(const QString& missingPath, const QUrl& file);
    Q_INVOKABLE void stopSearch();
    Q_INVOKABLE void clearMessage();

    Q_INVOKABLE void openCollect();
    Q_INVOKABLE bool collect(const QUrl& parentFolder);
    Q_INVOKABLE void stopCollect();
    Q_INVOKABLE void scanCloudFolders();
    Q_INVOKABLE bool backupDraftToFolder(const QUrl& parentFolder, bool fullBackup);
    Q_INVOKABLE bool backupDraftToPath(const QString& parentFolderPath, bool fullBackup);

    void shutdown();

Q_SIGNALS:
    void missingChanged();
    void stateChanged();
    void collectChanged();
    void collectProgressChanged();
    void cloudFoldersChanged();

private:
    // A missing file with everything a worker thread needs to know about it
    struct Wanted {
        core::ProjectFile file;
        std::vector<core::MediaAsset> assets;
        double usedSeconds = 0.0;
    };
    struct Found {
        std::vector<core::FoundMedia> media;
        core::FileMap others;
        std::size_t files = 0;
        QString problem;
    };

    void startCheck();
    [[nodiscard]] std::vector<Wanted> wanted() const;
    void search(std::function<Found(const std::vector<Wanted>&, const std::stop_token&)> work);
    void use(Found found, std::size_t asked);
    void say(const QString& message, bool isError);
    void measure();
    [[nodiscard]] core::CollectChoices choices(QStringList* installedFonts) const;
    void addProjectFonts();

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    FontController& fontController_;
    ImageStudioController& imageStudioController_;

    std::vector<core::ProjectFile> missing_;
    std::vector<std::filesystem::path> checked_; // The files at the last look
    std::uint64_t checkRequest_ = 0;
    QTimer checkTimer_;
    bool searching_ = false;
    QString message_;
    bool messageIsError_ = false;
    std::stop_source searchStop_;

    bool onlyUsed_ = false;
    std::uint64_t measureRequest_ = 0;
    QString collectSummary_;
    QString collectNote_;
    bool collecting_ = false;
    double collectProgress_ = 0.0;
    QString collectMessage_;
    bool collectFailed_ = false;
    QString collectedFile_;
    QVariantList cloudFolders_;
    bool scanningCloudFolders_ = false;
    std::uint64_t cloudScanRequest_ = 0;
    std::stop_source collectStop_;
    std::atomic<bool> playing_{false};

    bool shutDown_ = false;
    QThreadPool checker_;   // Single thread each, so that a slow disk does not hold up the others
    QThreadPool searcher_;
    QThreadPool collector_;
};

} // namespace cutpro::app
