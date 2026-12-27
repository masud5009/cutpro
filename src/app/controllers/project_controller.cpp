#include "controllers/project_controller.h"

#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/sequence_settings_commands.h>
#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <QColor>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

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
      autosaveWorker_([this](std::stop_token st) { autosaveWorkerLoop(std::move(st)); }),
      fileIoWorker_([this](std::stop_token st) { fileIoWorkerLoop(std::move(st)); }) {
    if (appDataRoot_.empty()) {
        usesDefaultAppDataRoot_ = true;
        const QString baseDir =
            QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        appDataRoot_ = qStringToFsPath(baseDir.isEmpty() ? QStringLiteral("./cutpro_data") : baseDir);
    }

    std::error_code ec;
    std::filesystem::create_directories(appDataRoot_ / "autosave", ec);

    resetOpenTabsFromProject();
    republishSnapshot();
    checkRecoveryOnDisk(true);

    autosaveTimer_.setInterval(30000); // 30-second periodic off-thread autosave
    connect(&autosaveTimer_, &QTimer::timeout, this, [this]() { triggerAutosave(false); });
    autosaveTimer_.start();
}

ProjectController::~ProjectController() {
    autosaveTimer_.stop();
    fileIoWorker_.request_stop();
    fileIoCv_.notify_all();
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
    if (project_.activeSequenceId.has_value() &&
        project_.sequences.contains(*project_.activeSequenceId)) {
        return *project_.activeSequenceId;
    }
    if (!project_.sequences.empty()) {
        return project_.sequences.begin()->first;
    }
    return core::SequenceId{"seq_main"};
}

void ProjectController::resetOpenTabsFromProject() {
    openSequenceTabs_.clear();
    const core::SequenceId act = activeSequenceId();
    if (project_.sequences.contains(act)) {
        project_.activeSequenceId = act;
        openSequenceTabs_.push_back(act);
    }
}

void ProjectController::syncOpenSequenceTabs(const core::SequenceId& previousActive) {
    // Prune any tab whose Sequence was undone/deleted
    std::erase_if(openSequenceTabs_, [this](const core::SequenceId& sid) {
        return !project_.sequences.contains(sid);
    });

    const core::SequenceId currentActive = activeSequenceId();
    if (project_.sequences.contains(currentActive)) {
        project_.activeSequenceId = currentActive;
        if (std::find(openSequenceTabs_.begin(), openSequenceTabs_.end(), currentActive) ==
            openSequenceTabs_.end()) {
            openSequenceTabs_.push_back(currentActive);
        }
    }

    if (currentActive != previousActive) {
        Q_EMIT activeSequenceChanged();
    }
    Q_EMIT sequenceTabsChanged();
}

const core::Sequence* ProjectController::activeSequence() const noexcept {
    const auto it = project_.sequences.find(activeSequenceId());
    return (it != project_.sequences.end()) ? &it->second : nullptr;
}

std::filesystem::path ProjectController::autosaveFilePath() const {
    return appDataRoot_ / "autosave" / "recovery_latest.cutpro";
}

std::filesystem::path ProjectController::autosaveBackupPath(int index) const {
    if (index <= 0) {
        return autosaveFilePath();
    }
    return appDataRoot_ / "autosave" / ("recovery_" + std::to_string(index) + ".cutpro");
}

std::filesystem::path ProjectController::sessionAutosaveBackupPath(int index) const {
    if (index <= 0) {
        return appDataRoot_ / "autosave" / "session_latest.cutpro";
    }
    return appDataRoot_ / "autosave" / ("session_" + std::to_string(index) + ".cutpro");
}

void ProjectController::republishSnapshot() {
    const auto pubRes = snapshotPublisher_.publish(project_, activeSequenceId());
    if (pubRes) {
        Q_EMIT snapshotPublished(static_cast<quint64>(pubRes.value()->version()));
    }
    Q_EMIT sequenceCanvasChanged();
}

