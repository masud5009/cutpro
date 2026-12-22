#include "controllers/caption_controller.h"

#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/serialization/subtitle_io.h>

#include <QColor>
#include <QMetaObject>
#include <QPointer>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] std::filesystem::path qStringToPath(const QString& s) {
    const QByteArray u8 = s.toUtf8();
    return std::filesystem::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString pathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

[[nodiscard]] QString stdStrToQString(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] core::ColorRGBA parseHexColor(const QString& hex, core::ColorRGBA fallback) {
    const QColor qc(hex.trimmed());
    if (!qc.isValid()) {
        return fallback;
    }
    return core::ColorRGBA{
        static_cast<float>(qc.redF()),
        static_cast<float>(qc.greenF()),
        static_cast<float>(qc.blueF()),
        static_cast<float>(qc.alphaF()),
    };
}

[[nodiscard]] QString phaseLabel(ai::TranscribePhase phase) {
    switch (phase) {
        case ai::TranscribePhase::ExtractingAudio:
            return QStringLiteral("Extracting 16 kHz Audio...");
        case ai::TranscribePhase::Transcribing:
            return QStringLiteral("Transcribing Speech (whisper.cpp)...");
        case ai::TranscribePhase::AligningWords:
            return QStringLiteral("Aligning Word Timestamps...");
        case ai::TranscribePhase::Completed:
        default:
            return QStringLiteral("Completed");
    }
}

} // namespace

