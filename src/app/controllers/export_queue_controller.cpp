#include "controllers/export_queue_controller.h"

#include "controllers/export_options_model.h"

#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/audio/library/sound_library.h>

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;
using export_engine::ExportQueueEntry;
using export_engine::ExportQueueFinishAction;
using export_engine::ExportQueueState;

[[nodiscard]] fs::path toFsPath(const QString& s) {
    const QByteArray u8 = s.trimmed().toUtf8();
    return fs::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString fromFsPath(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return QDir::toNativeSeparators(QString::fromUtf8(
        reinterpret_cast<const char*>(u8.data()), static_cast<qsizetype>(u8.size())));
}

[[nodiscard]] QString fromStdString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] QString cleanStem(const QString& title, const QString& fallback) {
    QString name = title.trimmed();
    static const QRegularExpression kNotAllowed(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    name.remove(kNotAllowed);
    name.replace(QLatin1Char(' '), QLatin1Char('_'));
    while (name.endsWith(QLatin1Char('.'))) {
        name.chop(1);
    }
    return name.isEmpty() ? fallback : name.left(100);
}

[[nodiscard]] QString stateKey(ExportQueueState st) {
    switch (st) {
        case ExportQueueState::Waiting: return QStringLiteral("waiting");
        case ExportQueueState::Working: return QStringLiteral("working");
        case ExportQueueState::Completed: return QStringLiteral("completed");
        case ExportQueueState::Failed: return QStringLiteral("failed");
        case ExportQueueState::Cancelled: return QStringLiteral("cancelled");
        case ExportQueueState::Interrupted: return QStringLiteral("interrupted");
    }
    return QStringLiteral("waiting");
}

[[nodiscard]] QString phaseToStatus(export_engine::ExportPhase phase) {
    switch (phase) {
        case export_engine::ExportPhase::Initializing:
            return QStringLiteral("Starting...");
        case export_engine::ExportPhase::Encoding:
            return QStringLiteral("Exporting...");
        case export_engine::ExportPhase::Finalizing:
            return QStringLiteral("Finishing the file...");
        case export_engine::ExportPhase::Completed:
            return QStringLiteral("Done");
        case export_engine::ExportPhase::Cancelled:
            return QStringLiteral("Cancelled");
        case export_engine::ExportPhase::Failed:
        default:
            return QStringLiteral("Failed");
    }
}

} // namespace

ExportQueueController::ExportQueueController(ProjectController& projectController,
                                             PlaybackController& playbackController,
                                             ExportController& exportController,
                                             PerformanceController& performanceController,
                                             QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      exportController_(exportController),
      performanceController_(performanceController),
      queueFilePath_(projectController.appDataRoot() / "export_queue.json"),
      session_(std::make_unique<export_engine::ExportSession>()) {
    ioWorker_.setMaxThreadCount(1);

    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this]() {
        if (!workingId_.empty()) {
            Q_EMIT stateChanged();
            Q_EMIT itemsChanged();
        }
    });
    connect(&performanceController_, &PerformanceController::memoryChanged, this, [this]() {
        if (!isMemoryLow() && waitingForMemory_) {
            tryStartNext();
        } else if (waitingForMemory_) {
            Q_EMIT stateChanged();
        }
    });

    // Load any saved waiting list off-UI-thread; never auto-starts without user confirmation.
    QPointer<ExportQueueController> self(this);
    const fs::path loadPath = queueFilePath_;
    ioWorker_.start([self, loadPath]() {
        auto loaded = export_engine::loadExportQueueFromFile(loadPath);
        QMetaObject::invokeMethod(
            self,
            [self, loaded = std::move(loaded)]() mutable {
                if (self && !self->shutDown_) {
                    self->applyLoadedQueue(std::move(loaded));
                }
            },
            Qt::QueuedConnection);
    });
}

ExportQueueController::~ExportQueueController() {
    shutdown();
}

void ExportQueueController::applyLoadedQueue(export_engine::ExportQueueLoadResult loaded) {
    loaded_ = true;

    if (loaded.damaged) {
        damagedQueueNotice_ = fromStdString(loaded.errorMessage);
        scheduleSave();
        Q_EMIT stateChanged();
        return;
    }

    if (entries_.empty()) {
        // Adopt persisted after-finish preference unless changed before load completed
        afterFinish_ = loaded.document.afterFinish;
    }

    if (!loaded.document.entries.empty()) {
        std::vector<ExportQueueEntry> merged;
        merged.reserve(loaded.document.entries.size() + entries_.size());
        std::vector<fs::path> usedPaths;
        for (const auto& existing : entries_) {
            usedPaths.push_back(existing.settings.outputPath);
        }

        int restoredCount = 0;
        for (auto& restored : loaded.document.entries) {
            if (merged.size() + entries_.size() >= export_engine::kMaxExportQueueEntries) {
                break;
            }
            const bool collides = std::any_of(
                usedPaths.begin(), usedPaths.end(), [&](const fs::path& p) {
                    return export_engine::outputPathsConflict(p, restored.settings.outputPath);
                });
            if (collides) {
                continue;
            }
            usedPaths.push_back(restored.settings.outputPath);
            if (restored.state == ExportQueueState::Waiting ||
                restored.state == ExportQueueState::Interrupted) {
                ++restoredCount;
            }
            merged.push_back(std::move(restored));
        }

        // If nothing was added during the brief startup window, pause so the saved queue
        // NEVER starts by itself without the user's explicit confirmation!
        const bool hadNewLiveItems = !entries_.empty();
        for (auto& live : entries_) {
            merged.push_back(std::move(live));
        }
        entries_ = std::move(merged);

        if (restoredCount > 0) {
            hasSavedQueuePrompt_ = true;
            if (!hadNewLiveItems && workingId_.empty()) {
                isPaused_ = true;
            }
        }
        scheduleSave();
        Q_EMIT itemsChanged();
    } else if (!entries_.empty()) {
        scheduleSave();
    }

    Q_EMIT stateChanged();
}