bool ProjectController::executeCommand(std::unique_ptr<core::ICommand> command) {
    if (!command) {
        return false;
    }
    const core::SequenceId prevActive = activeSequenceId();
    const auto res = commandStack_.execute(std::move(command), project_);
    if (!res) {
        setStatusMessage(QStringLiteral("Edit blocked: ") + stdStrToQString(res.error().message));
        return false;
    }
    ++editRevision_;
    syncOpenSequenceTabs(prevActive);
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

bool ProjectController::updateAssetFile(const core::AssetId& assetId, const std::filesystem::path& file) {
    const auto it = project_.assets.find(assetId);
    if (it == project_.assets.end()) {
        return false;
    }
    if (it->second.filePath != file) {
        it->second.filePath = file;
        republishSnapshot();
        Q_EMIT projectMutated();
    }
    return true;
}

void ProjectController::loadInstantiatedProject(core::Project project, const QString& statusMsg) {
    project_ = std::move(project);
    currentProjectPath_.clear();
    commandStack_.clear();
    commandStack_.markSaved();
    ++editRevision_;
    recoveryRecoveredPendingSave_ = false;
    // Never delete existing recovery files when loading a template; they stay until saved or discarded.

    resetOpenTabsFromProject();
    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT activeSequenceChanged();
    Q_EMIT sequenceTabsChanged();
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
    ++editRevision_;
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

QString ProjectController::activeSequenceIdString() const {
    return stdStrToQString(activeSequenceId().value());
}

QString ProjectController::activeSequenceName() const {
    if (const core::Sequence* seq = activeSequence()) {
        return stdStrToQString(seq->name);
    }
    return QStringLiteral("Sequence");
}

QVariantList ProjectController::sequenceTabs() const {
    QVariantList out;
    const core::SequenceId act = activeSequenceId();
    for (const core::SequenceId& sid : openSequenceTabs_) {
        const auto it = project_.sequences.find(sid);
        if (it == project_.sequences.end()) {
            continue;
        }
        const bool isRef = core::isSequenceReferencedInProject(project_, sid);
        QVariantMap m;
        m.insert(QStringLiteral("sequenceId"), stdStrToQString(sid.value()));
        m.insert(QStringLiteral("name"), stdStrToQString(it->second.name));
        m.insert(QStringLiteral("isActive"), sid == act);
        m.insert(QStringLiteral("canClose"), openSequenceTabs_.size() > 1U);
        m.insert(QStringLiteral("isReferenced"), isRef);
        m.insert(QStringLiteral("canDelete"), !isRef && project_.sequences.size() > 1U);
        m.insert(QStringLiteral("fps"), it->second.frameRate.toDouble());
        out.push_back(std::move(m));
    }
    return out;
}

QVariantList ProjectController::allSequences() const {
    QVariantList out;
    const core::SequenceId act = activeSequenceId();
    for (const auto& [sid, seq] : project_.sequences) {
        const bool isOpen =
            std::find(openSequenceTabs_.begin(), openSequenceTabs_.end(), sid) !=
            openSequenceTabs_.end();
        const bool isRef = core::isSequenceReferencedInProject(project_, sid);
        QVariantMap m;
        m.insert(QStringLiteral("sequenceId"), stdStrToQString(sid.value()));
        m.insert(QStringLiteral("name"), stdStrToQString(seq.name));
        m.insert(QStringLiteral("isActive"), sid == act);
        m.insert(QStringLiteral("isOpen"), isOpen);
        m.insert(QStringLiteral("isReferenced"), isRef);
        m.insert(QStringLiteral("canDelete"), !isRef && project_.sequences.size() > 1U);
        out.push_back(std::move(m));
    }
    return out;
}

bool ProjectController::openSequenceTab(const QString& sequenceId, bool makeActive) {
    const core::SequenceId sid{sequenceId.trimmed().toStdString()};
    if (sid.empty() || !project_.sequences.contains(sid)) {
        return false;
    }
    if (std::find(openSequenceTabs_.begin(), openSequenceTabs_.end(), sid) ==
        openSequenceTabs_.end()) {
        openSequenceTabs_.push_back(sid);
        Q_EMIT sequenceTabsChanged();
    }
    if (makeActive) {
        return switchActiveSequence(sequenceId);
    }
    return true;
}

bool ProjectController::switchActiveSequence(const QString& sequenceId) {
    const core::SequenceId sid{sequenceId.trimmed().toStdString()};
    const auto it = project_.sequences.find(sid);
    if (sid.empty() || it == project_.sequences.end()) {
        return false;
    }

    bool tabsDirty = false;
    if (std::find(openSequenceTabs_.begin(), openSequenceTabs_.end(), sid) ==
        openSequenceTabs_.end()) {
        openSequenceTabs_.push_back(sid);
        tabsDirty = true;
    }

    const core::SequenceId prev = activeSequenceId();
    if (prev == sid) {
        if (tabsDirty) {
            Q_EMIT sequenceTabsChanged();
        }
        return true;
    }

    project_.activeSequenceId = sid;
    republishSnapshot();
    Q_EMIT activeSequenceChanged();
    Q_EMIT sequenceTabsChanged();
    Q_EMIT projectMutated();
    setStatusMessage(QStringLiteral("Switched to sequence: ") + stdStrToQString(it->second.name));
    return true;
}

QString ProjectController::createNewSequence(const QString& name) {
    core::SequenceId newId;
    for (;;) {
        const std::uint64_t idx = nextNewSeqCounter_++;
        core::SequenceId cand{"seq_" + std::to_string(idx)};
        if (!project_.sequences.contains(cand)) {
            newId = std::move(cand);
            break;
        }
    }

    const core::Sequence* tmpl = activeSequence();
    core::Sequence seq;
    seq.id = newId;
    const std::string trimmedName = name.trimmed().toStdString();
    seq.name = trimmedName.empty()
                   ? ("Sequence " + std::to_string(project_.sequences.size() + 1U))
                   : trimmedName;
    seq.frameRate = (tmpl != nullptr) ? tmpl->frameRate : core::kRate30;
    seq.width = (tmpl != nullptr) ? tmpl->width : 1920U;
    seq.height = (tmpl != nullptr) ? tmpl->height : 1080U;
    seq.aspectLabel = (tmpl != nullptr) ? tmpl->aspectLabel : std::string("16:9");
    seq.defaultScalingMode =
        (tmpl != nullptr) ? tmpl->defaultScalingMode : core::CanvasFitMode::Fit;
    seq.background = (tmpl != nullptr) ? tmpl->background : core::CanvasBackgroundSettings{};
    seq.sampleRate = (tmpl != nullptr) ? tmpl->sampleRate : 48000U;
    seq.colorSpace = (tmpl != nullptr) ? tmpl->colorSpace : core::ColorSpace::bt709Limited();

    auto makeTrack = [](const char* id, const char* tName, core::TrackType type) {
        core::Track t;
        t.id = core::TrackId{id};
        t.name = tName;
        t.type = type;
        t.syncLock = true;
        t.visible = true;
        return t;
    };
    seq.tracks.push_back(makeTrack("v1", "V1  •  Main Video", core::TrackType::Video));
    seq.tracks.push_back(makeTrack("v2", "V2  •  Overlay", core::TrackType::Video));
    seq.tracks.push_back(makeTrack("a1", "A1  •  Main Audio", core::TrackType::Audio));
    seq.tracks.push_back(makeTrack("a2", "A2  •  Music / SFX", core::TrackType::Audio));

    const QString qId = stdStrToQString(newId.value());
    const QString qName = stdStrToQString(seq.name);
    if (!executeCommand(std::make_unique<core::CreateSequenceCommand>(std::move(seq), true))) {
        return {};
    }
    setStatusMessage(QStringLiteral("Created ") + qName);
    return qId;
}

bool ProjectController::renameSequence(const QString& sequenceId, const QString& newName) {
    const core::SequenceId sid{sequenceId.trimmed().toStdString()};
    const std::string trimmed = newName.trimmed().toStdString();
    if (sid.empty() || trimmed.empty()) {
        return false;
    }
    if (!executeCommand(std::make_unique<core::RenameSequenceCommand>(sid, trimmed))) {
        return false;
    }
    Q_EMIT sequenceTabsChanged();
    return true;
}

bool ProjectController::closeSequenceTab(const QString& sequenceId) {
    if (openSequenceTabs_.size() <= 1U) {
        setStatusMessage(QStringLiteral("At least one sequence tab must remain open"));
        return false;
    }
    const core::SequenceId sid{sequenceId.trimmed().toStdString()};
    const auto it = std::find(openSequenceTabs_.begin(), openSequenceTabs_.end(), sid);
    if (it == openSequenceTabs_.end()) {
        return false;
    }

    const bool wasActive = (activeSequenceId() == sid);
    const std::size_t idx =
        static_cast<std::size_t>(std::distance(openSequenceTabs_.begin(), it));
    openSequenceTabs_.erase(it);

    if (wasActive && !openSequenceTabs_.empty()) {
        const std::size_t nextIdx = std::min(idx, openSequenceTabs_.size() - 1U);
        project_.activeSequenceId = openSequenceTabs_[nextIdx];
        republishSnapshot();
        Q_EMIT activeSequenceChanged();
        Q_EMIT projectMutated();
    }
    Q_EMIT sequenceTabsChanged();
    return true;
}

bool ProjectController::deleteSequence(const QString& sequenceId) {
    const core::SequenceId sid{sequenceId.trimmed().toStdString()};
    if (sid.empty()) {
        return false;
    }
    return executeCommand(std::make_unique<core::DeleteSequenceCommand>(sid));
}

int ProjectController::sequenceWidth() const {
    const core::Sequence* seq = activeSequence();
    return (seq != nullptr) ? static_cast<int>(seq->width) : 1920;
}

int ProjectController::sequenceHeight() const {
    const core::Sequence* seq = activeSequence();
    return (seq != nullptr) ? static_cast<int>(seq->height) : 1080;
}

QString ProjectController::sequenceAspectLabel() const {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return QStringLiteral("16:9");
    }
    if (!seq->aspectLabel.empty()) {
        return stdStrToQString(seq->aspectLabel);
    }
    return stdStrToQString(core::CanvasPresetCatalog::inferAspectLabel(seq->width, seq->height));
}

QString ProjectController::canvasSummaryText() const {
    return QStringLiteral("%1  •  %2×%3")
        .arg(sequenceAspectLabel())
        .arg(sequenceWidth())
        .arg(sequenceHeight());
}

int ProjectController::defaultScalingMode() const {
    const core::Sequence* seq = activeSequence();
    return (seq != nullptr) ? static_cast<int>(seq->defaultScalingMode) : 0;
}

void ProjectController::setDefaultScalingMode(int modeCode) {
    const auto mode =
        (modeCode == 1) ? core::CanvasFitMode::Fill : core::CanvasFitMode::Fit;
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr || seq->defaultScalingMode == mode) {
        return;
    }
    core::SequenceSettingsPatch patch;
    patch.defaultScalingMode = mode;
    (void)executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
        activeSequenceId(),
        std::move(patch),
        std::string{},
        mode == core::CanvasFitMode::Fill ? "Set Canvas Scaling: Fill"
                                          : "Set Canvas Scaling: Fit"));
}

