#include "controllers/project_controller.h"

#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <QStandardPaths>

#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path qStringToFsPath(const QString& str) {
    const QByteArray u8 = str.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString fsPathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] QString stdStrToQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

} // namespace

ProjectController::ProjectController(std::filesystem::path appDataRoot, QObject* parent)
    : QObject(parent),
      appDataRoot_(std::move(appDataRoot)),
      project_(createDefaultStarterProject("Untitled Project")),
      statusMessage_(QStringLiteral("Ready")),
      autosaveWorker_([this](std::stop_token st) { autosaveWorkerLoop(std::move(st)); }) {
    if (appDataRoot_.empty()) {
        const QString baseDir =
            QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        appDataRoot_ = qStringToFsPath(baseDir.isEmpty() ? QStringLiteral("./cutpro_data") : baseDir);
    }

    std::error_code ec;
    std::filesystem::create_directories(appDataRoot_ / "autosave", ec);

    republishSnapshot();
    checkRecoveryOnDisk();

    autosaveTimer_.setInterval(30000); // 30-second periodic off-thread autosave
    connect(&autosaveTimer_, &QTimer::timeout, this, [this]() { triggerAutosave(false); });
    autosaveTimer_.start();
}

ProjectController::~ProjectController() {
    autosaveTimer_.stop();
    autosaveWorker_.request_stop();
    autosaveCv_.notify_all();
}

core::Project ProjectController::createDefaultStarterProject(const std::string& title) {
    core::Project p;
    p.schemaVersion = 1;
    p.name = title.empty() ? "Untitled Project" : title;

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_main"};
    seq.name = "Main Sequence";
    seq.frameRate = core::kRate30;
    seq.width = 1920;
    seq.height = 1080;
    seq.sampleRate = 48000;
    seq.colorSpace = core::ColorSpace::bt709Limited();

    auto makeTrack = [](const char* id, const char* name, core::TrackType type, bool magnetic) {
        core::Track t;
        t.id = core::TrackId{id};
        t.name = name;
        t.type = type;
        t.magnetic = magnetic;
        t.syncLock = true;
        t.visible = true;
        return t;
    };

    // Ordered bottom-to-top for video compositing (`v1` primary track, `v2` overlay track),
    // followed by audio tracks (`a1`, `a2`).
    seq.tracks.push_back(makeTrack("v1", "V1  •  Main Video", core::TrackType::Video, false));
    seq.tracks.push_back(makeTrack("v2", "V2  •  Overlay", core::TrackType::Video, false));
    seq.tracks.push_back(makeTrack("a1", "A1  •  Main Audio", core::TrackType::Audio, false));
    seq.tracks.push_back(makeTrack("a2", "A2  •  Music / SFX", core::TrackType::Audio, false));

    p.activeSequenceId = seq.id;
    p.sequences.emplace(seq.id, std::move(seq));
    return p;
}

core::SequenceId ProjectController::activeSequenceId() const noexcept {
    if (project_.activeSequenceId.has_value()) {
        return *project_.activeSequenceId;
    }
    if (!project_.sequences.empty()) {
        return project_.sequences.begin()->first;
    }
    return core::SequenceId{"seq_main"};
}

const core::Sequence* ProjectController::activeSequence() const noexcept {
    const auto it = project_.sequences.find(activeSequenceId());
    return (it != project_.sequences.end()) ? &it->second : nullptr;
}

std::filesystem::path ProjectController::autosaveFilePath() const {
    return appDataRoot_ / "autosave" / "recovery_latest.cutpro";
}

void ProjectController::republishSnapshot() {
    const auto pubRes = snapshotPublisher_.publish(project_, activeSequenceId());
    if (pubRes) {
        Q_EMIT snapshotPublished(static_cast<quint64>(pubRes.value()->version()));
    }
}

bool ProjectController::executeCommand(std::unique_ptr<core::ICommand> command) {
    if (!command) {
        return false;
    }
    const auto res = commandStack_.execute(std::move(command), project_);
    if (!res) {
        setStatusMessage(QStringLiteral("Edit blocked: ") + stdStrToQString(res.error().message));
        return false;
    }
    republishSnapshot();
    Q_EMIT projectMutated();
    Q_EMIT undoRedoChanged();
    return true;
}