void ExportQueueController::scheduleSave() {
    if (!loaded_ || queueFilePath_.empty()) {
        return;
    }
    export_engine::ExportQueueDocument doc;
    doc.afterFinish = afterFinish_;
    doc.entries = entries_;
    const fs::path savePath = queueFilePath_;
    ioWorker_.start([doc = std::move(doc), savePath]() {
        (void)export_engine::saveExportQueueToFile(doc, savePath);
    });
}

void ExportQueueController::waitForPersistence() {
    ioWorker_.waitForDone();
}

void ExportQueueController::interruptForAppClose() {
    interruptingForClose_ = true;
    isPaused_ = true;
    waitingForMemory_ = false;
    if (session_ && session_->isRunning()) {
        session_->cancel();
    }
    Q_EMIT stateChanged();
}

void ExportQueueController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    stopCompletionSound();

    // Ensure initial load has completed so we never overwrite an unread file.
    ioWorker_.waitForDone();
    loaded_ = true;

    const bool hadActiveSession = !workingId_.empty() || (session_ && session_->isRunning());
    if (session_) {
        session_->cancel();
        session_->wait();
    }

    if (hadActiveSession && !workingId_.empty()) {
        if (ExportQueueEntry* active = findEntry(workingId_)) {
            active->state = ExportQueueState::Interrupted;
            active->progress01 = 0.0;
            active->remainingText.clear();
            active->statusText = "Interrupted";
            active->errorText = "Interrupted when CutPro closed.";
        }
        workingId_.clear();
        currentProgress_ = 0.0;
    }

    // Flush final queue state synchronously before teardown finishes.
    if (!queueFilePath_.empty()) {
        export_engine::ExportQueueDocument doc;
        doc.afterFinish = afterFinish_;
        doc.entries = entries_;
        (void)export_engine::saveExportQueueToFile(doc, queueFilePath_);
    }
    ioWorker_.waitForDone();
}

ExportQueueEntry* ExportQueueController::findEntry(std::string_view id) {
    for (auto& e : entries_) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

const ExportQueueEntry* ExportQueueController::findEntry(std::string_view id) const {
    for (const auto& e : entries_) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

std::optional<std::size_t> ExportQueueController::indexOfEntry(std::string_view id) const {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

std::vector<fs::path> ExportQueueController::reservedPaths() const {
    std::vector<fs::path> out;
    out.reserve(entries_.size() + 1U);
    for (const auto& e : entries_) {
        out.push_back(e.settings.outputPath);
    }
    if (exportController_.isExporting() && !exportController_.outputFilePath().trimmed().isEmpty()) {
        out.push_back(toFsPath(exportController_.outputFilePath()));
    }
    return out;
}

bool ExportQueueController::hasReservedPath(const std::filesystem::path& candidate) const {
    if (candidate.empty()) {
        return false;
    }
    return std::any_of(entries_.begin(), entries_.end(), [&](const ExportQueueEntry& e) {
        return export_engine::outputPathsConflict(e.settings.outputPath, candidate);
    });
}

bool ExportQueueController::isPathInQueue(const QString& filePath) const {
    return hasReservedPath(toFsPath(filePath));
}

QString ExportQueueController::nextFreePath(const QString& desiredPath) const {
    const fs::path desired = toFsPath(desiredPath);
    if (desired.empty()) {
        return {};
    }
    const auto reserved = reservedPaths();
    return fromFsPath(
        export_engine::uniqueOutputPathForQueue(desired, reserved, /*avoidExistingOnDisk=*/true));
}

QString ExportQueueController::urlToLocalPath(const QUrl& url) const {
    const QString local = url.isLocalFile() ? url.toLocalFile() : url.toString();
    return QDir::toNativeSeparators(local.trimmed());
}

bool ExportQueueController::fileExistsOnDisk(const QString& filePath) const {
    if (filePath.trimmed().isEmpty()) {
        return false;
    }
    std::error_code ec;
    return fs::exists(toFsPath(filePath), ec);
}

int ExportQueueController::waitingCount() const noexcept {
    return static_cast<int>(std::count_if(entries_.begin(), entries_.end(), [](const auto& e) {
        return e.state == ExportQueueState::Waiting;
    }));
}

int ExportQueueController::completedCount() const noexcept {
    return static_cast<int>(std::count_if(entries_.begin(), entries_.end(), [](const auto& e) {
        return e.state == ExportQueueState::Completed;
    }));
}

int ExportQueueController::failedCount() const noexcept {
    return static_cast<int>(std::count_if(entries_.begin(), entries_.end(), [](const auto& e) {
        return e.state == ExportQueueState::Failed;
    }));
}

int ExportQueueController::interruptedCount() const noexcept {
    return static_cast<int>(std::count_if(entries_.begin(), entries_.end(), [](const auto& e) {
        return e.state == ExportQueueState::Interrupted;
    }));
}

bool ExportQueueController::isMemoryLow() const noexcept {
    return performanceController_.memoryLevel() >= static_cast<int>(core::MemoryLevel::Tight);
}

QString ExportQueueController::headerStatusText() const {
    if (entries_.empty()) {
        return QStringLiteral("Queue is empty");
    }
    const int waiting = waitingCount();
    const int done = completedCount();
    const int failed = failedCount();
    const int interrupted = interruptedCount();

    if (!workingId_.empty()) {
        const int pct = static_cast<int>(std::lround(currentProgress_ * 100.0));
        if (isPaused_) {
            return QStringLiteral("Pausing after the current export finishes (%1%)").arg(pct);
        }
        if (playbackController_.isPlaying()) {
            return QStringLiteral("Exporting (%1%) — slowed down during playback").arg(pct);
        }
        return waiting > 0
                   ? QStringLiteral("Exporting (%1%) — %2 waiting").arg(pct).arg(waiting)
                   : QStringLiteral("Exporting (%1%)").arg(pct);
    }

    if (waitingForMemory_ && waiting > 0) {
        return QStringLiteral("Waiting for free memory before starting the next export (%1 waiting)")
            .arg(waiting);
    }
    if (otherJob_ && otherJob_() && waiting > 0 && !isPaused_) {
        return QStringLiteral("Waiting for another export or conversion to finish (%1 waiting)")
            .arg(waiting);
    }
    if (isPaused_ && (waiting > 0 || interrupted > 0)) {
        if (hasSavedQueuePrompt_) {
            return QStringLiteral("Saved queue ready — confirm Continue to start");
        }
        return QStringLiteral("Paused (%1 waiting)").arg(waiting);
    }

    QStringList summary;
    if (done > 0) summary << QStringLiteral("%1 completed").arg(done);
    if (failed > 0) summary << QStringLiteral("%1 failed").arg(failed);
    if (interrupted > 0) summary << QStringLiteral("%1 interrupted").arg(interrupted);
    if (waiting > 0) summary << QStringLiteral("%1 waiting").arg(waiting);
    return summary.isEmpty() ? QStringLiteral("Ready") : summary.join(QStringLiteral(", "));
}

QString ExportQueueController::savedQueuePromptText() const {
    if (!hasSavedQueuePrompt_) {
        return {};
    }
    const int waiting = waitingCount();
    const int interrupted = interruptedCount();
    if (interrupted > 0 && waiting > 0) {
        return QStringLiteral("%1 interrupted and %2 waiting %3 from your last session.")
            .arg(interrupted)
            .arg(waiting)
            .arg(waiting == 1 ? QStringLiteral("export") : QStringLiteral("exports"));
    }
    if (interrupted > 0) {
        return QStringLiteral("%1 %2 from your last session %3 interrupted.")
            .arg(interrupted)
            .arg(interrupted == 1 ? QStringLiteral("export") : QStringLiteral("exports"))
            .arg(interrupted == 1 ? QStringLiteral("was") : QStringLiteral("were"));
    }
    return QStringLiteral("%1 %2 waiting in the Export Queue from your last session.")
        .arg(waiting)
        .arg(waiting == 1 ? QStringLiteral("export is") : QStringLiteral("exports are"));
}

void ExportQueueController::setAfterFinishAction(int action) {
    const auto clamped = (action == 1) ? ExportQueueFinishAction::PlaySound
                                       : ExportQueueFinishAction::DoNothing;
    if (afterFinish_ == clamped) {
        return;
    }
    afterFinish_ = clamped;
    scheduleSave();
    Q_EMIT stateChanged();
}

QVariantList ExportQueueController::batchPresets() const {
    QVariantList out;
    for (const auto& p : presetRegistry_.presets()) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), fromStdString(p.id));
        item.insert(QStringLiteral("name"), fromStdString(p.name));
        item.insert(QStringLiteral("description"), fromStdString(p.description));
        item.insert(QStringLiteral("extension"), fromStdString(p.recommendedExtension));
        item.insert(QStringLiteral("wantsUpright"), p.wantsUpright);
        item.insert(QStringLiteral("group"),
                    p.group == export_engine::PresetGroup::General ? QStringLiteral("Video")
                    : p.group == export_engine::PresetGroup::Social ? QStringLiteral("Social media")
                                                                    : QStringLiteral("Sound only"));
        out.push_back(std::move(item));
    }
    return out;
}