int ProjectController::canvasBackgroundMode() const {
    const core::Sequence* seq = activeSequence();
    return (seq != nullptr) ? static_cast<int>(seq->background.mode) : 0;
}

void ProjectController::setCanvasBackgroundMode(int modeCode) {
    const auto mode = (modeCode == 1) ? core::CanvasBackgroundMode::BlurBackdrop
                                      : core::CanvasBackgroundMode::SolidColor;
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr || seq->background.mode == mode) {
        return;
    }
    core::CanvasBackgroundSettings bg = seq->background;
    bg.mode = mode;
    core::SequenceSettingsPatch patch;
    patch.background = bg;
    (void)executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
        activeSequenceId(),
        std::move(patch),
        std::string{},
        mode == core::CanvasBackgroundMode::BlurBackdrop
            ? "Enable Blur Canvas Background"
            : "Set Solid Canvas Background"));
}

QString ProjectController::canvasBackgroundColor() const {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return QStringLiteral("#000000");
    }
    const auto& c = seq->background.solidColor;
    const QColor qc = QColor::fromRgbF(
        std::clamp(c.r, 0.0f, 1.0f),
        std::clamp(c.g, 0.0f, 1.0f),
        std::clamp(c.b, 0.0f, 1.0f));
    return qc.name(QColor::HexRgb).toUpper();
}

