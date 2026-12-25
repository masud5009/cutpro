#pragma once

#include "controllers/export_controller.h"
#include "controllers/performance_controller.h"
#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"

#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/presets/export_preset_registry.h>
#include <cutpro/export/queue/export_queue_store.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace cutpro::app {

// Background Export Queue Controller:
// - Freezes project, sequence, range, and settings per queued entry so live edits never mutate waiting jobs.
// - Supports queueing single exports and multi-preset batches (e.g. 1080p, 9:16, audio-only) at once.
// - Enforces single-export execution, unique output paths, explicit overwrite consent, atomic temp-to-final
//   publishing, pre-start disk-space checks, playback throttling, and low-memory waiting.
// - Persists waiting/interrupted entries to `<appDataRoot>/export_queue.json` off-UI-thread and offers
//   them on next launch without auto-starting.
class ExportQueueController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList items READ items NOTIFY itemsChanged)
    Q_PROPERTY(QVariantList batchPresets READ batchPresets CONSTANT)
    Q_PROPERTY(bool isLoaded READ isLoaded NOTIFY stateChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY itemsChanged)
    Q_PROPERTY(int waitingCount READ waitingCount NOTIFY itemsChanged)
    Q_PROPERTY(int completedCount READ completedCount NOTIFY itemsChanged)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY itemsChanged)
    Q_PROPERTY(int interruptedCount READ interruptedCount NOTIFY itemsChanged)
    Q_PROPERTY(bool isWorking READ isWorking NOTIFY stateChanged)
    Q_PROPERTY(bool isPaused READ isPaused NOTIFY stateChanged)
    Q_PROPERTY(bool pausingAfterCurrent READ pausingAfterCurrent NOTIFY stateChanged)
    Q_PROPERTY(bool waitingForMemory READ waitingForMemory NOTIFY stateChanged)
    Q_PROPERTY(bool throttledForPlayback READ throttledForPlayback NOTIFY stateChanged)
    Q_PROPERTY(double currentProgress READ currentProgress NOTIFY progressChanged)
    Q_PROPERTY(QString headerStatusText READ headerStatusText NOTIFY stateChanged)
    Q_PROPERTY(QString message READ message NOTIFY stateChanged)
    Q_PROPERTY(bool messageIsError READ messageIsError NOTIFY stateChanged)
    Q_PROPERTY(bool hasOverwriteConflict READ hasOverwriteConflict NOTIFY conflictChanged)
    Q_PROPERTY(QStringList conflictFiles READ conflictFiles NOTIFY conflictChanged)
    Q_PROPERTY(bool hasSavedQueuePrompt READ hasSavedQueuePrompt NOTIFY stateChanged)
    Q_PROPERTY(QString savedQueuePromptText READ savedQueuePromptText NOTIFY stateChanged)
    Q_PROPERTY(QString damagedQueueNotice READ damagedQueueNotice NOTIFY stateChanged)
    // 0 = Do nothing, 1 = Play a short sound (never computer shutdown)
    Q_PROPERTY(int afterFinishAction READ afterFinishAction WRITE setAfterFinishAction NOTIFY stateChanged)