QVariantList ExportQueueController::items() const {
    QVariantList out;
    bool firstWaitingSeen = false;

    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const ExportQueueEntry& e = entries_[i];
        const bool isFirstWaiting =
            (e.state == ExportQueueState::Waiting && !firstWaitingSeen);
        if (isFirstWaiting) {
            firstWaitingSeen = true;
        }

        QString stateLbl;
        switch (e.state) {
            case ExportQueueState::Waiting:
                if (isPaused_) {
                    stateLbl = QStringLiteral("Paused");
                } else if (isFirstWaiting && waitingForMemory_ && workingId_.empty()) {
                    stateLbl = QStringLiteral("Low memory");
                } else {
                    stateLbl = QStringLiteral("Waiting");
                }
                break;
            case ExportQueueState::Working:
                stateLbl = QStringLiteral("Exporting");
                break;
            case ExportQueueState::Completed:
                stateLbl = QStringLiteral("Completed");
                break;
            case ExportQueueState::Failed:
                stateLbl = QStringLiteral("Failed");
                break;
            case ExportQueueState::Cancelled:
                stateLbl = QStringLiteral("Cancelled");
                break;
            case ExportQueueState::Interrupted:
                stateLbl = QStringLiteral("Interrupted");
                break;
        }

        QString status = fromStdString(e.statusText);
        if (e.state == ExportQueueState::Working && playbackController_.isPlaying()) {
            if (!status.isEmpty()) {
                status += QStringLiteral("  •  Slowed down during playback");
            } else {
                status = QStringLiteral("Slowed down during playback");
            }
        } else if (isFirstWaiting && waitingForMemory_ && workingId_.empty() && !isPaused_) {
            status = QStringLiteral("Waiting for free memory...");
        }

        const bool notWorking = (e.state != ExportQueueState::Working);
        const bool canMoveUp =
            notWorking && i > 0 && entries_[i - 1].state != ExportQueueState::Working;
        const bool canMoveDown =
            notWorking && (i + 1 < entries_.size()) &&
            entries_[i + 1].state != ExportQueueState::Working;

        const QString outPath = fromFsPath(e.settings.outputPath);
        const QFileInfo fi(outPath);

        QVariantMap m;
        m.insert(QStringLiteral("id"), fromStdString(e.id));
        m.insert(QStringLiteral("title"), fromStdString(e.title));
        m.insert(QStringLiteral("presetId"), fromStdString(e.presetId));
        m.insert(QStringLiteral("presetName"), fromStdString(e.presetName));
        m.insert(QStringLiteral("summary"),
                 fromStdString(export_engine::describeExportSettings(e.settings)));
        m.insert(QStringLiteral("outputPath"), outPath);
        m.insert(QStringLiteral("fileName"), fi.fileName());
        m.insert(QStringLiteral("folderPath"), QDir::toNativeSeparators(fi.absolutePath()));
        m.insert(QStringLiteral("state"), stateKey(e.state));
        m.insert(QStringLiteral("stateLabel"), stateLbl);
        m.insert(QStringLiteral("progress"), e.progress01);
        m.insert(QStringLiteral("remainingText"), fromStdString(e.remainingText));
        m.insert(QStringLiteral("statusText"), status);
        m.insert(QStringLiteral("errorText"), fromStdString(e.errorText));
        m.insert(QStringLiteral("canMoveUp"), canMoveUp);
        m.insert(QStringLiteral("canMoveDown"), canMoveDown);
        m.insert(QStringLiteral("canRemove"), notWorking);
        m.insert(QStringLiteral("canCancel"),
                 e.state == ExportQueueState::Working || e.state == ExportQueueState::Waiting);
        m.insert(QStringLiteral("canRetry"),
                 e.state == ExportQueueState::Failed ||
                     e.state == ExportQueueState::Cancelled ||
                     e.state == ExportQueueState::Interrupted);
        m.insert(QStringLiteral("canShowInFolder"),
                 e.state == ExportQueueState::Completed && !outPath.isEmpty());
        out.push_back(std::move(m));
    }
    return out;
}