void ProjectController::setCanvasBackgroundColor(const QString& hexColor) {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return;
    }
    const QColor qc(hexColor.trimmed());
    if (!qc.isValid()) {
        return;
    }
    core::CanvasBackgroundSettings bg = seq->background;
    bg.solidColor = core::ColorRGBA{
        static_cast<float>(qc.redF()),
        static_cast<float>(qc.greenF()),
        static_cast<float>(qc.blueF()),
        1.0f,
    };
    if (bg == seq->background) {
        return;
    }
    core::SequenceSettingsPatch patch;
    patch.background = bg;
    (void)executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
        activeSequenceId(),
        std::move(patch),
        "seq.bg.color",
        "Set Canvas Background Color"));
}

double ProjectController::canvasBlurStrength() const {
    const core::Sequence* seq = activeSequence();
    return (seq != nullptr) ? static_cast<double>(seq->background.blurStrength) : 0.65;
}

void ProjectController::setCanvasBlurStrength(double strength01) {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return;
    }
    const float clamped = std::clamp(static_cast<float>(strength01), 0.0f, 1.0f);
    if (std::abs(seq->background.blurStrength - clamped) < 1e-4f) {
        return;
    }
    core::CanvasBackgroundSettings bg = seq->background;
    bg.blurStrength = clamped;
    core::SequenceSettingsPatch patch;
    patch.background = bg;
    (void)executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
        activeSequenceId(),
        std::move(patch),
        "seq.bg.blur." + std::to_string(canvasDragEpoch_),
        "Adjust Canvas Blur Strength"));
}

double ProjectController::canvasBackdropDarken() const {
    const core::Sequence* seq = activeSequence();
    return (seq != nullptr) ? static_cast<double>(seq->background.backdropDarken) : 0.12;
}

void ProjectController::setCanvasBackdropDarken(double darken01) {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return;
    }
    const float clamped = std::clamp(static_cast<float>(darken01), 0.0f, 0.85f);
    if (std::abs(seq->background.backdropDarken - clamped) < 1e-4f) {
        return;
    }
    core::CanvasBackgroundSettings bg = seq->background;
    bg.backdropDarken = clamped;
    core::SequenceSettingsPatch patch;
    patch.background = bg;
    (void)executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
        activeSequenceId(),
        std::move(patch),
        "seq.bg.darken." + std::to_string(canvasDragEpoch_),
        "Adjust Canvas Backdrop Dim"));
}

bool ProjectController::hasCoverFrame() const {
    const core::Sequence* seq = activeSequence();
    return seq != nullptr && seq->coverFrameTimestamp.has_value();
}

double ProjectController::coverFrameSeconds() const {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr || !seq->coverFrameTimestamp.has_value()) {
        return 0.0;
    }
    return std::max(0.0, seq->coverFrameTimestamp->toSecondsDouble());
}

QString ProjectController::coverFrameTimecode() const {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr || !seq->coverFrameTimestamp.has_value()) {
        return QStringLiteral("Default (00:00.00)");
    }
    const double totalSec = std::max(0.0, seq->coverFrameTimestamp->toSecondsDouble());
    const int mins = static_cast<int>(std::floor(totalSec / 60.0));
    const double remSec = totalSec - mins * 60.0;
    return QStringLiteral("%1:%2")
        .arg(mins, 2, 10, QLatin1Char('0'))
        .arg(remSec, 5, 'f', 2, QLatin1Char('0'));
}

QVariantList ProjectController::canvasPresets() const {
    QVariantList out;
    for (const core::CanvasPresetSpec& spec : core::CanvasPresetCatalog::builtInPresets()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), stdStrToQString(spec.id));
        m.insert(QStringLiteral("name"), stdStrToQString(spec.displayName));
        m.insert(QStringLiteral("aspectLabel"), stdStrToQString(spec.aspectLabel));
        m.insert(QStringLiteral("width"), static_cast<int>(spec.width));
        m.insert(QStringLiteral("height"), static_cast<int>(spec.height));
        out.push_back(std::move(m));
    }
    return out;
}