CaptionController::CaptionController(ProjectController& projectController,
                                     PlaybackController& playbackController,
                                     TimelineController& timelineController,
                                     QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      timelineController_(timelineController),
      modelManager_(
          ai::EphemeralModelManager::defaultWhisperModelsDirectory(projectController.appDataRoot())),
      transcriber_(modelManager_) {
    std::error_code ec;
    std::filesystem::create_directories(modelManager_.whisperModelsDirectory(), ec);

    connect(&projectController_, &ProjectController::projectReset, this, &CaptionController::rebuildCueList);
    connect(&projectController_, &ProjectController::projectMutated, this, &CaptionController::rebuildCueList);

    rebuildCueList();
}

CaptionController::~CaptionController() {
    shutdown();
}

void CaptionController::shutdown() {
    transcriber_.cancelAsync();
    transcriber_.waitForIdle();
    syncResidencySnapshot();
}

void CaptionController::setTranscriptionBackendForTesting(
    std::shared_ptr<ai::ITranscriptionBackend> backend) {
    transcriber_.setBackend(std::move(backend));
}

QVariantList CaptionController::modelPresets() const {
    QVariantList list;
    for (const ai::WhisperModelPreset& p : ai::EphemeralModelManager::builtInWhisperPresets()) {
        const std::filesystem::path resolved = modelManager_.resolveWhisperModelPath(p.id);
        const bool avail = modelManager_.isWhisperModelAvailableOnDisk(p.id);
        QVariantMap m;
        m.insert(QStringLiteral("id"), stdStrToQString(p.id));
        m.insert(QStringLiteral("name"), stdStrToQString(p.displayName));
        m.insert(QStringLiteral("fileName"), stdStrToQString(p.fileName));
        m.insert(QStringLiteral("estimatedMb"),
                 static_cast<int>(p.estimatedBytes / (1024ULL * 1024ULL)));
        m.insert(QStringLiteral("availableOnDisk"), avail);
        m.insert(QStringLiteral("resolvedPath"), pathToQString(resolved));
        list.push_back(std::move(m));
    }
    return list;
}

void CaptionController::setSelectedModelId(const QString& id) {
    const QString trimmed = id.trimmed();
    if (!trimmed.isEmpty() && selectedModelId_ != trimmed) {
        selectedModelId_ = trimmed;
        Q_EMIT modelStatusChanged();
    }
}

void CaptionController::setCustomModelFilePath(const QString& path) {
    const QString trimmed = path.trimmed();
    if (customModelFilePath_ != trimmed) {
        customModelFilePath_ = trimmed;
        Q_EMIT modelStatusChanged();
    }
}

void CaptionController::setCustomModelFileUrl(const QUrl& fileUrl) {
    setCustomModelFilePath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool CaptionController::selectedModelAvailable() const {
    const std::filesystem::path customP =
        customModelFilePath_.isEmpty() ? std::filesystem::path{} : qStringToPath(customModelFilePath_);
    return modelManager_.isWhisperModelAvailableOnDisk(selectedModelId_.toStdString(), customP);
}

QString CaptionController::modelStatusHint() const {
    const std::filesystem::path customP =
        customModelFilePath_.isEmpty() ? std::filesystem::path{} : qStringToPath(customModelFilePath_);
    const std::filesystem::path target =
        modelManager_.resolveWhisperModelPath(selectedModelId_.toStdString(), customP);
    if (modelManager_.isWhisperModelAvailableOnDisk(selectedModelId_.toStdString(), customP)) {
        return QStringLiteral("Ready on disk: ") + pathToQString(target.filename());
    }
    return QStringLiteral("Place GGML .bin at: ") + pathToQString(target);
}

QVariantList CaptionController::supportedLanguages() const {
    auto item = [](const char* code, const char* label) {
        QVariantMap m;
        m.insert(QStringLiteral("code"), QString::fromUtf8(code));
        m.insert(QStringLiteral("label"), QString::fromUtf8(label));
        return m;
    };
    return {
        item("auto", "Auto Detect"),
        item("en", "English (en)"),
        item("bn", "বাংলা / Bangla (bn)"),
        item("hi", "Hindi (hi)"),
        item("es", "Spanish (es)"),
        item("fr", "French (fr)"),
        item("ar", "Arabic (ar)"),
        item("ja", "Japanese (ja)"),
        item("zh", "Chinese (zh)"),
    };
}

void CaptionController::setSelectedLanguage(const QString& langCode) {
    const QString c = langCode.trimmed().isEmpty() ? QStringLiteral("auto") : langCode.trimmed();
    if (selectedLanguage_ != c) {
        selectedLanguage_ = c;
        Q_EMIT settingsChanged();
    }
}

void CaptionController::setSourceMode(int mode) {
    const int clamped = (mode == 1) ? 1 : 0;
    if (sourceMode_ != clamped) {
        sourceMode_ = clamped;
        Q_EMIT settingsChanged();
    }
}

void CaptionController::setWordHighlightEnabled(bool enabled) {
    if (wordHighlightEnabled_ != enabled) {
        wordHighlightEnabled_ = enabled;
        Q_EMIT settingsChanged();
        pushConfiguredStyleToExistingTrack("caption_style_wh");
    }
}

void CaptionController::setWordHighlightPillEnabled(bool enabled) {
    if (wordHighlightPillEnabled_ != enabled) {
        wordHighlightPillEnabled_ = enabled;
        Q_EMIT settingsChanged();
        pushConfiguredStyleToExistingTrack("caption_style_pill");
    }
}

void CaptionController::setHighlightColorHex(const QString& hex) {
    const QString cleaned = hex.trimmed();
    if (!cleaned.isEmpty() && highlightColorHex_ != cleaned) {
        highlightColorHex_ = cleaned;
        Q_EMIT settingsChanged();
        pushConfiguredStyleToExistingTrack("caption_style_color");
    }
}

core::CaptionStyle CaptionController::buildConfiguredStyle() const {
    core::CaptionStyle st = core::CaptionStyle::defaultAutoCaptionStyle();
    st.wordHighlightEnabled = wordHighlightEnabled_;
    st.wordHighlightPillEnabled = wordHighlightPillEnabled_;
    st.highlightColor = parseHexColor(highlightColorHex_, st.highlightColor);
    return st;
}

void CaptionController::pushConfiguredStyleToExistingTrack(const std::string& mergeKey) {
    if (captionCues_.isEmpty()) {
        return;
    }
    (void)projectController_.executeCommand(std::make_unique<core::ApplyCaptionTrackStyleCommand>(
        projectController_.activeSequenceId(), buildConfiguredStyle(), mergeKey));
}

void CaptionController::refreshModelStatus() {
    Q_EMIT modelStatusChanged();
}

void CaptionController::syncResidencySnapshot() {
    const bool loaded = modelManager_.isLoaded();
    const double mb =
        static_cast<double>(modelManager_.loadedBytes()) / (1024.0 * 1024.0);
    if (modelCurrentlyLoaded_ != loaded || std::abs(loadedModelMb_ - mb) > 0.01) {
        modelCurrentlyLoaded_ = loaded;
        loadedModelMb_ = mb;
        Q_EMIT residencyChanged();
    }
}

QString CaptionController::formatCueRangeText(double startSec, double endSec) {
    auto fmt = [](double sec) {
        const double s = std::max(0.0, sec);
        const int mins = static_cast<int>(std::floor(s)) / 60;
        const double rem = s - static_cast<double>(mins * 60);
        return QStringLiteral("%1:%2")
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(rem, 4, 'f', 1, QLatin1Char('0'));
    };
    return fmt(startSec) + QStringLiteral(" → ") + fmt(endSec);
}

void CaptionController::rebuildCueList() {
    QVariantList nextList;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        int idx = 1;
        for (const core::Track& track : seq->tracks) {
            if (track.type != core::TrackType::Caption) {
                continue;
            }
            for (const core::Clip& clip : track.clips) {
                const auto* ts = std::get_if<core::TextClipSource>(&clip.source);
                if (ts == nullptr) {
                    continue;
                }
                const double startSec = clip.timelineStart.toSecondsDouble();
                const double durSec = clip.duration.toSecondsDouble();
                const double endSec = startSec + durSec;
                const std::string& body =
                    (ts->captionData.has_value() && !ts->captionData->fullText.empty())
                        ? ts->captionData->fullText
                        : ts->text;
                const int wCount = ts->captionData.has_value()
                                       ? static_cast<int>(ts->captionData->words.size())
                                       : 0;

                QVariantMap row;
                row.insert(QStringLiteral("clipId"), stdStrToQString(clip.id.value()));
                row.insert(QStringLiteral("index"), idx++);
                row.insert(QStringLiteral("startSec"), startSec);
                row.insert(QStringLiteral("endSec"), endSec);
                row.insert(QStringLiteral("durationSec"), durSec);
                row.insert(QStringLiteral("timeRangeText"), formatCueRangeText(startSec, endSec));
                row.insert(QStringLiteral("text"), stdStrToQString(body));
                row.insert(QStringLiteral("wordCount"), wCount);
                nextList.push_back(std::move(row));
            }
        }
    }

    captionCues_ = std::move(nextList);
    Q_EMIT cuesChanged();
}

bool CaptionController::startAutoCaptions() {
    if (isTranscribing_ || transcriber_.isRunning()) {
        return false;
    }

    const auto snap = projectController_.snapshotPublisher().acquire();
    if (!snap || snap->totalDuration().value() <= 0) {
        projectController_.setStatusMessage(
            QStringLiteral("Add video or audio to the timeline before generating captions"));
        return false;
    }

    ai::TranscribeJobRequest req;
    const std::filesystem::path customP =
        customModelFilePath_.isEmpty() ? std::filesystem::path{} : qStringToPath(customModelFilePath_);
    req.modelPath =
        modelManager_.resolveWhisperModelPath(selectedModelId_.toStdString(), customP);
    req.options.language = selectedLanguage_.toStdString();
    req.sequenceSnapshot = snap;
    req.mediaPathResolver = [](const core::MediaAsset& asset) { return asset.filePath; };

    if (sourceMode_ == 1) {
        const QString selCid = timelineController_.selectedClipId();
        if (selCid.isEmpty()) {
            projectController_.setStatusMessage(
                QStringLiteral("Select a clip on the timeline first (or switch Source to Timeline)"));
            return false;
        }
        const auto found = snap->findClip(core::ClipId{selCid.toStdString()});
        if (!found.has_value() || found->clip == nullptr) {
            projectController_.setStatusMessage(QStringLiteral("Selected clip not found"));
            return false;
        }
        req.sequenceRange = found->clip->timelineRange();
        req.segmentation.timelineOffset = found->clip->timelineStart;
    }

    isTranscribing_ = true;
    progress_ = 0.01;
    phaseText_ = QStringLiteral("Starting Auto Captions...");
    Q_EMIT transcriptionStateChanged();

    QPointer<CaptionController> weakSelf(this);
    const core::SequenceId targetSeqId = projectController_.activeSequenceId();
    const core::CaptionStyle chosenStyle = buildConfiguredStyle();
    const bool replaceTrack = (sourceMode_ == 0);

    const bool launched = transcriber_.startAsync(
        std::move(req),
        [weakSelf](const ai::TranscribeProgress& prog) {
            if (!weakSelf) return;
            const bool loadedNow = weakSelf->modelManager_.isLoaded();
            const double mbNow =
                static_cast<double>(weakSelf->modelManager_.loadedBytes()) /
                (1024.0 * 1024.0);
            QMetaObject::invokeMethod(
                weakSelf.data(),
                [weakSelf, prog, loadedNow, mbNow]() {
                    if (!weakSelf) return;
                    weakSelf->progress_ = prog.overallProgress01;
                    weakSelf->phaseText_ = phaseLabel(prog.phase);
                    Q_EMIT weakSelf->transcriptionStateChanged();
                    if (weakSelf->modelCurrentlyLoaded_ != loadedNow ||
                        std::abs(weakSelf->loadedModelMb_ - mbNow) > 0.01) {
                        weakSelf->modelCurrentlyLoaded_ = loadedNow;
                        weakSelf->loadedModelMb_ = mbNow;
                        Q_EMIT weakSelf->residencyChanged();
                    }
                },
                Qt::QueuedConnection);
        },
        [weakSelf, targetSeqId, chosenStyle, replaceTrack](
            core::Result<ai::TranscribeJobResult> result) {
            if (!weakSelf) return;
            QMetaObject::invokeMethod(
                weakSelf.data(),
                [weakSelf, targetSeqId, chosenStyle, replaceTrack, res = std::move(result)]() mutable {
                    if (!weakSelf) return;
                    weakSelf->isTranscribing_ = false;
                    weakSelf->syncResidencySnapshot();

                    if (!res) {
                        if (res.error().code == core::ErrorCode::Cancelled) {
                            weakSelf->progress_ = 0.0;
                            weakSelf->phaseText_ = QStringLiteral("Cancelled");
                            weakSelf->projectController_.setStatusMessage(
                                QStringLiteral("Auto Captions cancelled"));
                        } else {
                            weakSelf->progress_ = 0.0;
                            weakSelf->phaseText_ = QStringLiteral("Failed");
                            weakSelf->projectController_.setStatusMessage(
                                QStringLiteral("Auto Captions failed: ") +
                                stdStrToQString(res.error().message));
                        }
                        Q_EMIT weakSelf->transcriptionStateChanged();
                        return;
                    }

                    weakSelf->progress_ = 1.0;
                    weakSelf->phaseText_ = QStringLiteral("Done");
                    Q_EMIT weakSelf->transcriptionStateChanged();

                    const std::size_t nCues = res->cues.size();
                    if (nCues == 0) {
                        weakSelf->projectController_.setStatusMessage(
                            QStringLiteral("No speech detected in audio"));
                        return;
                    }

                    if (weakSelf->projectController_.executeCommand(
                            std::make_unique<core::GenerateCaptionsCommand>(
                                targetSeqId,
                                std::move(res->cues),
                                chosenStyle,
                                replaceTrack))) {
                        weakSelf->playbackController_.requestFrameRefresh();
                        weakSelf->projectController_.setStatusMessage(
                            QStringLiteral("Generated %1 auto-caption cues").arg(nCues));
                    }
                },
                Qt::QueuedConnection);
        });

    if (!launched) {
        isTranscribing_ = false;
        phaseText_ = QStringLiteral("Idle");
        Q_EMIT transcriptionStateChanged();
        return false;
    }
    return true;
}

void CaptionController::cancelAutoCaptions() {
    if (isTranscribing_ || transcriber_.isRunning()) {
        transcriber_.cancelAsync();
    }
}

bool CaptionController::importSubtitlesUrl(const QUrl& fileUrl) {
    return importSubtitlesPath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool CaptionController::importSubtitlesPath(const QString& filePath) {
    const std::filesystem::path fsPath = qStringToPath(filePath.trimmed());
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational targetRate = (seq != nullptr) ? seq->frameRate : core::Rational{1000, 1};

    auto loadedRes = core::SubtitleIo::loadSubtitleFile(fsPath, targetRate);
    if (!loadedRes) {
        projectController_.setStatusMessage(QStringLiteral("Subtitle import failed: ") +
                                            stdStrToQString(loadedRes.error().message));
        return false;
    }

    const std::size_t count = loadedRes->size();
    if (!projectController_.executeCommand(std::make_unique<core::GenerateCaptionsCommand>(
            projectController_.activeSequenceId(),
            std::move(loadedRes.value()),
            buildConfiguredStyle(),
            /*replaceExistingCaptions=*/true))) {
        return false;
    }

    playbackController_.requestFrameRefresh();
    projectController_.setStatusMessage(
        QStringLiteral("Imported %1 captions from %2")
            .arg(count)
            .arg(pathToQString(fsPath.filename())));
    return true;
}

bool CaptionController::exportSubtitlesUrl(const QUrl& fileUrl) {
    return exportSubtitlesPath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

bool CaptionController::exportSubtitlesPath(const QString& filePath) {
    std::filesystem::path fsPath = qStringToPath(filePath.trimmed());
    if (fsPath.empty()) {
        return false;
    }
    if (!fsPath.has_extension()) {
        fsPath.replace_extension(".srt");
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }

    const std::vector<core::TimedCaptionCue> cues = core::extractCaptionCuesFromSequence(*seq);
    if (cues.empty()) {
        projectController_.setStatusMessage(QStringLiteral("No captions on timeline to export"));
        return false;
    }

    const auto saveRes = core::SubtitleIo::saveSubtitleFile(cues, fsPath);
    if (!saveRes) {
        projectController_.setStatusMessage(QStringLiteral("Subtitle export failed: ") +
                                            stdStrToQString(saveRes.error().message));
        return false;
    }

    projectController_.setStatusMessage(
        QStringLiteral("Exported %1 captions to %2")
            .arg(cues.size())
            .arg(pathToQString(fsPath.filename())));
    return true;
}

bool CaptionController::updateCueText(const QString& clipId, const QString& newText) {
    const QString trimmed = newText.trimmed();
    if (clipId.trimmed().isEmpty() || trimmed.isEmpty()) {
        return false;
    }

    const bool ok = projectController_.executeCommand(
        std::make_unique<core::UpdateCaptionCueCommand>(
            projectController_.activeSequenceId(),
            core::ClipId{clipId.trimmed().toStdString()},
            trimmed.toStdString()));
    if (ok) {
        playbackController_.requestFrameRefresh();
    }
    return ok;
}

bool CaptionController::updateCueTiming(const QString& clipId,
                                        double newStartSeconds,
                                        double newDurationSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || clipId.trimmed().isEmpty()) {
        return false;
    }

    const core::Rational fps = seq->frameRate;
    const auto startFrames = static_cast<std::int64_t>(
        std::llround(std::max(0.0, newStartSeconds) * fps.toDouble()));
    const auto durFrames = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(std::max(0.04, newDurationSeconds) * fps.toDouble())));

    const bool ok = projectController_.executeCommand(
        std::make_unique<core::UpdateCaptionCueCommand>(
            projectController_.activeSequenceId(),
            core::ClipId{clipId.trimmed().toStdString()},
            std::nullopt,
            core::RationalTime{startFrames, fps},
            core::RationalTime{durFrames, fps},
            "cue_timing_" + clipId.trimmed().toStdString()));
    if (ok) {
        playbackController_.requestFrameRefresh();
    }
    return ok;
}

bool CaptionController::deleteCue(const QString& clipId) {
    if (clipId.trimmed().isEmpty()) {
        return false;
    }
    core::DeleteClipOptions opts;
    opts.ripplePolicy = core::RipplePolicy::ForceFree;
    const bool ok = projectController_.executeCommand(std::make_unique<core::DeleteClipCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.trimmed().toStdString()},
        opts));
    if (ok) {
        playbackController_.requestFrameRefresh();
    }
    return ok;
}

void CaptionController::seekToCue(const QString& clipId) {
    for (const QVariant& item : captionCues_) {
        const QVariantMap m = item.toMap();
        if (m.value(QStringLiteral("clipId")).toString() == clipId) {
            timelineController_.selectClip(clipId);
            playbackController_.seekSeconds(m.value(QStringLiteral("startSec")).toDouble());
            return;
        }
    }
}

} // namespace cutpro::app