std::optional<core::TimeRange> ExportQueueController::currentExporterRange(
    const core::Sequence& seq) const {
    if (!exportController_.useCustomRange() ||
        exportController_.rangeOutSeconds() <= exportController_.rangeInSeconds()) {
        return std::nullopt;
    }
    const core::Rational fps = seq.frameRate;
    const auto inFrames =
        static_cast<std::int64_t>(std::llround(exportController_.rangeInSeconds() * fps.toDouble()));
    const auto outFrames =
        static_cast<std::int64_t>(std::llround(exportController_.rangeOutSeconds() * fps.toDouble()));
    const auto inTime = core::RationalTime::fromFrames(inFrames, fps);
    const auto outTime = core::RationalTime::fromFrames(outFrames, fps);
    auto rangeRes = core::TimeRange::fromStartEnd(inTime, outTime);
    return rangeRes.hasValue() ? std::optional<core::TimeRange>(rangeRes.value()) : std::nullopt;
}

void ExportQueueController::setFeedback(const QString& text, bool isError) {
    message_ = text;
    messageIsError_ = isError;
    Q_EMIT stateChanged();
}

void ExportQueueController::clearOverwriteConflict() {
    if (hasOverwriteConflict_ || !conflictFiles_.isEmpty()) {
        hasOverwriteConflict_ = false;
        conflictFiles_.clear();
        Q_EMIT conflictChanged();
    }
}

void ExportQueueController::clearMessage() {
    clearOverwriteConflict();
    if (!message_.isEmpty() || messageIsError_) {
        message_.clear();
        messageIsError_ = false;
        Q_EMIT stateChanged();
    }
}

bool ExportQueueController::addCurrentFromExporter(bool allowOverwrite) {
    clearOverwriteConflict();

    if (entries_.size() >= export_engine::kMaxExportQueueEntries) {
        setFeedback(
            QStringLiteral("The export queue is full (at most %1 items).")
                .arg(export_engine::kMaxExportQueueEntries),
            true);
        return false;
    }

    const QString outPathStr = exportController_.outputFilePath().trimmed();
    if (outPathStr.isEmpty()) {
        setFeedback(QStringLiteral("Choose where to save the file."), true);
        return false;
    }
    if (const QString problem = exportController_.options()->problem(); !problem.isEmpty()) {
        setFeedback(problem, true);
        return false;
    }

    const fs::path outPath = toFsPath(outPathStr);
    const auto reserved = reservedPaths();
    const bool collidesInQueue = std::any_of(
        reserved.begin(), reserved.end(), [&](const fs::path& p) {
            return export_engine::outputPathsConflict(p, outPath);
        });
    if (collidesInQueue) {
        setFeedback(
            QStringLiteral("Another entry in the export queue already uses \"%1\". Choose a different file name.")
                .arg(QFileInfo(outPathStr).fileName()),
            true);
        return false;
    }

    std::error_code existsEc;
    if (!allowOverwrite && fs::exists(outPath, existsEc)) {
        hasOverwriteConflict_ = true;
        conflictFiles_ = QStringList{fromFsPath(outPath)};
        Q_EMIT conflictChanged();
        setFeedback(
            QStringLiteral("\"%1\" already exists. Choose Replace to overwrite it, or pick another name.")
                .arg(QFileInfo(outPathStr).fileName()),
            true);
        return false;
    }

    const core::Sequence* activeSeq = projectController_.activeSequence();
    if (activeSeq == nullptr) {
        setFeedback(QStringLiteral("No active sequence to export."), true);
        return false;
    }

    auto frozenProj = std::make_shared<const core::Project>(projectController_.project());
    const std::string entryId = "eq_" + std::to_string(nextEntryCounter_++) + "_" +
                                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string presetId = exportController_.selectedPresetId().toStdString();
    const auto presetOpt = presetRegistry_.findPreset(presetId);
    std::string presetLabel = presetOpt.has_value() ? presetOpt->name : "Custom";
    if (exportController_.presetChangedByUser()) {
        presetLabel += " (edited)";
    }
    const std::string title = projectController_.projectName().trimmed().isEmpty()
                                  ? activeSeq->name
                                  : projectController_.projectName().trimmed().toStdString();

    auto built = export_engine::buildFrozenQueueEntry(
        frozenProj,
        activeSeq->id,
        entryId,
        title,
        presetId,
        std::move(presetLabel),
        exportController_.options()->options(),
        outPath,
        currentExporterRange(*activeSeq),
        allowOverwrite,
        /*presetWantsUpright=*/false,
        /*adaptUprightIfNeeded=*/false);
    if (!built.hasValue()) {
        setFeedback(fromStdString(built.error().message), true);
        return false;
    }

    entries_.push_back(std::move(built.value()));
    setFeedback(
        QStringLiteral("Added \"%1\" to the export queue.")
            .arg(QFileInfo(outPathStr).fileName()),
        false);
    scheduleSave();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    tryStartNext();
    return true;
}