bool ProjectController::applyCanvasPreset(const QString& presetId) {
    const auto* spec =
        core::CanvasPresetCatalog::findPreset(presetId.trimmed().toUtf8().toStdString());
    if (spec == nullptr) {
        return false;
    }
    const core::Sequence* seq = activeSequence();
    if (seq != nullptr && seq->width == spec->width && seq->height == spec->height &&
        seq->aspectLabel == spec->aspectLabel) {
        return true;
    }

    core::SequenceSettingsPatch patch;
    patch.width = spec->width;
    patch.height = spec->height;
    patch.aspectLabel = spec->aspectLabel;
    if (!executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
            activeSequenceId(),
            std::move(patch),
            std::string{},
            "Set Canvas Ratio: " + spec->displayName))) {
        return false;
    }
    setStatusMessage(QStringLiteral("Canvas set to ") + stdStrToQString(spec->displayName));
    return true;
}

bool ProjectController::setCustomCanvasSize(int width, int height, const QString& aspectLabel) {
    if (width < 16 || height < 16 || width > 7680 || height > 7680) {
        setStatusMessage(QStringLiteral("Canvas dimensions must be between 16 and 7680 px"));
        return false;
    }
    const auto evenW = static_cast<std::uint32_t>((width + 1) & ~1);
    const auto evenH = static_cast<std::uint32_t>((height + 1) & ~1);
    const std::string inferred =
        aspectLabel.trimmed().isEmpty()
            ? core::CanvasPresetCatalog::inferAspectLabel(evenW, evenH)
            : aspectLabel.trimmed().toUtf8().toStdString();

    core::SequenceSettingsPatch patch;
    patch.width = evenW;
    patch.height = evenH;
    patch.aspectLabel = inferred;
    if (!executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
            activeSequenceId(),
            std::move(patch),
            std::string{},
            "Set Custom Canvas Resolution"))) {
        return false;
    }
    setStatusMessage(
        QStringLiteral("Canvas set to %1×%2 (%3)")
            .arg(evenW)
            .arg(evenH)
            .arg(stdStrToQString(inferred)));
    return true;
}

void ProjectController::beginCanvasSettingsDrag() {
    ++canvasDragEpoch_;
}

void ProjectController::endCanvasSettingsDrag() {
    ++canvasDragEpoch_;
}

bool ProjectController::setCoverFrameSeconds(double seconds) {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const auto frames = static_cast<std::int64_t>(
        std::llround(std::max(0.0, seconds) * seq->frameRate.toDouble()));
    return setCoverFrameTime(core::RationalTime{frames, seq->frameRate});
}

bool ProjectController::setCoverFrameTime(const core::RationalTime& timestamp) {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const core::RationalTime clamped =
        timestamp.isNegative()
            ? core::RationalTime{0, seq->frameRate}
            : timestamp.rescaledTo(seq->frameRate, core::RoundingMode::Nearest);
    core::SequenceSettingsPatch patch;
    patch.updateCoverFrame = true;
    patch.coverFrameTimestamp = clamped;
    if (!executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
            activeSequenceId(), std::move(patch), std::string{}, "Set Video Cover Frame"))) {
        return false;
    }
    setStatusMessage(QStringLiteral("Cover frame set at ") + coverFrameTimecode());
    return true;
}

bool ProjectController::clearCoverFrame() {
    const core::Sequence* seq = activeSequence();
    if (seq == nullptr || !seq->coverFrameTimestamp.has_value()) {
        return false;
    }
    core::SequenceSettingsPatch patch;
    patch.updateCoverFrame = true;
    patch.coverFrameTimestamp = std::nullopt;
    if (!executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
            activeSequenceId(), std::move(patch), std::string{}, "Clear Video Cover Frame"))) {
        return false;
    }
    setStatusMessage(QStringLiteral("Cleared custom cover frame"));
    return true;
}

void ProjectController::newProject(const QString& name) {
    newProjectWithPreset(name, QString());
}

void ProjectController::newProjectWithPreset(const QString& name, const QString& canvasPresetId) {
    const std::string stdName =
        name.trimmed().isEmpty() ? "Untitled Project" : name.trimmed().toStdString();
    project_ = createDefaultStarterProject(stdName);
    if (!canvasPresetId.trimmed().isEmpty()) {
        if (const auto* spec = core::CanvasPresetCatalog::findPreset(
                canvasPresetId.trimmed().toUtf8().toStdString())) {
            if (auto it = project_.sequences.find(activeSequenceId());
                it != project_.sequences.end()) {
                it->second.width = spec->width;
                it->second.height = spec->height;
                it->second.aspectLabel = spec->aspectLabel;
            }
        }
    }
    currentProjectPath_.clear();
    commandStack_.clear();
    commandStack_.markSaved();
    ++editRevision_;
    recoveryRecoveredPendingSave_ = false;
    // Never delete existing recovery files on New Project; they stay until saved or discarded.

    resetOpenTabsFromProject();
    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT activeSequenceChanged();
    Q_EMIT sequenceTabsChanged();
    Q_EMIT sequenceCanvasChanged();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    setStatusMessage(QStringLiteral("Created new project"));
}