public:
    ExportQueueController(ProjectController& projectController,
                          PlaybackController& playbackController,
                          ExportController& exportController,
                          PerformanceController& performanceController,
                          QObject* parent = nullptr);
    ~ExportQueueController() override;

    [[nodiscard]] QVariantList items() const;
    [[nodiscard]] QVariantList batchPresets() const;

    [[nodiscard]] bool isLoaded() const noexcept { return loaded_; }
    [[nodiscard]] int totalCount() const noexcept { return static_cast<int>(entries_.size()); }
    [[nodiscard]] int waitingCount() const noexcept;
    [[nodiscard]] int completedCount() const noexcept;
    [[nodiscard]] int failedCount() const noexcept;
    [[nodiscard]] int interruptedCount() const noexcept;

    [[nodiscard]] bool isWorking() const noexcept { return !workingId_.empty(); }
    [[nodiscard]] bool isPaused() const noexcept { return isPaused_; }
    [[nodiscard]] bool pausingAfterCurrent() const noexcept {
        return isPaused_ && !workingId_.empty();
    }
    [[nodiscard]] bool waitingForMemory() const noexcept { return waitingForMemory_; }
    [[nodiscard]] bool throttledForPlayback() const noexcept {
        return !workingId_.empty() && playbackController_.isPlaying();
    }
    [[nodiscard]] double currentProgress() const noexcept { return currentProgress_; }
    [[nodiscard]] QString headerStatusText() const;
    [[nodiscard]] const QString& message() const noexcept { return message_; }
    [[nodiscard]] bool messageIsError() const noexcept { return messageIsError_; }
    [[nodiscard]] bool hasOverwriteConflict() const noexcept { return hasOverwriteConflict_; }
    [[nodiscard]] const QStringList& conflictFiles() const noexcept { return conflictFiles_; }
    [[nodiscard]] bool hasSavedQueuePrompt() const noexcept { return hasSavedQueuePrompt_; }
    [[nodiscard]] QString savedQueuePromptText() const;
    [[nodiscard]] const QString& damagedQueueNotice() const noexcept { return damagedQueueNotice_; }

    [[nodiscard]] int afterFinishAction() const noexcept {
        return static_cast<int>(afterFinish_);
    }
    void setAfterFinishAction(int action);

    void setBusyCheck(std::function<bool()> busy) { otherJob_ = std::move(busy); }
    void notifyExternalBusyChanged();

    // Path reservation queries (shared with ExportController)
    [[nodiscard]] bool hasReservedPath(const std::filesystem::path& candidate) const;
    Q_INVOKABLE bool isPathInQueue(const QString& filePath) const;
    Q_INVOKABLE QString nextFreePath(const QString& desiredPath) const;
    Q_INVOKABLE QString urlToLocalPath(const QUrl& url) const;
    Q_INVOKABLE bool fileExistsOnDisk(const QString& filePath) const;

    // Single-entry enqueue from ExportController's current choices
    Q_INVOKABLE bool addCurrentFromExporter(bool allowOverwrite = false);

    // Multi-preset batch preview and enqueue
    Q_INVOKABLE QString defaultBatchFolder() const;
    Q_INVOKABLE QString defaultBatchBaseName() const;
    Q_INVOKABLE QVariantList previewPresetBatch(const QStringList& presetIds,
                                                const QString& folderPath,
                                                const QString& baseName,
                                                bool adaptUpright = true,
                                                bool autoRenameExisting = false) const;
    Q_INVOKABLE int addPresetBatch(const QStringList& presetIds,
                                   const QString& folderPath = QString(),
                                   const QString& baseName = QString(),
                                   bool allowOverwrite = false,
                                   bool adaptUpright = true,
                                   bool autoRenameExisting = false);

    // Queue & item controls
    Q_INVOKABLE void pauseQueue();
    Q_INVOKABLE void continueQueue();
    Q_INVOKABLE bool moveUp(const QString& id);
    Q_INVOKABLE bool moveDown(const QString& id);
    Q_INVOKABLE bool removeItem(const QString& id);
    Q_INVOKABLE bool cancelItem(const QString& id);
    Q_INVOKABLE void cancelCurrent();
    Q_INVOKABLE bool retryItem(const QString& id, bool allowOverwrite = false);
    Q_INVOKABLE int retryAllFailed(bool allowOverwrite = false);
    Q_INVOKABLE void retryInterruptedAndContinue();

    Q_INVOKABLE void clearOverwriteConflict();
    Q_INVOKABLE void clearMessage();
    Q_INVOKABLE void dismissSavedQueuePrompt();
    Q_INVOKABLE void clearSavedQueue();
    Q_INVOKABLE void dismissDamagedNotice();
    Q_INVOKABLE void clearFinished();
    Q_INVOKABLE void clearAll();
    Q_INVOKABLE void interruptForAppClose();

    // Testing hooks
    void setFreeSpaceReaderForTesting(
        std::function<std::optional<std::uint64_t>(const std::filesystem::path&)> reader) {
        freeSpaceReader_ = std::move(reader);
    }
    void setThrottleSleepMsForTesting(int sleepMs) { throttleSleepMs_ = sleepMs; }
    void setSoundCallbackForTesting(std::function<void()> cb) {
        soundCallbackForTesting_ = std::move(cb);
    }
    [[nodiscard]] int completionSoundCount() const noexcept {
        return completionSoundCount_.load(std::memory_order_acquire);
    }
    void waitForPersistence();

    void shutdown();

Q_SIGNALS:
    void itemsChanged();
    void stateChanged();
    void progressChanged();
    void conflictChanged();
    void entryFinished(const QString& id, bool succeeded, const QString& outputPath, const QString& message);
    void queueFinished();

private:
    [[nodiscard]] export_engine::ExportQueueEntry* findEntry(std::string_view id);
    [[nodiscard]] const export_engine::ExportQueueEntry* findEntry(std::string_view id) const;
    [[nodiscard]] std::optional<std::size_t> indexOfEntry(std::string_view id) const;
    [[nodiscard]] std::vector<std::filesystem::path> reservedPaths() const;
    [[nodiscard]] std::optional<core::TimeRange> currentExporterRange(
        const core::Sequence& seq) const;
    [[nodiscard]] bool isMemoryLow() const noexcept;

    void applyLoadedQueue(export_engine::ExportQueueLoadResult loaded);
    void scheduleSave();
    void tryStartNext();
    void onSessionProgress(const std::string& entryId,
                           const export_engine::ExportProgress& prog);
    void onSessionComplete(const std::string& entryId,
                           core::Result<export_engine::ExportResult> result);
    void setFeedback(const QString& text, bool isError);
    void triggerCompletionSound();
    void stopCompletionSound();

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    ExportController& exportController_;
    PerformanceController& performanceController_;

    export_engine::ExportPresetRegistry presetRegistry_;
    std::filesystem::path queueFilePath_;
    std::unique_ptr<export_engine::ExportSession> session_;

    std::vector<export_engine::ExportQueueEntry> entries_;
    export_engine::ExportQueueFinishAction afterFinish_ =
        export_engine::ExportQueueFinishAction::DoNothing;
    std::uint64_t nextEntryCounter_ = 1;

    bool loaded_ = false;
    bool shutDown_ = false;
    bool interruptingForClose_ = false;
    bool isPaused_ = false;
    bool waitingForMemory_ = false;
    bool hasSavedQueuePrompt_ = false;
    bool ranAnyInCurrentRun_ = false;

    std::string workingId_;
    std::string cancellingId_;
    double currentProgress_ = 0.0;

    QString message_;
    bool messageIsError_ = false;
    bool hasOverwriteConflict_ = false;
    QStringList conflictFiles_;
    QString damagedQueueNotice_;

    std::function<bool()> otherJob_;
    std::function<std::optional<std::uint64_t>(const std::filesystem::path&)> freeSpaceReader_;
    int throttleSleepMs_ = 20;
    std::function<void()> soundCallbackForTesting_;
    std::atomic<int> completionSoundCount_{0};

    QThreadPool ioWorker_;
    std::jthread soundWorker_;
};

} // namespace cutpro::app