QString ExportQueueController::defaultBatchFolder() const {
    const QString cur = exportController_.outputFilePath().trimmed();
    if (!cur.isEmpty()) {
        const QString dir = QFileInfo(cur).absolutePath();
        if (!dir.isEmpty()) {
            return QDir::toNativeSeparators(dir);
        }
    }
    QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (movies.isEmpty()) {
        movies = QDir::tempPath();
    }
    return QDir::toNativeSeparators(movies);
}

QString ExportQueueController::defaultBatchBaseName() const {
    return cleanStem(projectController_.projectName(), QStringLiteral("CutPro"));
}

QVariantList ExportQueueController::previewPresetBatch(const QStringList& presetIds,
                                                       const QString& folderPath,
                                                       const QString& baseName,
                                                       bool adaptUpright,
                                                       bool autoRenameExisting) const {
    QVariantList list;
    const core::Sequence* activeSeq = projectController_.activeSequence();
    const auto liveSnap = projectController_.snapshotPublisher().acquire();
    const QString folderStr = folderPath.trimmed().isEmpty() ? defaultBatchFolder() : folderPath.trimmed();
    const fs::path folder = toFsPath(folderStr);
    const QString stem = cleanStem(baseName.trimmed().isEmpty() ? defaultBatchBaseName() : baseName,
                                   QStringLiteral("CutPro"));

    std::vector<fs::path> reserved = reservedPaths();
    double durationSec = 0.0;
    if (liveSnap) {
        durationSec = liveSnap->totalDuration().toSecondsDouble();
        if (exportController_.useCustomRange() &&
            exportController_.rangeOutSeconds() > exportController_.rangeInSeconds()) {
            durationSec = std::max(
                0.0,
                std::min(durationSec, exportController_.rangeOutSeconds()) -
                    exportController_.rangeInSeconds());
        }
    }

    for (const QString& qid : presetIds) {
        const std::string pid = qid.trimmed().toStdString();
        const auto preset = presetRegistry_.findPreset(pid);
        if (!preset.has_value()) {
            continue;
        }
        const std::string slug = export_engine::presetFileSlug(pid);
        const QString fileStem = stem + QLatin1Char('_') + fromStdString(slug) +
                                 fromStdString(preset->recommendedExtension);
        const fs::path desired = folder / toFsPath(fileStem);
        const fs::path chosen = export_engine::uniqueOutputPathForQueue(
            desired, reserved, /*avoidExistingOnDisk=*/autoRenameExisting);
        reserved.push_back(chosen);

        std::error_code existsEc;
        const bool existsOnDisk = fs::exists(chosen, existsEc);

        export_engine::ExportSource src;
        if (activeSeq != nullptr) {
            src.width = activeSeq->width;
            src.height = activeSeq->height;
            src.frameRate = activeSeq->frameRate;
            if (adaptUpright && preset->wantsUpright && !preset->options.audioOnly() &&
                src.width > src.height) {
                src.width = 1080;
                src.height = 1920;
            }
        }
        src.seconds = std::max(durationSec, 1.0);

        QString summary;
        QString problem;
        if (!liveSnap || liveSnap->totalDuration().value() <= 0) {
            problem = QStringLiteral("The timeline is empty. Add a clip first.");
        } else if (const auto resolved = export_engine::resolveExport(preset->options, src);
                   resolved.hasValue()) {
            summary = fromStdString(export_engine::describeExportSettings(resolved.value()));
        } else {
            problem = fromStdString(resolved.error().message);
        }

        const QString chosenStr = fromFsPath(chosen);
        QVariantMap row;
        row.insert(QStringLiteral("presetId"), fromStdString(preset->id));
        row.insert(QStringLiteral("presetName"), fromStdString(preset->name));
        row.insert(QStringLiteral("outputPath"), chosenStr);
        row.insert(QStringLiteral("fileName"), QFileInfo(chosenStr).fileName());
        row.insert(QStringLiteral("summary"), summary);
        row.insert(QStringLiteral("existsOnDisk"), existsOnDisk);
        row.insert(QStringLiteral("problem"), problem);
        list.push_back(std::move(row));
    }
    return list;
}