void ProjectController::applyLoadedProject(core::Project loaded,
                                           const std::filesystem::path& fsPath) {
    project_ = std::move(loaded);
    currentProjectPath_ = fsPath;
    commandStack_.clear();
    commandStack_.markSaved();
    ++editRevision_;
    recoveryRecoveredPendingSave_ = false;

    resetOpenTabsFromProject();
    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT activeSequenceChanged();
    Q_EMIT sequenceTabsChanged();
    Q_EMIT sequenceCanvasChanged();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    const auto snap = snapshotPublisher_.acquire();
    const double durSec = (snap != nullptr) ? std::max(0.0, snap->totalDuration().toSecondsDouble()) : 0.0;
    Q_EMIT projectFileRecorded(fsPathToQString(fsPath),
                               projectName(),
                               sequenceWidth(),
                               sequenceHeight(),
                               sequenceAspectLabel(),
                               durSec);
    setStatusMessage(QStringLiteral("Opened ") + fsPathToQString(fsPath.filename()));
}

void ProjectController::finalizeSavedProject(const std::filesystem::path& fsPath,
                                             std::uint64_t savedRevision) {
    currentProjectPath_ = fsPath;
    if (editRevision_ == savedRevision) {
        commandStack_.markSaved();
    }
    removeSessionAutosavesOnDisk();
    // Only remove recovery_*.cutpro if there is NO unresolved old recovery file still waiting.
    if (!protectLegacyRecovery_.load(std::memory_order_acquire)) {
        removeAutosaveFileOnDisk();
        recoveryRecoveredPendingSave_ = false;
    }

    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    const auto snap = snapshotPublisher_.acquire();
    const double durSec = (snap != nullptr) ? std::max(0.0, snap->totalDuration().toSecondsDouble()) : 0.0;
    Q_EMIT projectFileRecorded(fsPathToQString(fsPath),
                               projectName(),
                               sequenceWidth(),
                               sequenceHeight(),
                               sequenceAspectLabel(),
                               durSec);
    setStatusMessage(QStringLiteral("Saved ") + fsPathToQString(fsPath.filename()));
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

    applyLoadedProject(std::move(loaded.value()), fsPath);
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

    const std::uint64_t savedRev = editRevision_;
    const auto saveRes = core::saveProjectToFile(project_, fsPath);
    if (!saveRes) {
        setStatusMessage(QStringLiteral("Save failed: ") + stdStrToQString(saveRes.error().message));
        return false;
    }

    finalizeSavedProject(fsPath, savedRev);
    return true;
}

