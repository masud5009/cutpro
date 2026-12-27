#pragma once

#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/jobs/memory_budget_manager.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <vector>

namespace cutpro::app {

// Central project lifecycle, Undo/Redo `CommandStack`, lock-free `SequenceSnapshotPublisher`,
// `MemoryBudgetManager`, and off-UI-thread atomic autosave / crash-recovery controller.
class ProjectController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString projectName READ projectName WRITE setProjectName NOTIFY projectMetaChanged)
    Q_PROPERTY(QString currentFilePath READ currentFilePath NOTIFY projectMetaChanged)
    Q_PROPERTY(bool isDirty READ isDirty NOTIFY undoRedoChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY undoRedoChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY undoRedoChanged)
    Q_PROPERTY(QString undoDescription READ undoDescription NOTIFY undoRedoChanged)
    Q_PROPERTY(QString redoDescription READ redoDescription NOTIFY undoRedoChanged)
    Q_PROPERTY(bool hasRecoveryAvailable READ hasRecoveryAvailable NOTIFY recoveryStateChanged)
    Q_PROPERTY(QString recoveryFilePath READ recoveryFilePath NOTIFY recoveryStateChanged)
    Q_PROPERTY(bool isFileIoBusy READ isFileIoBusy NOTIFY fileIoStateChanged)
    Q_PROPERTY(QString fileIoText READ fileIoText NOTIFY fileIoStateChanged)
    Q_PROPERTY(QString memoryProfileText READ memoryProfileText CONSTANT)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(QString activeSequenceId READ activeSequenceIdString NOTIFY activeSequenceChanged)
    Q_PROPERTY(QString activeSequenceName READ activeSequenceName NOTIFY sequenceTabsChanged)
    Q_PROPERTY(QVariantList sequenceTabs READ sequenceTabs NOTIFY sequenceTabsChanged)
    Q_PROPERTY(QVariantList allSequences READ allSequences NOTIFY sequenceTabsChanged)

    // Sequence Canvas, Aspect Ratio, Background & Video Cover Properties
    Q_PROPERTY(int sequenceWidth READ sequenceWidth NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(int sequenceHeight READ sequenceHeight NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(QString sequenceAspectLabel READ sequenceAspectLabel NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(QString canvasSummaryText READ canvasSummaryText NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(int defaultScalingMode READ defaultScalingMode WRITE setDefaultScalingMode NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(int canvasBackgroundMode READ canvasBackgroundMode WRITE setCanvasBackgroundMode NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(QString canvasBackgroundColor READ canvasBackgroundColor WRITE setCanvasBackgroundColor NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(double canvasBlurStrength READ canvasBlurStrength WRITE setCanvasBlurStrength NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(double canvasBackdropDarken READ canvasBackdropDarken WRITE setCanvasBackdropDarken NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(bool hasCoverFrame READ hasCoverFrame NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(double coverFrameSeconds READ coverFrameSeconds NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(QString coverFrameTimecode READ coverFrameTimecode NOTIFY sequenceCanvasChanged)
    Q_PROPERTY(QVariantList canvasPresets READ canvasPresets CONSTANT)

public:
    explicit ProjectController(std::filesystem::path appDataRoot = {}, QObject* parent = nullptr);
    ~ProjectController() override;

    [[nodiscard]] const core::Project& project() const noexcept { return project_; }
    [[nodiscard]] core::SequenceId activeSequenceId() const noexcept;
    [[nodiscard]] const core::Sequence* activeSequence() const noexcept;
    [[nodiscard]] const core::SequenceSnapshotPublisher& snapshotPublisher() const noexcept {
        return snapshotPublisher_;
    }
    [[nodiscard]] const core::MemoryBudgetManager& memoryBudgetManager() const noexcept {
        return memoryBudgets_;
    }
    [[nodiscard]] const std::filesystem::path& appDataRoot() const noexcept { return appDataRoot_; }
    [[nodiscard]] bool usesDefaultAppDataRoot() const noexcept { return usesDefaultAppDataRoot_; }
    static constexpr int kMaxAutosaveHistory = 5;

    [[nodiscard]] std::filesystem::path autosaveFilePath() const;
    [[nodiscard]] std::filesystem::path autosaveBackupPath(int index) const;
    [[nodiscard]] std::filesystem::path sessionAutosaveBackupPath(int index) const;

    // Executes an undoable command on `project_`, republishes `SequenceSnapshot`, and emits signals.
    bool executeCommand(std::unique_ptr<core::ICommand> command);

    // Updates non-undoable background cache state (e.g. proxy status/path) on an existing asset
    // and republishes `SequenceSnapshot` without polluting the user's Undo stack.
    bool updateAssetProxyInfo(const core::AssetId& assetId, const core::ProxyInfo& proxyInfo);
    // For files that the app makes itself and had to make again
    bool updateAssetFile(const core::AssetId& assetId, const std::filesystem::path& file);

    // Replaces the active project with a newly instantiated template project (clean undo/dirty state).
    void loadInstantiatedProject(core::Project project, const QString& statusMsg);

    [[nodiscard]] QString projectName() const;
    void setProjectName(const QString& name);

    [[nodiscard]] QString currentFilePath() const;
    [[nodiscard]] bool isDirty() const noexcept { return commandStack_.isDirty(); }
    [[nodiscard]] bool canUndo() const noexcept { return commandStack_.canUndo(); }
    [[nodiscard]] bool canRedo() const noexcept { return commandStack_.canRedo(); }
    [[nodiscard]] QString undoDescription() const;
    [[nodiscard]] QString redoDescription() const;
    [[nodiscard]] bool hasRecoveryAvailable() const noexcept { return hasRecovery_; }
    [[nodiscard]] QString recoveryFilePath() const;
    [[nodiscard]] bool isFileIoBusy() const noexcept { return fileIoBusy_; }
    [[nodiscard]] QString fileIoText() const { return fileIoText_; }
    [[nodiscard]] QString memoryProfileText() const;
    [[nodiscard]] QString statusMessage() const { return statusMessage_; }
    [[nodiscard]] QString activeSequenceIdString() const;
    [[nodiscard]] QString activeSequenceName() const;
    [[nodiscard]] QVariantList sequenceTabs() const;
    [[nodiscard]] QVariantList allSequences() const;

    [[nodiscard]] int sequenceWidth() const;
    [[nodiscard]] int sequenceHeight() const;
    [[nodiscard]] QString sequenceAspectLabel() const;
    [[nodiscard]] QString canvasSummaryText() const;
    [[nodiscard]] int defaultScalingMode() const;
    void setDefaultScalingMode(int modeCode);
    [[nodiscard]] int canvasBackgroundMode() const;
    void setCanvasBackgroundMode(int modeCode);
    [[nodiscard]] QString canvasBackgroundColor() const;
    void setCanvasBackgroundColor(const QString& hexColor);
    [[nodiscard]] double canvasBlurStrength() const;
    void setCanvasBlurStrength(double strength01);
    [[nodiscard]] double canvasBackdropDarken() const;
    void setCanvasBackdropDarken(double darken01);
    [[nodiscard]] bool hasCoverFrame() const;
    [[nodiscard]] double coverFrameSeconds() const;
    [[nodiscard]] QString coverFrameTimecode() const;
    [[nodiscard]] QVariantList canvasPresets() const;

    Q_INVOKABLE bool applyCanvasPreset(const QString& presetId);
    Q_INVOKABLE bool setCustomCanvasSize(int width,
                                         int height,
                                         const QString& aspectLabel = QString());
    Q_INVOKABLE void beginCanvasSettingsDrag();
    Q_INVOKABLE void endCanvasSettingsDrag();
    Q_INVOKABLE bool setCoverFrameSeconds(double seconds);
    Q_INVOKABLE bool clearCoverFrame();
    bool setCoverFrameTime(const core::RationalTime& timestamp);

    void setStatusMessage(const QString& msg);

    // Tabbed multi-sequence management (Step 4.5)
    Q_INVOKABLE bool switchActiveSequence(const QString& sequenceId);
    Q_INVOKABLE bool openSequenceTab(const QString& sequenceId, bool makeActive = true);
    Q_INVOKABLE QString createNewSequence(const QString& name = QString());
    Q_INVOKABLE bool renameSequence(const QString& sequenceId, const QString& newName);
    Q_INVOKABLE bool closeSequenceTab(const QString& sequenceId);
    Q_INVOKABLE bool deleteSequence(const QString& sequenceId);

    Q_INVOKABLE void newProject(const QString& name = QStringLiteral("Untitled Project"));
    Q_INVOKABLE void newProjectWithPreset(const QString& name, const QString& canvasPresetId);
    Q_INVOKABLE bool openProjectUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool openProjectPath(const QString& filePath);
    Q_INVOKABLE bool saveProject();
    Q_INVOKABLE bool saveProjectAsUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool saveProjectAsPath(const QString& filePath);

    // Off-UI-thread async open/save (keeps atomic temp+replace semantics and emits progress signals).
    Q_INVOKABLE bool openProjectUrlAsync(const QUrl& fileUrl);
    Q_INVOKABLE bool openProjectAsync(const QString& filePath);
    Q_INVOKABLE bool saveProjectAsync();
    Q_INVOKABLE bool saveProjectAsUrlAsync(const QUrl& fileUrl);
    Q_INVOKABLE bool saveProjectAsAsync(const QString& filePath);

    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    Q_INVOKABLE bool recoverFromAutosave();
    Q_INVOKABLE void discardRecovery();

    // Triggers an off-thread autosave pass if dirty; `waitForCompletion` used in deterministic tests.
    void triggerAutosave(bool waitForCompletion = false);

Q_SIGNALS:
    void projectReset();
    void projectMutated();
    void projectMetaChanged();
    void projectFileRecorded(const QString& filePath,
                             const QString& projectName,
                             int width,
                             int height,
                             const QString& aspectLabel,
                             double durationSeconds);
    void undoRedoChanged();
    void snapshotPublished(quint64 version);
    void recoveryStateChanged();
    void fileIoStateChanged();
    void fileIoFinished(const QString& operation, bool success, const QString& errorMessage);
    void statusMessageChanged();
    void activeSequenceChanged();
    void sequenceTabsChanged();
    void sequenceCanvasChanged();

private:
    static core::Project createDefaultStarterProject(const std::string& title);
    void resetOpenTabsFromProject();
    void syncOpenSequenceTabs(const core::SequenceId& previousActive);
    void republishSnapshot();
    void checkRecoveryOnDisk(bool isStartup = false);
    void removeSessionAutosavesOnDisk();
    void removeAutosaveFileOnDisk();
    void applyLoadedProject(core::Project loaded, const std::filesystem::path& fsPath);
    void finalizeSavedProject(const std::filesystem::path& fsPath, std::uint64_t savedRevision);
    void autosaveWorkerLoop(std::stop_token stopToken);
    void fileIoWorkerLoop(std::stop_token stopToken);

    std::filesystem::path appDataRoot_;
    bool usesDefaultAppDataRoot_ = false;
    std::filesystem::path currentProjectPath_;
    core::MemoryBudgetManager memoryBudgets_;
    core::Project project_;
    core::CommandStack commandStack_{200};
    core::SequenceSnapshotPublisher snapshotPublisher_;
    std::vector<core::SequenceId> openSequenceTabs_;
    std::uint64_t nextNewSeqCounter_ = 2;
    std::uint64_t canvasDragEpoch_ = 1;
    std::uint64_t editRevision_ = 0;

    bool hasRecovery_ = false;
    bool recoveryRecoveredPendingSave_ = false;
    std::atomic<bool> protectLegacyRecovery_{false};
    bool fileIoBusy_ = false;
    QString fileIoText_;
    QString statusMessage_;
    QTimer autosaveTimer_;

    // Off-UI-thread atomic autosave worker
    std::mutex autosaveMutex_;
    std::condition_variable autosaveCv_;
    std::optional<core::Project> pendingAutosaveSnapshot_;
    std::uint64_t autosaveRequestSeq_ = 0;
    std::uint64_t autosaveCompletedSeq_ = 0;
    std::jthread autosaveWorker_;

    // Dedicated off-UI-thread project Open / Save worker
    struct FileIoJob {
        enum class Kind { Open, Save };
        Kind kind = Kind::Open;
        std::filesystem::path path;
        std::optional<core::Project> snapshot;
        std::uint64_t editRevision = 0;
    };
    std::mutex fileIoMutex_;
    std::condition_variable fileIoCv_;
    std::optional<FileIoJob> pendingFileIoJob_;
    std::jthread fileIoWorker_;
};

} // namespace cutpro::app