int ExportQueueController::addPresetBatch(const QStringList& presetIds,
                                          const QString& folderPath,
                                          const QString& baseName,
                                          bool allowOverwrite,
                                          bool adaptUpright,
                                          bool autoRenameExisting) {
    clearOverwriteConflict();

    if (presetIds.isEmpty()) {
        setFeedback(QStringLiteral("Select at least one preset to add."), true);
        return 0;
    }

    const core::Sequence* activeSeq = projectController_.activeSequence();
    if (activeSeq == nullptr) {
        setFeedback(QStringLiteral("No active sequence to export."), true);
        return 0;
    }

    const QString folderStr = folderPath.trimmed().isEmpty() ? defaultBatchFolder() : folderPath.trimmed();
    const fs::path folder = toFsPath(folderStr);
    if (folder.empty()) {
        setFeedback(QStringLiteral("Choose a folder for the exported files."), true);
        return 0;
    }

    const QString stem = cleanStem(baseName.trimmed().isEmpty() ? defaultBatchBaseName() : baseName,
                                   QStringLiteral("CutPro"));
    auto sharedFrozenProject = std::make_shared<const core::Project>(projectController_.project());
    const auto customRange = currentExporterRange(*activeSeq);
    const std::string title = projectController_.projectName().trimmed().isEmpty()
                                  ? activeSeq->name
                                  : projectController_.projectName().trimmed().toStdString();

    std::vector<fs::path> reserved = reservedPaths();
    std::vector<ExportQueueEntry> staged;
    QStringList existingConflicts;

    for (const QString& qid : presetIds) {
        const std::string pid = qid.trimmed().toStdString();
        const auto preset = presetRegistry_.findPreset(pid);
        if (!preset.has_value()) {
            continue;
        }
        if (entries_.size() + staged.size() >= export_engine::kMaxExportQueueEntries) {
            setFeedback(
                QStringLiteral("The export queue is full (at most %1 items).")
                    .arg(export_engine::kMaxExportQueueEntries),
                true);
            return 0;
        }

        const std::string slug = export_engine::presetFileSlug(pid);
        const QString fileStem = stem + QLatin1Char('_') + fromStdString(slug) +
                                 fromStdString(preset->recommendedExtension);
        const fs::path desired = folder / toFsPath(fileStem);
        const fs::path chosen = export_engine::uniqueOutputPathForQueue(
            desired, reserved, /*avoidExistingOnDisk=*/autoRenameExisting);
        reserved.push_back(chosen);

        std::error_code existsEc;
        if (!allowOverwrite && !autoRenameExisting && fs::exists(chosen, existsEc)) {
            existingConflicts.push_back(fromFsPath(chosen));
        }

        const std::string entryId =
            "eq_" + std::to_string(nextEntryCounter_++) + "_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        auto built = export_engine::buildFrozenQueueEntry(
            sharedFrozenProject,
            activeSeq->id,
            entryId,
            title,
            preset->id,
            preset->name,
            preset->options,
            chosen,
            customRange,
            allowOverwrite,
            preset->wantsUpright,
            adaptUpright);
        if (!built.hasValue()) {
            setFeedback(fromStdString(built.error().message), true);
            return 0;
        }
        staged.push_back(std::move(built.value()));
    }

    if (staged.empty()) {
        setFeedback(QStringLiteral("Select at least one valid preset."), true);
        return 0;
    }

    if (!existingConflicts.isEmpty()) {
        hasOverwriteConflict_ = true;
        conflictFiles_ = existingConflicts;
        Q_EMIT conflictChanged();
        setFeedback(
            existingConflicts.size() == 1
                ? QStringLiteral("\"%1\" already exists. Choose Replace or Keep Both.")
                      .arg(QFileInfo(existingConflicts.front()).fileName())
                : QStringLiteral("%1 files already exist in this folder. Choose Replace or Keep Both.")
                      .arg(existingConflicts.size()),
            true);
        return 0;
    }

    const int addedCount = static_cast<int>(staged.size());
    for (auto& entry : staged) {
        entries_.push_back(std::move(entry));
    }

    setFeedback(
        addedCount == 1
            ? QStringLiteral("Added 1 preset to the export queue.")
            : QStringLiteral("Added %1 presets to the export queue.").arg(addedCount),
        false);
    scheduleSave();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    tryStartNext();
    return addedCount;
}

void ExportQueueController::pauseQueue() {
    if (isPaused_) {
        return;
    }
    isPaused_ = true;
    waitingForMemory_ = false;
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
}

void ExportQueueController::continueQueue() {
    const bool changed = isPaused_ || hasSavedQueuePrompt_;
    isPaused_ = false;
    hasSavedQueuePrompt_ = false;
    if (changed) {
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
    }
    tryStartNext();
}

bool ExportQueueController::moveUp(const QString& id) {
    const auto idxOpt = indexOfEntry(id.toStdString());
    if (!idxOpt.has_value() || *idxOpt == 0) {
        return false;
    }
    const std::size_t idx = *idxOpt;
    if (entries_[idx].state == ExportQueueState::Working ||
        entries_[idx - 1].state == ExportQueueState::Working) {
        return false;
    }
    std::swap(entries_[idx], entries_[idx - 1]);
    scheduleSave();
    Q_EMIT itemsChanged();
    return true;
}

bool ExportQueueController::moveDown(const QString& id) {
    const auto idxOpt = indexOfEntry(id.toStdString());
    if (!idxOpt.has_value() || *idxOpt + 1 >= entries_.size()) {
        return false;
    }
    const std::size_t idx = *idxOpt;
    if (entries_[idx].state == ExportQueueState::Working ||
        entries_[idx + 1].state == ExportQueueState::Working) {
        return false;
    }
    std::swap(entries_[idx], entries_[idx + 1]);
    scheduleSave();
    Q_EMIT itemsChanged();
    return true;
}

bool ExportQueueController::removeItem(const QString& id) {
    const auto idxOpt = indexOfEntry(id.toStdString());
    if (!idxOpt.has_value()) {
        return false;
    }
    if (entries_[*idxOpt].state == ExportQueueState::Working) {
        return false;
    }
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*idxOpt));
    if (waitingCount() == 0 && interruptedCount() == 0) {
        hasSavedQueuePrompt_ = false;
        waitingForMemory_ = false;
    }
    scheduleSave();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    return true;
}

bool ExportQueueController::cancelItem(const QString& id) {
    ExportQueueEntry* entry = findEntry(id.toStdString());
    if (entry == nullptr) {
        return false;
    }
    if (entry->state == ExportQueueState::Working) {
        cancellingId_ = entry->id;
        entry->statusText = "Cancelling...";
        entry->remainingText.clear();
        if (session_) {
            session_->cancel();
        }
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
        return true;
    }
    if (entry->state == ExportQueueState::Waiting) {
        entry->state = ExportQueueState::Cancelled;
        entry->progress01 = 0.0;
        entry->remainingText.clear();
        entry->statusText = "Cancelled";
        if (waitingCount() == 0) {
            waitingForMemory_ = false;
        }
        scheduleSave();
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
        return true;
    }
    return false;
}

void ExportQueueController::cancelCurrent() {
    if (!workingId_.empty()) {
        (void)cancelItem(fromStdString(workingId_));
    }
}