bool ProjectController::openProjectUrlAsync(const QUrl& fileUrl) {
    return openProjectAsync(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool ProjectController::openProjectAsync(const QString& filePath) {
    if (fileIoBusy_) {
        return false;
    }
    const std::filesystem::path fsPath = qStringToFsPath(filePath);
    if (fsPath.empty()) {
        return false;
    }

    fileIoBusy_ = true;
    fileIoText_ = QStringLiteral("Opening %1...").arg(fsPathToQString(fsPath.filename()));
    Q_EMIT fileIoStateChanged();

    {
        std::scoped_lock lock(fileIoMutex_);
        pendingFileIoJob_ = FileIoJob{FileIoJob::Kind::Open, fsPath, std::nullopt, 0};
    }
    fileIoCv_.notify_all();
    return true;
}

bool ProjectController::saveProjectAsync() {
    if (currentProjectPath_.empty()) {
        return false;
    }
    return saveProjectAsAsync(fsPathToQString(currentProjectPath_));
}

bool ProjectController::saveProjectAsUrlAsync(const QUrl& fileUrl) {
    return saveProjectAsAsync(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool ProjectController::saveProjectAsAsync(const QString& filePath) {
    if (fileIoBusy_) {
        return false;
    }
    std::filesystem::path fsPath = qStringToFsPath(filePath);
    if (fsPath.empty()) {
        return false;
    }
    if (!fsPath.has_extension()) {
        fsPath.replace_extension(".cutpro");
    }

    fileIoBusy_ = true;
    fileIoText_ = QStringLiteral("Saving %1...").arg(fsPathToQString(fsPath.filename()));
    Q_EMIT fileIoStateChanged();

    {
        std::scoped_lock lock(fileIoMutex_);
        pendingFileIoJob_ = FileIoJob{
            FileIoJob::Kind::Save,
            fsPath,
            project_,
            editRevision_,
        };
    }
    fileIoCv_.notify_all();
    return true;
}

void ProjectController::undo() {
    if (!commandStack_.canUndo()) {
        return;
    }
    const core::SequenceId prevActive = activeSequenceId();
    const auto desc = undoDescription();
    if (commandStack_.undo(project_)) {
        ++editRevision_;
        syncOpenSequenceTabs(prevActive);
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
    const core::SequenceId prevActive = activeSequenceId();
    const auto desc = redoDescription();
    if (commandStack_.redo(project_)) {
        ++editRevision_;
        syncOpenSequenceTabs(prevActive);
        republishSnapshot();
        Q_EMIT projectMutated();
        Q_EMIT undoRedoChanged();
        setStatusMessage(QStringLiteral("Redo: ") + desc);
    }
}

void ProjectController::checkRecoveryOnDisk(bool isStartup) {
    std::error_code ec;
    const std::filesystem::path dir = appDataRoot_ / "autosave";
    // Clean up any leftover temp files from interrupted autosaves
    if (std::filesystem::is_directory(dir, ec) && !ec) {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec) break;
            const std::string name = entry.path().filename().string();
            if (name.find(".tmp.") != std::string::npos) {
                std::error_code rmEc;
                std::filesystem::remove(entry.path(), rmEc);
            }
        }
    }
    bool legacyExists = false;
    bool sessionExists = false;
    for (int i = 0; i < kMaxAutosaveHistory; ++i) {
        ec.clear();
        if (std::filesystem::is_regular_file(autosaveBackupPath(i), ec) && !ec) {
            legacyExists = true;
            break;
        }
    }
    for (int i = 0; i < kMaxAutosaveHistory; ++i) {
        ec.clear();
        if (std::filesystem::is_regular_file(sessionAutosaveBackupPath(i), ec) && !ec) {
            sessionExists = true;
            break;
        }
    }
    const bool anyExists = legacyExists || sessionExists;
    if (isStartup && legacyExists && !recoveryRecoveredPendingSave_) {
        protectLegacyRecovery_.store(true, std::memory_order_release);
    }
    const bool showBanner = anyExists && !recoveryRecoveredPendingSave_;
    if (hasRecovery_ != showBanner) {
        hasRecovery_ = showBanner;
        Q_EMIT recoveryStateChanged();
    }
}

void ProjectController::removeSessionAutosavesOnDisk() {
    std::error_code ec;
    for (int i = 0; i < kMaxAutosaveHistory; ++i) {
        std::filesystem::remove(sessionAutosaveBackupPath(i), ec);
        ec.clear();
    }
    std::filesystem::remove(appDataRoot_ / "autosave" / "session_staged.cutpro", ec);
}

void ProjectController::removeAutosaveFileOnDisk() {
    std::error_code ec;
    for (int i = 0; i < kMaxAutosaveHistory; ++i) {
        std::filesystem::remove(autosaveBackupPath(i), ec);
        ec.clear();
    }
    std::filesystem::remove(appDataRoot_ / "autosave" / "recovery_staged.cutpro", ec);
    ec.clear();
    removeSessionAutosavesOnDisk();
    const std::filesystem::path dir = appDataRoot_ / "autosave";
    if (std::filesystem::is_directory(dir, ec) && !ec) {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec) break;
            const std::string name = entry.path().filename().string();
            if (name.find(".tmp.") != std::string::npos) {
                std::error_code rmEc;
                std::filesystem::remove(entry.path(), rmEc);
            }
        }
    }
    protectLegacyRecovery_.store(false, std::memory_order_release);
    recoveryRecoveredPendingSave_ = false;
    if (hasRecovery_) {
        hasRecovery_ = false;
        Q_EMIT recoveryStateChanged();
    }
}

bool ProjectController::recoverFromAutosave() {
    std::string lastError;
    int recoveredSlot = -1;
    std::optional<core::Project> recoveredProject;
    for (int i = 0; i < kMaxAutosaveHistory; ++i) {
        const std::filesystem::path recPath = autosaveBackupPath(i);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(recPath, ec) || ec) {
            continue;
        }
        auto loaded = core::loadProjectFromFile(recPath);
        if (loaded) {
            recoveredProject = std::move(loaded.value());
            recoveredSlot = i;
            break;
        }
        lastError = loaded.error().message;
    }
    if (!recoveredProject.has_value()) {
        for (int i = 0; i < kMaxAutosaveHistory; ++i) {
            const std::filesystem::path recPath = sessionAutosaveBackupPath(i);
            std::error_code ec;
            if (!std::filesystem::is_regular_file(recPath, ec) || ec) {
                continue;
            }
            auto loaded = core::loadProjectFromFile(recPath);
            if (loaded) {
                recoveredProject = std::move(loaded.value());
                recoveredSlot = i;
                break;
            }
            lastError = loaded.error().message;
        }
    }

    if (!recoveredProject.has_value()) {
        setStatusMessage(QStringLiteral("Autosave recovery failed: ") +
                         (lastError.empty() ? QStringLiteral("no valid autosave found")
                                            : stdStrToQString(lastError)));
        return false;
    }

    project_ = std::move(*recoveredProject);
    currentProjectPath_.clear();
    commandStack_.clear();
    // Recovered work is unsaved: keep recovery files on disk until saved or explicitly discarded.
    commandStack_.markUnsaved();
    ++editRevision_;
    recoveryRecoveredPendingSave_ = true;
    protectLegacyRecovery_.store(false, std::memory_order_release);
    if (hasRecovery_) {
        hasRecovery_ = false;
        Q_EMIT recoveryStateChanged();
    }
    resetOpenTabsFromProject();
    republishSnapshot();
    Q_EMIT projectReset();
    Q_EMIT activeSequenceChanged();
    Q_EMIT sequenceTabsChanged();
    Q_EMIT projectMetaChanged();
    Q_EMIT undoRedoChanged();
    if (recoveredSlot == 0) {
        setStatusMessage(QStringLiteral("Recovered unsaved session from autosave"));
    } else {
        setStatusMessage(QStringLiteral("Latest autosave was damaged; recovered from older backup #%1")
                             .arg(recoveredSlot));
    }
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
        checkRecoveryOnDisk(false);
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
            // Rotate existing autosaves ONLY after the newest file is safely written & flushed!
            const auto atomicReplace = [](const std::filesystem::path& src,
                                          const std::filesystem::path& dst) noexcept -> bool {
#ifdef _WIN32
                return ::MoveFileExW(src.c_str(),
                                     dst.c_str(),
                                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
                std::error_code ec;
                std::filesystem::rename(src, dst, ec);
                return !ec;
#endif
            };
            const bool useSessionSlots = protectLegacyRecovery_.load(std::memory_order_acquire);
            const std::filesystem::path stagedPath =
                appDataRoot_ / "autosave" / (useSessionSlots ? "session_staged.cutpro" : "recovery_staged.cutpro");
            const auto slotPath = [this, useSessionSlots](int i) {
                return useSessionSlots ? sessionAutosaveBackupPath(i) : autosaveBackupPath(i);
            };
            const auto saved = core::saveProjectToFile(*snapToSave, stagedPath);
            if (saved) {
                std::error_code ec;
                for (int i = kMaxAutosaveHistory - 1; i >= 1; --i) {
                    const auto src = slotPath(i - 1);
                    const auto dst = slotPath(i);
                    if (std::filesystem::is_regular_file(src, ec) && !ec) {
                        (void)atomicReplace(src, dst);
                    }
                    ec.clear();
                }
                if (!atomicReplace(stagedPath, slotPath(0))) {
                    std::filesystem::remove(stagedPath, ec);
                }
            }
            {
                std::scoped_lock lock(autosaveMutex_);
                autosaveCompletedSeq_ = std::max(autosaveCompletedSeq_, seq);
            }
            autosaveCv_.notify_all();
        }
    }
}