bool ProjectController::updateAssetProxyInfo(const core::AssetId& assetId,
                                             const core::ProxyInfo& proxyInfo) {
    const auto it = project_.assets.find(assetId);
    if (it == project_.assets.end()) {
        return false;
    }
    it->second.proxy = proxyInfo;
    republishSnapshot();
    Q_EMIT projectMutated();
    return true;
}

void ProjectController::loadInstantiatedProject(core::Project project, const QString& statusMsg) {
    project_ = std::move(project);
    currentProjectPath_.clear();
    commandStack_.clear();
    commandStack_.markSaved();
    removeAutosaveFileOnDisk();

    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    setStatusMessage(statusMsg);
}

QString ProjectController::projectName() const {
    return stdStrToQString(project_.name);
}

void ProjectController::setProjectName(const QString& name) {
    const std::string trimmed = name.trimmed().toStdString();
    if (trimmed.empty() || trimmed == project_.name) {
        return;
    }
    project_.name = trimmed;
    Q_EMIT projectMetaChanged();
}

QString ProjectController::currentFilePath() const {
    return fsPathToQString(currentProjectPath_);
}

QString ProjectController::undoDescription() const {
    return stdStrToQString(commandStack_.undoDescription());
}

QString ProjectController::redoDescription() const {
    return stdStrToQString(commandStack_.redoDescription());
}

QString ProjectController::recoveryFilePath() const {
    return hasRecovery_ ? fsPathToQString(autosaveFilePath()) : QString();
}

QString ProjectController::memoryProfileText() const {
    const auto b = memoryBudgets_.currentBudgets();
    const auto frameMb = b.frameCacheMaxBytes / (1024ULL * 1024ULL);
    const auto gpuMb = b.gpuTexturePoolMaxBytes / (1024ULL * 1024ULL);
    return QStringLiteral("%1 (%2 MB NV12 / %3 MB RHI)")
        .arg(b.profile == core::MemoryProfile::Low8GB ? QStringLiteral("8GB Low-RAM")
                                                      : QStringLiteral("16GB+ Standard"))
        .arg(frameMb)
        .arg(gpuMb);
}

void ProjectController::setStatusMessage(const QString& msg) {
    if (statusMessage_ != msg) {
        statusMessage_ = msg;
        Q_EMIT statusMessageChanged();
    }
}

void ProjectController::newProject(const QString& name) {
    const std::string stdName =
        name.trimmed().isEmpty() ? "Untitled Project" : name.trimmed().toStdString();
    project_ = createDefaultStarterProject(stdName);
    currentProjectPath_.clear();
    commandStack_.clear();
    commandStack_.markSaved();
    removeAutosaveFileOnDisk();

    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    setStatusMessage(QStringLiteral("Created new project"));
}