bool ExportQueueController::retryItem(const QString& id, bool allowOverwrite) {
    ExportQueueEntry* entry = findEntry(id.toStdString());
    if (entry == nullptr) {
        return false;
    }
    if (entry->state != ExportQueueState::Failed &&
        entry->state != ExportQueueState::Cancelled &&
        entry->state != ExportQueueState::Interrupted) {
        return false;
    }
    if (allowOverwrite) {
        entry->settings.allowOverwrite = true;
    } else {
        std::error_code ec;
        if (!entry->settings.allowOverwrite && fs::exists(entry->settings.outputPath, ec)) {
            hasOverwriteConflict_ = true;
            conflictFiles_ = QStringList{fromFsPath(entry->settings.outputPath)};
            Q_EMIT conflictChanged();
            setFeedback(
                QStringLiteral("\"%1\" already exists. Confirm Replace to retry overwriting it.")
                    .arg(fromFsPath(entry->settings.outputPath.filename())),
                true);
            return false;
        }
    }
    entry->state = ExportQueueState::Waiting;
    entry->progress01 = 0.0;
    entry->remainingText.clear();
    entry->errorText.clear();
    entry->statusText = "Waiting";
    scheduleSave();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    tryStartNext();
    return true;
}

int ExportQueueController::retryAllFailed(bool allowOverwrite) {
    int count = 0;
    for (auto& e : entries_) {
        if (e.state == ExportQueueState::Failed ||
            e.state == ExportQueueState::Cancelled ||
            e.state == ExportQueueState::Interrupted) {
            if (allowOverwrite) {
                e.settings.allowOverwrite = true;
            }
            e.state = ExportQueueState::Waiting;
            e.progress01 = 0.0;
            e.remainingText.clear();
            e.errorText.clear();
            e.statusText = "Waiting";
            ++count;
        }
    }
    if (count > 0) {
        scheduleSave();
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
        tryStartNext();
    }
    return count;
}

void ExportQueueController::retryInterruptedAndContinue() {
    for (auto& e : entries_) {
        if (e.state == ExportQueueState::Interrupted) {
            e.state = ExportQueueState::Waiting;
            e.progress01 = 0.0;
            e.remainingText.clear();
            e.errorText.clear();
            e.statusText = "Waiting";
        }
    }
    isPaused_ = false;
    hasSavedQueuePrompt_ = false;
    scheduleSave();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    tryStartNext();
}

void ExportQueueController::dismissSavedQueuePrompt() {
    if (hasSavedQueuePrompt_) {
        hasSavedQueuePrompt_ = false;
        Q_EMIT stateChanged();
    }
}

void ExportQueueController::clearSavedQueue() {
    hasSavedQueuePrompt_ = false;
    clearAll();
}

void ExportQueueController::dismissDamagedNotice() {
    if (!damagedQueueNotice_.isEmpty()) {
        damagedQueueNotice_.clear();
        Q_EMIT stateChanged();
    }
}

void ExportQueueController::clearFinished() {
    const auto before = entries_.size();
    std::erase_if(entries_, [](const ExportQueueEntry& e) {
        return e.state == ExportQueueState::Completed ||
               e.state == ExportQueueState::Cancelled;
    });
    if (entries_.size() != before) {
        scheduleSave();
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
    }
}

void ExportQueueController::clearAll() {
    const auto before = entries_.size();
    std::erase_if(entries_, [](const ExportQueueEntry& e) {
        return e.state != ExportQueueState::Working;
    });
    waitingForMemory_ = false;
    hasSavedQueuePrompt_ = false;
    if (entries_.empty()) {
        isPaused_ = false;
    }
    if (entries_.size() != before) {
        scheduleSave();
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
    }
}

void ExportQueueController::notifyExternalBusyChanged() {
    if (!shutDown_ && workingId_.empty() && !isPaused_ && waitingCount() > 0) {
        tryStartNext();
    } else {
        Q_EMIT stateChanged();
    }
}

void ExportQueueController::tryStartNext() {
    if (shutDown_ || !workingId_.empty() || (session_ && session_->isRunning())) {
        return;
    }
    if (isPaused_) {
        waitingForMemory_ = false;
        Q_EMIT stateChanged();
        return;
    }

    auto nextIt = std::find_if(entries_.begin(), entries_.end(), [](const ExportQueueEntry& e) {
        return e.state == ExportQueueState::Waiting;
    });
    if (nextIt == entries_.end()) {
        waitingForMemory_ = false;
        if (std::exchange(ranAnyInCurrentRun_, false)) {
            if (afterFinish_ == ExportQueueFinishAction::PlaySound) {
                triggerCompletionSound();
            }
            Q_EMIT queueFinished();
        }
        Q_EMIT stateChanged();
        return;
    }

    if (otherJob_ && otherJob_()) {
        Q_EMIT stateChanged();
        return;
    }

    if (isMemoryLow()) {
        if (!waitingForMemory_) {
            waitingForMemory_ = true;
            Q_EMIT itemsChanged();
            Q_EMIT stateChanged();
        }
        return;
    }

    waitingForMemory_ = false;
    ExportQueueEntry& entry = *nextIt;
    entry.state = ExportQueueState::Working;
    entry.progress01 = 0.0;
    entry.remainingText.clear();
    entry.errorText.clear();
    entry.statusText = "Starting...";

    workingId_ = entry.id;
    cancellingId_.clear();
    currentProgress_ = 0.0;
    ranAnyInCurrentRun_ = true;

    // Persist `Working` state immediately so an unexpected exit restores it as `Interrupted`.
    scheduleSave();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    Q_EMIT progressChanged();

    QPointer<ExportQueueController> self(this);
    const std::string entryId = entry.id;
    export_engine::ExportRuntimeHooks hooks;
    hooks.shouldThrottle = [self]() -> bool {
        return self != nullptr && self->playbackController_.isPlaying();
    };
    hooks.queryAvailableBytes = freeSpaceReader_;
    hooks.throttleSleepMs = throttleSleepMs_;

    export_engine::ExportSettings runSettings = entry.settings;
    if (runSettings.appDataRoot.empty()) {
        runSettings.appDataRoot = projectController_.appDataRoot();
    }

    const bool started = session_->startAsync(
        entry.frozenSnapshot,
        std::move(runSettings),
        [self, entryId](const export_engine::ExportProgress& prog) {
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self,
                [self, entryId, prog]() {
                    if (self && !self->shutDown_) {
                        self->onSessionProgress(entryId, prog);
                    }
                },
                Qt::QueuedConnection);
        },
        [self, entryId](core::Result<export_engine::ExportResult> result) {
            if (!self) {
                return;
            }
            QMetaObject::invokeMethod(
                self,
                [self, entryId, res = std::move(result)]() mutable {
                    if (self && !self->shutDown_) {
                        self->onSessionComplete(entryId, std::move(res));
                    }
                },
                Qt::QueuedConnection);
        },
        std::move(hooks));

    if (!started) {
        workingId_.clear();
        entry.state = ExportQueueState::Failed;
        entry.statusText = "Failed";
        entry.errorText = "Could not start the background export worker.";
        scheduleSave();
        Q_EMIT itemsChanged();
        Q_EMIT stateChanged();
        tryStartNext();
    }
}