void ProjectController::fileIoWorkerLoop(std::stop_token stopToken) {
    while (!stopToken.stop_requested()) {
        std::optional<FileIoJob> job;
        {
            std::unique_lock lock(fileIoMutex_);
            fileIoCv_.wait(lock, [&]() {
                return stopToken.stop_requested() || pendingFileIoJob_.has_value();
            });
            if (stopToken.stop_requested()) {
                return;
            }
            job = std::move(pendingFileIoJob_);
            pendingFileIoJob_.reset();
        }

        if (!job.has_value()) {
            continue;
        }

        if (job->kind == FileIoJob::Kind::Open) {
            auto loaded = core::loadProjectFromFile(job->path);
            if (stopToken.stop_requested()) {
                return;
            }
            if (loaded) {
                auto projPtr = std::make_shared<core::Project>(std::move(loaded.value()));
                const std::filesystem::path pathCopy = job->path;
                QMetaObject::invokeMethod(
                    this,
                    [this, projPtr, pathCopy]() {
                        fileIoBusy_ = false;
                        fileIoText_.clear();
                        applyLoadedProject(std::move(*projPtr), pathCopy);
                        Q_EMIT fileIoStateChanged();
                        Q_EMIT fileIoFinished(QStringLiteral("open"), true, QString());
                    },
                    Qt::QueuedConnection);
            } else {
                const QString errMsg = stdStrToQString(loaded.error().message);
                QMetaObject::invokeMethod(
                    this,
                    [this, errMsg]() {
                        fileIoBusy_ = false;
                        fileIoText_.clear();
                        setStatusMessage(QStringLiteral("Failed to open project: ") + errMsg);
                        Q_EMIT fileIoStateChanged();
                        Q_EMIT fileIoFinished(QStringLiteral("open"), false, errMsg);
                    },
                    Qt::QueuedConnection);
            }
        } else {
            const auto saveRes = core::saveProjectToFile(*job->snapshot, job->path);
            if (stopToken.stop_requested()) {
                return;
            }
            if (saveRes) {
                const std::filesystem::path pathCopy = job->path;
                const std::uint64_t rev = job->editRevision;
                QMetaObject::invokeMethod(
                    this,
                    [this, pathCopy, rev]() {
                        fileIoBusy_ = false;
                        fileIoText_.clear();
                        finalizeSavedProject(pathCopy, rev);
                        Q_EMIT fileIoStateChanged();
                        Q_EMIT fileIoFinished(QStringLiteral("save"), true, QString());
                    },
                    Qt::QueuedConnection);
            } else {
                const QString errMsg = stdStrToQString(saveRes.error().message);
                QMetaObject::invokeMethod(
                    this,
                    [this, errMsg]() {
                        fileIoBusy_ = false;
                        fileIoText_.clear();
                        setStatusMessage(QStringLiteral("Save failed: ") + errMsg);
                        Q_EMIT fileIoStateChanged();
                        Q_EMIT fileIoFinished(QStringLiteral("save"), false, errMsg);
                    },
                    Qt::QueuedConnection);
            }
        }
    }
}

} // namespace cutpro::app
