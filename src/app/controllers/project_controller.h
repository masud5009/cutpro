#pragma once

#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/jobs/memory_budget_manager.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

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
    Q_PROPERTY(QString memoryProfileText READ memoryProfileText CONSTANT)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)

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
    [[nodiscard]] std::filesystem::path autosaveFilePath() const;

    // Executes an undoable command on `project_`, republishes `SequenceSnapshot`, and emits signals.
    bool executeCommand(std::unique_ptr<core::ICommand> command);

    // Updates non-undoable background cache state (e.g. proxy status/path) on an existing asset
    // and republishes `SequenceSnapshot` without polluting the user's Undo stack.
    bool updateAssetProxyInfo(const core::AssetId& assetId, const core::ProxyInfo& proxyInfo);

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
    [[nodiscard]] QString memoryProfileText() const;
    [[nodiscard]] QString statusMessage() const { return statusMessage_; }

    void setStatusMessage(const QString& msg);

    Q_INVOKABLE void newProject(const QString& name = QStringLiteral("Untitled Project"));
    Q_INVOKABLE bool openProjectUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool openProjectPath(const QString& filePath);
    Q_INVOKABLE bool saveProject();
    Q_INVOKABLE bool saveProjectAsUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool saveProjectAsPath(const QString& filePath);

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
    void undoRedoChanged();
    void snapshotPublished(quint64 version);
    void recoveryStateChanged();
    void statusMessageChanged();

private:
    static core::Project createDefaultStarterProject(const std::string& title);
    void republishSnapshot();
    void checkRecoveryOnDisk();
    void removeAutosaveFileOnDisk();
    void autosaveWorkerLoop(std::stop_token stopToken);

    std::filesystem::path appDataRoot_;
    std::filesystem::path currentProjectPath_;
    core::MemoryBudgetManager memoryBudgets_;
    core::Project project_;
    core::CommandStack commandStack_{200};
    core::SequenceSnapshotPublisher snapshotPublisher_;

    bool hasRecovery_ = false;
    QString statusMessage_;
    QTimer autosaveTimer_;

    // Off-UI-thread atomic autosave worker
    std::mutex autosaveMutex_;
    std::condition_variable autosaveCv_;
    std::optional<core::Project> pendingAutosaveSnapshot_;
    std::uint64_t autosaveRequestSeq_ = 0;
    std::uint64_t autosaveCompletedSeq_ = 0;
    std::jthread autosaveWorker_;
};

} // namespace cutpro::app