bool ProjectController::openProjectUrl(const QUrl& fileUrl) {
    return openProjectPath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool ProjectController::openProjectPath(const QString& filePath) {
    const std::filesystem::path fsPath = qStringToFsPath(filePath);
    const auto loaded = core::loadProjectFromFile(fsPath);
    if (!loaded) {
        setStatusMessage(QStringLiteral("Failed to open project: ") +
                         stdStrToQString(loaded.error().message));
        return false;
    }

    project_ = std::move(loaded.value());
    currentProjectPath_ = fsPath;
    commandStack_.clear();
    commandStack_.markSaved();

    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    setStatusMessage(QStringLiteral("Opened ") + fsPathToQString(fsPath.filename()));
    return true;
}

bool ProjectController::saveProject() {
    if (currentProjectPath_.empty()) {
        return false;
    }
    return saveProjectAsPath(fsPathToQString(currentProjectPath_));
}

bool ProjectController::saveProjectAsUrl(const QUrl& fileUrl) {
    return saveProjectAsPath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool ProjectController::saveProjectAsPath(const QString& filePath) {
    std::filesystem::path fsPath = qStringToFsPath(filePath);
    if (fsPath.empty()) {
        return false;
    }
    if (!fsPath.has_extension()) {
        fsPath.replace_extension(".cutpro");
    }

    const auto saveRes = core::saveProjectToFile(project_, fsPath);
    if (!saveRes) {
        setStatusMessage(QStringLiteral("Save failed: ") + stdStrToQString(saveRes.error().message));
        return false;
    }

    currentProjectPath_ = fsPath;
    commandStack_.markSaved();
    removeAutosaveFileOnDisk();

    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    setStatusMessage(QStringLiteral("Saved ") + fsPathToQString(fsPath.filename()));
    return true;
}

void ProjectController::undo() {
    if (!commandStack_.canUndo()) {
        return;
    }
    const auto desc = undoDescription();
    if (commandStack_.undo(project_)) {
        republishSnapshot();
        Q_EMIT projectMutated();
        Q_EMIT undoRedoChanged();
        setStatusMessage(QStringLiteral("Undo: ") + desc);
    }
}

void ProjectController::redo() {
    if (!commandStack_.canRedo()) {
        return;
    }
    const auto desc = redoDescription();
    if (commandStack_.redo(project_)) {
        republishSnapshot();
        Q_EMIT projectMutated();
        Q_EMIT undoRedoChanged();
        setStatusMessage(QStringLiteral("Redo: ") + desc);
    }
}

void ProjectController::checkRecoveryOnDisk() {
    std::error_code ec;
    const bool exists = std::filesystem::exists(autosaveFilePath(), ec) && !ec;
    if (hasRecovery_ != exists) {
        hasRecovery_ = exists;
        Q_EMIT recoveryStateChanged();
    }
}

void ProjectController::removeAutosaveFileOnDisk() {
    std::error_code ec;
    std::filesystem::remove(autosaveFilePath(), ec);
    if (hasRecovery_) {
        hasRecovery_ = false;
        Q_EMIT recoveryStateChanged();
    }
}

bool ProjectController::recoverFromAutosave() {
    const std::filesystem::path recPath = autosaveFilePath();
    const auto loaded = core::loadProjectFromFile(recPath);
    if (!loaded) {
        setStatusMessage(QStringLiteral("Autosave recovery failed: ") +
                         stdStrToQString(loaded.error().message));
        return false;
    }

    project_ = std::move(loaded.value());
    currentProjectPath_.clear();
    commandStack_.clear();
    // Execute a no-op / mark dirty or keep recovered state ready for user Save As
    removeAutosaveFileOnDisk();
    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    setStatusMessage(QStringLiteral("Recovered unsaved session from autosave"));
    return true;
}

void ProjectController::discardRecovery() {
    removeAutosaveFileOnDisk();
    setStatusMessage(QStringLiteral("Discarded autosave recovery file"));
}

void ProjectController::triggerAutosave(bool waitForCompletion) {
    if (!isDirty()) {
        return;
    }

    std::uint64_t targetSeq = 0;
    {
        std::scoped_lock lock(autosaveMutex_);
        pendingAutosaveSnapshot_ = project_; // Fast in-memory copy; disk I/O runs off-thread
        targetSeq = ++autosaveRequestSeq_;
    }
    autosaveCv_.notify_all();

    if (waitForCompletion) {
        std::unique_lock lock(autosaveMutex_);
        autosaveCv_.wait_for(lock, std::chrono::seconds(5), [&]() {
            return autosaveCompletedSeq_ >= targetSeq;
        });
        checkRecoveryOnDisk();
    }
}

void ProjectController::autosaveWorkerLoop(std::stop_token stopToken) {
    while (!stopToken.stop_requested()) {
        std::optional<core::Project> snapToSave;
        std::uint64_t seq = 0;
        {
            std::unique_lock lock(autosaveMutex_);
            autosaveCv_.wait(lock, [&]() {
                return stopToken.stop_requested() || pendingAutosaveSnapshot_.has_value();
            });
            if (stopToken.stop_requested()) {
                return;
            }
            snapToSave = std::move(pendingAutosaveSnapshot_);
            pendingAutosaveSnapshot_.reset();
            seq = autosaveRequestSeq_;
        }

        if (snapToSave.has_value()) {
            (void)core::saveProjectToFile(*snapToSave, autosaveFilePath());
            {
                std::scoped_lock lock(autosaveMutex_);
                autosaveCompletedSeq_ = std::max(autosaveCompletedSeq_, seq);
            }
            autosaveCv_.notify_all();
        }
    }
}

} // namespace cutpro::app