void ExportQueueController::onSessionProgress(const std::string& entryId,
                                              const export_engine::ExportProgress& prog) {
    if (workingId_ != entryId) {
        return;
    }
    ExportQueueEntry* entry = findEntry(entryId);
    if (entry == nullptr || entry->state != ExportQueueState::Working) {
        return;
    }
    if (cancellingId_ == entryId) {
        return;
    }

    const double p = std::clamp(prog.progress01, 0.0, 1.0);
    QString status =
        (prog.totalFrames > 0 && prog.phase == export_engine::ExportPhase::Encoding)
            ? QStringLiteral("Frame %1 of %2").arg(prog.currentFrame).arg(prog.totalFrames)
            : phaseToStatus(prog.phase);
    if (prog.attempt > 1) {
        status += QStringLiteral(" (smaller size, try %1)").arg(prog.attempt);
    }

    QString left;
    if (prog.phase == export_engine::ExportPhase::Encoding &&
        prog.elapsedSeconds > 1.5 && p > 0.02) {
        left = QStringLiteral("About %1 left")
                   .arg(durationText(prog.elapsedSeconds * (1.0 - p) / p));
    }

    entry->progress01 = p;
    entry->statusText = status.toStdString();
    entry->remainingText = left.toStdString();
    currentProgress_ = p;

    Q_EMIT progressChanged();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
}

void ExportQueueController::onSessionComplete(const std::string& entryId,
                                              core::Result<export_engine::ExportResult> result) {
    const bool wasCancelling = (cancellingId_ == entryId);
    const bool wasClosing = interruptingForClose_;
    if (workingId_ == entryId) {
        workingId_.clear();
    }
    if (cancellingId_ == entryId) {
        cancellingId_.clear();
    }
    currentProgress_ = 0.0;

    ExportQueueEntry* entry = findEntry(entryId);
    QString outPathStr;
    QString notifyMsg;
    bool succeeded = false;

    if (entry != nullptr) {
        entry->remainingText.clear();
        if (result.hasValue() && !wasCancelling && !wasClosing) {
            succeeded = true;
            const auto& done = result.value();
            entry->state = ExportQueueState::Completed;
            entry->progress01 = 1.0;
            entry->outputBytes = done.fileBytes;
            entry->bypassedProxies = done.bypassedProxies;
            entry->errorText.clear();

            QString detail =
                done.encodedVideoFrames > 0
                    ? QStringLiteral("Done: %1 x %2, %3")
                          .arg(done.width)
                          .arg(done.height)
                          .arg(fileSizeText(done.fileBytes))
                    : QStringLiteral("Done: %1").arg(fileSizeText(done.fileBytes));
            if (!done.withinMaxFileBytes) {
                detail += QStringLiteral(" (smallest possible)");
            }
            entry->statusText = detail.toStdString();
            outPathStr = fromFsPath(done.outputPath);
            notifyMsg = detail;
        } else if (wasClosing) {
            entry->state = ExportQueueState::Interrupted;
            entry->progress01 = 0.0;
            entry->statusText = "Interrupted";
            entry->errorText = "Interrupted when CutPro closed.";
            notifyMsg = fromStdString(entry->errorText);
        } else if (wasCancelling) {
            entry->state = ExportQueueState::Cancelled;
            entry->progress01 = 0.0;
            entry->statusText = "Cancelled";
            entry->errorText.clear();
            notifyMsg = QStringLiteral("Cancelled");
        } else {
            entry->state = ExportQueueState::Failed;
            entry->progress01 = 0.0;
            entry->statusText = "Failed";
            entry->errorText = result.hasValue() ? "Export stopped." : result.error().message;
            notifyMsg = fromStdString(entry->errorText);
        }
    }

    scheduleSave();
    Q_EMIT progressChanged();
    Q_EMIT itemsChanged();
    Q_EMIT stateChanged();
    Q_EMIT entryFinished(fromStdString(entryId), succeeded, outPathStr, notifyMsg);

    // One failed or cancelled entry never stops the remaining waiting entries!
    if (!wasClosing) {
        tryStartNext();
    }
}

void ExportQueueController::stopCompletionSound() {
    if (soundWorker_.joinable()) {
        soundWorker_.request_stop();
        soundWorker_.join();
    }
}

void ExportQueueController::triggerCompletionSound() {
    completionSoundCount_.fetch_add(1, std::memory_order_acq_rel);
    if (soundCallbackForTesting_) {
        soundCallbackForTesting_();
    }
    stopCompletionSound();
    soundWorker_ = std::jthread([](std::stop_token stop) {
        const std::vector<float> samples =
            audio::renderSoundLibraryItem("sfx_notification", stop);
        if (samples.empty() || stop.stop_requested()) {
            return;
        }
        const std::size_t totalFrames = samples.size() / 2U;
        audio::MasterAudioClock clock(48000);
        audio::LockFreePcmRingBuffer ring(std::max<std::size_t>(65536U, totalFrames + 4800U));
        (void)ring.write(samples.data(), totalFrames);

        audio::AudioOutputDevice device(clock, ring);
        if (!device.openDefaultDevice().hasValue()) {
            return;
        }
        clock.seekSamples(0);
        clock.play();
        if (!device.start().hasValue()) {
            return;
        }
        while (!stop.stop_requested() &&
               clock.currentSample() < static_cast<std::int64_t>(totalFrames)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        device.stop();
        device.close();
    });
}

} // namespace cutpro::app
