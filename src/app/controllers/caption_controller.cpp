#include "controllers/caption_controller.h"

#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/model/text_preset.h>
#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/core/timeline/caption_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <QColor>
#include <QDesktopServices>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <iterator>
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

[[nodiscard]] QString colorHex(const core::ColorRGBA& c) {
    return QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f), std::clamp(c.g, 0.0f, 1.0f), std::clamp(c.b, 0.0f, 1.0f))
        .name(QColor::HexRgb)
        .toUpper();
}

[[nodiscard]] core::Result<void> withoutValue(const core::Error& error) {
    return core::Err(error.code, error.message);
}

template <typename T>
[[nodiscard]] core::Result<void> withoutValue(const core::Result<T>& result) {
    return result ? core::Result<void>::ok() : withoutValue(result.error());
}

[[nodiscard]] QString languageLabel(const std::string& code) {
    const QString text = stdStrToQString(code);
    const QLocale::Language language =
        QLocale::codeToLanguage(text.section(QLatin1Char('_'), 0, 0), QLocale::AnyLanguageCode);
    return language == QLocale::AnyLanguage
               ? text
               : QStringLiteral("%1 (%2)").arg(QLocale::languageToString(language), text);
}

constexpr float kPlacementY[3] = {-0.36f, 0.0f, 0.34f}; // Top, middle, bottom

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

    worker_.setMaxThreadCount(1);

    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        ++projectEpoch_; // Results of running jobs belong to the project that was open
        cancelAutoCaptions();
        cancelJobs();
        rebuildCueList();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, &CaptionController::rebuildCueList);

    rebuildCueList();
}

CaptionController::~CaptionController() {
    shutdown();
}

void CaptionController::shutdown() {
    transcriber_.cancelAsync();
    transcriber_.waitForIdle();
    jobStop_.request_stop();
    worker_.waitForDone();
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
    if (style_.wordHighlightEnabled != enabled) {
        editCaptionStyle([enabled](core::CaptionStyle& s) { s.wordHighlightEnabled = enabled; },
                         "caption_style_wh");
    }
}

void CaptionController::setWordHighlightPillEnabled(bool enabled) {
    if (style_.wordHighlightPillEnabled != enabled) {
        editCaptionStyle([enabled](core::CaptionStyle& s) { s.wordHighlightPillEnabled = enabled; },
                         "caption_style_pill");
    }
}

QString CaptionController::highlightColorHex() const {
    return colorHex(style_.highlightColor);
}

void CaptionController::setHighlightColorHex(const QString& hex) {
    const core::ColorRGBA color = parseHexColor(hex, style_.highlightColor);
    if (color != style_.highlightColor) {
        editCaptionStyle([color](core::CaptionStyle& s) { s.highlightColor = color; },
                         "caption_style_color");
    }
}

QString CaptionController::activeTemplateId() const {
    for (const core::TextPreset& p : core::TextPresetCatalog::builtInPresets()) {
        if (p.category == core::TextPresetCategory::Caption && p.source.style == style_) {
            return stdStrToQString(p.id);
        }
    }
    return {};
}

void CaptionController::setCaptionFontSize(double px) {
    if (!std::isfinite(px)) {
        return;
    }
    const auto size = static_cast<float>(std::clamp(px, 16.0, 180.0));
    if (size != style_.fontSize) {
        editCaptionStyle([size](core::CaptionStyle& s) { s.fontSize = size; }, "caption_style_size");
    }
}

int CaptionController::captionPlacement() const noexcept {
    for (int i = 0; i < 3; ++i) {
        if (std::abs(position_.x) < 0.005f && std::abs(position_.y - kPlacementY[i]) < 0.005f) {
            return i;
        }
    }
    return -1;
}

void CaptionController::setCaptionPlacement(int placement) {
    if (placement >= 0 && placement < 3 && placement != captionPlacement()) {
        editCaptionStyle(
            [](core::CaptionStyle&) {}, "caption_style_place", core::Vec2{0.0f, kPlacementY[placement]});
    }
}

bool CaptionController::applyTemplate(const QString& presetId) {
    const core::TextPreset* preset = core::TextPresetCatalog::find(presetId.toStdString());
    if (preset == nullptr || preset->category != core::TextPresetCategory::Caption) {
        return false;
    }
    return editCaptionStyle([style = preset->source.style](core::CaptionStyle& s) { s = style; }, "");
}

bool CaptionController::applySelectedCueStyleToAll() {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::ClipId id{timelineController_.selectedClipId().toStdString()};
    if (seq == nullptr) {
        return false;
    }
    for (const core::Track& track : seq->tracks) {
        for (const core::Clip& clip : track.clips) {
            const auto* ts = std::get_if<core::TextClipSource>(&clip.source);
            if (track.type == core::TrackType::Caption && clip.id == id && ts != nullptr) {
                const core::RationalTime zero{0, clip.duration.rate()};
                return editCaptionStyle([style = ts->style](core::CaptionStyle& s) { s = style; },
                                        "",
                                        clip.transform.evaluatePosition(zero));
            }
        }
    }
    return false;
}

bool CaptionController::editCaptionStyle(const std::function<void(core::CaptionStyle&)>& edit,
                                         const std::string& mergeKey,
                                         std::optional<core::Vec2> position) {
    if (!captionCues_.isEmpty()) {
        // `rebuildCueList` picks the new look up from the timeline
        const bool ok =
            projectController_.executeCommand(std::make_unique<core::ApplyCaptionTrackStyleCommand>(
                projectController_.activeSequenceId(), edit, mergeKey, position));
        if (ok) {
            playbackController_.requestFrameRefresh();
        }
        return ok;
    }
    edit(style_);
    position_ = position.value_or(position_);
    Q_EMIT settingsChanged();
    return true;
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
    const core::Sequence* active = projectController_.activeSequence();
    std::vector<core::Track> tracks;
    if (active != nullptr) {
        std::copy_if(active->tracks.begin(), active->tracks.end(), std::back_inserter(tracks), [](const core::Track& t) {
            return t.type == core::TrackType::Caption;
        });
    }
    if (tracks == shownTracks_) {
        return; // Every edit of the project ends up here; a new list would close open text fields
    }
    shownTracks_ = std::move(tracks);

    QVariantList nextList;
    hasTranslations_ = false;
    const core::CaptionLanguages oldLanguages = languages_;
    const core::CaptionStyle oldStyle = style_;
    const core::Vec2 oldPosition = position_;
    {
        int idx = 1;
        for (const core::Track& track : shownTracks_) {
            for (const core::Clip& clip : track.clips) {
                const auto* ts = std::get_if<core::TextClipSource>(&clip.source);
                if (ts == nullptr) {
                    continue;
                }
                if (nextList.isEmpty()) {
                    style_ = ts->style;
                    position_ =
                        clip.transform.evaluatePosition(core::RationalTime{0, clip.duration.rate()});
                    languages_ = ts->captionData.has_value() ? ts->captionData->languages : languages_;
                }
                const std::string translation =
                    ts->captionData.has_value() ? ts->captionData->translation : std::string();
                hasTranslations_ = hasTranslations_ || !translation.empty();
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
                row.insert(QStringLiteral("translation"), stdStrToQString(translation));
                row.insert(QStringLiteral("wordCount"), wCount);
                nextList.push_back(std::move(row));
            }
        }
    }

    transcript_ = active != nullptr ? core::transcriptWords(*active) : std::vector<core::TranscriptWord>();
    fillerCount_ = static_cast<int>(
        std::count_if(transcript_.begin(), transcript_.end(), [](const auto& w) { return w.filler; }));
    QStringList marked;
    for (std::size_t i = 0; i < transcript_.size(); ++i) {
        if (!transcript_[i].emphasized) {
            continue;
        }
        const QString text = stdStrToQString(core::normalizedWord(transcript_[i].text));
        const bool continues = i > 0 && transcript_[i - 1].emphasized &&
                               transcript_[i - 1].ref.cueId == transcript_[i].ref.cueId;
        if (continues && !marked.isEmpty()) {
            marked.back() += QLatin1Char(' ') + text;
        } else {
            marked.push_back(text);
        }
    }
    // Two keywords next to each other look like a phrase, unless one of them also stands alone
    QStringList keywords;
    for (const QString& entry : marked) {
        const QStringList parts = entry.split(QLatin1Char(' '));
        const bool separate = parts.size() > 1 && std::any_of(parts.begin(), parts.end(), [&](const QString& p) {
            return marked.contains(p);
        });
        keywords += separate ? parts : QStringList{entry};
    }
    keywords.removeDuplicates();
    keywords_ = keywords.join(QStringLiteral(", "));

    captionCues_ = std::move(nextList);
    Q_EMIT cuesChanged();
    if (style_ != oldStyle || position_ != oldPosition || languages_ != oldLanguages) {
        Q_EMIT settingsChanged();
    }
}

std::optional<ai::TranscribeJobRequest> CaptionController::newRequest() {
    const auto snapshot = projectController_.snapshotPublisher().acquire();
    if (!snapshot || snapshot->totalDuration().value() <= 0) {
        projectController_.setStatusMessage(
            QStringLiteral("Add video or audio to the timeline before generating captions"));
        return std::nullopt;
    }
    ai::TranscribeJobRequest request;
    request.modelPath = modelManager_.resolveWhisperModelPath(
        selectedModelId_.toStdString(),
        customModelFilePath_.isEmpty() ? std::filesystem::path{} : qStringToPath(customModelFilePath_));
    request.options.language = selectedLanguage_.toStdString();
    request.sequenceSnapshot = snapshot;
    request.mediaPathResolver = [](const core::MediaAsset& asset) { return asset.filePath; };
    return request;
}

bool CaptionController::transcribe(ai::TranscribeJobRequest request,
                                   const QString& what,
                                   std::function<void(Cues)> finish) {
    if (isTranscribing_ || transcriber_.isRunning()) {
        return false;
    }
    isTranscribing_ = true;
    progress_ = 0.01;
    phaseText_ = what;
    Q_EMIT transcriptionStateChanged();

    QPointer<CaptionController> weakSelf(this);
    const bool launched = transcriber_.startAsync(
        std::move(request),
        [weakSelf](const ai::TranscribeProgress& prog) {
            if (!weakSelf) return;
            const bool loadedNow = weakSelf->modelManager_.isLoaded();
            const double mbNow =
                static_cast<double>(weakSelf->modelManager_.loadedBytes()) / (1024.0 * 1024.0);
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
        [weakSelf, epoch = projectEpoch_, finish = std::move(finish)](
            core::Result<ai::TranscribeJobResult> result) {
            if (!weakSelf) return;
            QMetaObject::invokeMethod(
                weakSelf.data(),
                [weakSelf, epoch, finish, res = std::move(result)]() mutable {
                    if (!weakSelf) return;
                    CaptionController& self = *weakSelf;
                    self.isTranscribing_ = false;
                    self.syncResidencySnapshot();
                    const bool cancelled =
                        epoch != self.projectEpoch_ || (!res && res.error().code == core::ErrorCode::Cancelled);
                    self.progress_ = res && !cancelled ? 1.0 : 0.0;
                    self.phaseText_ = cancelled ? QStringLiteral("Cancelled")
                                                : (res ? QStringLiteral("Done") : QStringLiteral("Failed"));
                    Q_EMIT self.transcriptionStateChanged();
                    if (cancelled) {
                        self.projectController_.setStatusMessage(QStringLiteral("Speech recognition cancelled"));
                    } else if (!res) {
                        self.projectController_.setStatusMessage(QStringLiteral("Speech recognition failed: ") +
                                                                 stdStrToQString(res.error().message));
                    } else if (res->cues.empty()) {
                        self.projectController_.setStatusMessage(QStringLiteral("No speech detected in audio"));
                    } else {
                        finish(std::move(res->cues));
                    }
                },
                Qt::QueuedConnection);
        });

    if (!launched) {
        isTranscribing_ = false;
        phaseText_ = QStringLiteral("Idle");
        Q_EMIT transcriptionStateChanged();
    }
    return launched;
}

bool CaptionController::startAutoCaptions() {
    auto request = isTranscribing_ ? std::nullopt : newRequest();
    if (!request.has_value()) {
        return false;
    }
    const core::SequenceId sequenceId = projectController_.activeSequenceId();
    std::optional<core::TimeRange> range;
    if (sourceMode_ == 1) {
        const QString id = timelineController_.selectedClipId();
        const auto found = id.isEmpty() ? std::nullopt
                                        : request->sequenceSnapshot->findClip(core::ClipId{id.toStdString()});
        if (!found.has_value() || found->clip == nullptr) {
            projectController_.setStatusMessage(
                QStringLiteral("Select a clip on the timeline first (or switch Source to Timeline)"));
            return false;
        }
        range = found->clip->timelineRange();
        request->sequenceRange = range;
        request->segmentation.timelineOffset = range->start();
    }
    return transcribe(std::move(*request), QStringLiteral("Starting Auto Captions..."),
                      [this, sequenceId, range, style = style_, position = position_](Cues cues) {
                          const std::size_t count = cues.size();
                          const bool done =
                              range.has_value()
                                  ? runEdit("Generate Captions",
                                            [=, cues = std::move(cues)](core::Project& p) {
                                                return core::placeCaptionCues(p, sequenceId, *range, cues, style, position);
                                            })
                                  : projectController_.executeCommand(std::make_unique<core::GenerateCaptionsCommand>(
                                        sequenceId, std::move(cues), style, true, position));
                          if (done) {
                              playbackController_.requestFrameRefresh();
                              projectController_.setStatusMessage(
                                  QStringLiteral("Generated %1 auto-caption cues").arg(count));
                          }
                      });
}

bool CaptionController::startLyrics(const QString& lyrics) {
    auto request = isTranscribing_ ? std::nullopt : newRequest();
    const core::Sequence* seq = projectController_.activeSequence();
    if (!request.has_value() || seq == nullptr) {
        return false;
    }
    // The sound of a video clip can sit on a linked audio clip
    const auto selected = core::findClipInSequence(*seq, core::ClipId{timelineController_.selectedClipId().toStdString()});
    const core::Clip* clip = nullptr;
    if (selected.has_value()) {
        clip = &seq->tracks[selected->trackIndex].clips[selected->clipIndex];
        if (clip->linkGroupId.has_value()) {
            for (const core::ClipLocation& loc : core::findClipsInLinkGroup(*seq, *clip->linkGroupId)) {
                if (seq->tracks[loc.trackIndex].type == core::TrackType::Audio) {
                    clip = &seq->tracks[loc.trackIndex].clips[loc.clipIndex];
                    break;
                }
            }
        }
    }
    if (clip == nullptr || !std::holds_alternative<core::MediaClipSource>(clip->source)) {
        projectController_.setStatusMessage(QStringLiteral("Select the music clip on the timeline first"));
        return false;
    }
    const core::SequenceId sequenceId = seq->id;
    const core::TimeRange range = clip->timelineRange();
    auto alone = core::isolateAudioClips(projectController_.project(), sequenceId, {clip->id},
                                         core::IsolatedClipUse::Mixdown);
    if (!alone) {
        projectController_.setStatusMessage(stdStrToQString(alone.error().message));
        return false;
    }
    // Recognition works better without the instruments
    for (core::Track& track : alone->sequences.at(sequenceId).tracks) {
        for (core::Clip& c : track.clips) {
            c.audioSettings.stem.mode = core::StemMode::Vocals;
        }
    }
    const auto snapshot = core::SequenceSnapshot::create(alone.value(), sequenceId, 1);
    if (!snapshot) {
        projectController_.setStatusMessage(stdStrToQString(snapshot.error().message));
        return false;
    }
    request->sequenceSnapshot = snapshot.value();
    request->sequenceRange = range;
    request->segmentation.timelineOffset = range.start();
    request->segmentation.maxWordsPerCue = 8;
    request->segmentation.pauseSplitThresholdMs = 600;
    request->segmentation.maxCueDurationMs = 8000; // Singers hold their notes

    return transcribe(
        std::move(*request), QStringLiteral("Listening for lyrics..."),
        [this, sequenceId, range, text = lyrics.trimmed().toStdString(), style = style_, position = position_](Cues cues) {
            if (!text.empty()) {
                auto lines = core::cuesFromScript(text, cues);
                if (!lines) {
                    projectController_.setStatusMessage(stdStrToQString(lines.error().message));
                    return;
                }
                cues = std::move(lines.value());
            }
            const std::size_t count = cues.size();
            runEdit("Add Lyrics",
                    [=, cues = std::move(cues)](core::Project& p) {
                        return core::placeCaptionCues(p, sequenceId, range, cues, style, position);
                    },
                    QStringLiteral("Added %1 lines of lyrics").arg(count));
        });
}

bool CaptionController::syncToSpeech() {
    if (captionCues_.isEmpty()) {
        projectController_.setStatusMessage(QStringLiteral("There are no captions to synchronize"));
        return false;
    }
    auto request = isTranscribing_ ? std::nullopt : newRequest();
    return request.has_value() &&
           transcribe(std::move(*request), QStringLiteral("Listening to the speech..."),
                      [this, sequenceId = projectController_.activeSequenceId()](Cues cues) {
                          runEdit("Synchronize Captions",
                                  [sequenceId, cues = std::move(cues)](core::Project& p) {
                                      return withoutValue(core::syncCaptionsToSpeech(p, sequenceId, cues));
                                  },
                                  QStringLiteral("Captions follow the speech now"));
                      });
}

bool CaptionController::translateSpeechToEnglish() {
    if (captionCues_.isEmpty()) {
        projectController_.setStatusMessage(QStringLiteral("Generate or add captions first"));
        return false;
    }
    auto request = isTranscribing_ ? std::nullopt : newRequest();
    if (!request.has_value()) {
        return false;
    }
    request->options.translateToEnglish = true;
    return transcribe(std::move(*request), QStringLiteral("Translating the speech..."),
                      [this](Cues cues) { attach(cues, QStringLiteral("English speech translation")); });
}

void CaptionController::cancelAutoCaptions() {
    if (isTranscribing_ || transcriber_.isRunning()) {
        transcriber_.cancelAsync();
    }
}

bool CaptionController::importSubtitlesUrl(const QUrl& fileUrl) {
    return importSubtitlesPath(fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString());
}

void CaptionController::loadCues(const QString& filePath, std::function<void(Cues, QString)> use) {
    const core::Sequence* seq = projectController_.activeSequence();
    enqueue(QStringLiteral("Reading subtitles..."),
            [this, path = qStringToPath(filePath.trimmed()), use = std::move(use),
             rate = seq != nullptr ? seq->frameRate : core::Rational{1000, 1}](std::stop_token) -> std::function<void()> {
                auto loaded = core::SubtitleIo::loadSubtitleFile(path, rate);
                if (!loaded) {
                    return [this, text = stdStrToQString(loaded.error().message)] {
                        projectController_.setStatusMessage(QStringLiteral("Subtitle import failed: ") + text);
                    };
                }
                return [use, cues = std::move(loaded.value()), name = pathToQString(path.filename())] { use(cues, name); };
            });
}

bool CaptionController::importSubtitlesPath(const QString& filePath) {
    if (filePath.trimmed().isEmpty()) {
        return false;
    }
    loadCues(filePath, [this, sequenceId = projectController_.activeSequenceId()](Cues cues, const QString& name) {
        const std::size_t count = cues.size();
        if (projectController_.executeCommand(std::make_unique<core::GenerateCaptionsCommand>(
                sequenceId, std::move(cues), style_, /*replaceExistingCaptions=*/true, position_))) {
            playbackController_.requestFrameRefresh();
            projectController_.setStatusMessage(QStringLiteral("Imported %1 captions from %2").arg(count).arg(name));
        }
    });
    return true;
}

bool CaptionController::importTranslationUrl(const QUrl& fileUrl) {
    if (captionCues_.isEmpty()) {
        projectController_.setStatusMessage(QStringLiteral("Generate or add captions first"));
        return false;
    }
    loadCues(fileUrl.toLocalFile(), [this](const Cues& cues, const QString& name) { attach(cues, name); });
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

    enqueue(QStringLiteral("Saving subtitles..."),
            [this, cues, fsPath, options = exportOptions_](std::stop_token) -> std::function<void()> {
                const auto saved = core::SubtitleIo::saveSubtitleFile(cues, fsPath, options);
                const QString text =
                    saved ? QStringLiteral("Exported %1 captions to %2")
                                .arg(cues.size())
                                .arg(pathToQString(fsPath.filename()))
                          : QStringLiteral("Subtitle export failed: ") + stdStrToQString(saved.error().message);
                return [this, text] { projectController_.setStatusMessage(text); };
            });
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
    const core::RationalTime start{std::llround(std::max(0.0, newStartSeconds) * fps.toDouble()), fps};
    const core::RationalTime duration{
        std::max<std::int64_t>(1, std::llround(std::max(0.04, newDurationSeconds) * fps.toDouble())), fps};
    return runEdit("Change Caption Timing", [seqId = seq->id, id = core::ClipId{clipId.trimmed().toStdString()}, start,
                                             duration](core::Project& p) {
        return core::setCaptionCueTiming(p, seqId, id, start, duration);
    });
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

// ---- Jobs and edits ---------------------------------------------------------------------------

void CaptionController::enqueue(const QString& what,
                                std::function<std::function<void()>(std::stop_token)> work) {
    if (jobStop_.stop_requested()) {
        return; // Shut down
    }
    ++pendingJobs_;
    jobProgress_ = 0.0;
    projectController_.setStatusMessage(what);
    Q_EMIT jobChanged();
    // `this` outlives the job: `shutdown` waits for the worker, and Qt drops a queued call to a
    // destroyed receiver.
    worker_.start([this, epoch = projectEpoch_, work = std::move(work), stop = jobStop_.get_token()] {
        std::function<void()> finish = work(stop);
        QMetaObject::invokeMethod(
            this,
            [this, epoch, finish = std::move(finish), stop] {
                --pendingJobs_;
                if (stop.stop_requested() || epoch != projectEpoch_) {
                    projectController_.setStatusMessage(QStringLiteral("Cancelled"));
                } else {
                    finish();
                }
                Q_EMIT jobChanged();
            },
            Qt::QueuedConnection);
    });
}

void CaptionController::cancelJobs() {
    if (pendingJobs_ > 0) {
        jobStop_.request_stop();
        jobStop_ = std::stop_source();
    }
}

bool CaptionController::runEdit(const char* what, core::EditTracksCommand::Edit edit, const QString& success) {
    const bool done = projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        projectController_.activeSequenceId(), what, std::move(edit)));
    if (done) {
        playbackController_.requestFrameRefresh();
        if (!success.isEmpty()) {
            projectController_.setStatusMessage(success);
        }
    }
    return done;
}

// ---- Manual captions and timing ---------------------------------------------------------------

bool CaptionController::addCaption(const QString& text) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || text.trimmed().isEmpty()) {
        return false;
    }
    const core::Rational fps = seq->frameRate;
    const core::RationalTime start = playbackController_.currentTime().rescaledTo(fps, core::RoundingMode::Nearest);
    // About the time it takes to read it
    const double seconds = std::clamp(static_cast<double>(text.trimmed().size()) / 15.0, 1.5, 6.0);
    const core::RationalTime duration{std::llround(seconds * fps.toDouble()), fps};
    auto added = std::make_shared<core::ClipId>();
    const bool done = runEdit("Add Caption", [=, id = seq->id, body = text.trimmed().toStdString(), style = style_,
                                              position = position_, languages = languages_](core::Project& p) {
        const auto cue = core::addCaptionCue(p, id, start, duration, body, style, position);
        if (!cue) return withoutValue(cue);
        *added = cue.value();
        return core::setCaptionLanguages(p, id, languages);
    });
    if (done) {
        seekToCue(stdStrToQString(added->value()));
    }
    return done;
}

const core::TranscriptWord* CaptionController::word(int index) const {
    return index >= 0 && static_cast<std::size_t>(index) < transcript_.size()
               ? &transcript_[static_cast<std::size_t>(index)]
               : nullptr;
}

bool CaptionController::splitCueAtWord(int index) {
    const core::TranscriptWord* w = word(index);
    return w != nullptr &&
           runEdit("Split Caption", [id = projectController_.activeSequenceId(), ref = w->ref](core::Project& p) {
               return withoutValue(core::splitCaptionCue(p, id, ref.cueId, ref.wordIndex));
           });
}

bool CaptionController::mergeCueWithNext(const QString& clipId) {
    return runEdit("Merge Captions", [id = projectController_.activeSequenceId(),
                                      cue = core::ClipId{clipId.toStdString()}](core::Project& p) {
        return core::mergeCaptionCueWithNext(p, id, cue);
    });
}

bool CaptionController::regroup(int maxWords) {
    core::CaptionGrouping grouping;
    grouping.maxWords = static_cast<std::size_t>(std::clamp(maxWords, 1, 20));
    return runEdit("Change Words per Caption",
                   [id = projectController_.activeSequenceId(), grouping](core::Project& p) {
                       return withoutValue(core::regroupCaptions(p, id, grouping));
                   });
}

bool CaptionController::setWordTiming(int index, double startSeconds, double endSeconds) {
    const core::TranscriptWord* w = word(index);
    if (w == nullptr || !std::isfinite(startSeconds) || !std::isfinite(endSeconds) || endSeconds <= startSeconds) {
        return false;
    }
    double cueStart = 0.0;
    for (const QVariant& row : captionCues_) {
        const QVariantMap m = row.toMap();
        if (m.value(QStringLiteral("clipId")).toString() == stdStrToQString(w->ref.cueId.value())) {
            cueStart = m.value(QStringLiteral("startSec")).toDouble();
        }
    }
    const core::Rational ms{1000, 1};
    const core::RationalTime offset{std::llround((startSeconds - cueStart) * 1000.0), ms};
    const core::RationalTime duration{std::llround((endSeconds - startSeconds) * 1000.0), ms};
    return runEdit("Change Word Timing",
                   [id = projectController_.activeSequenceId(), ref = w->ref, offset, duration](core::Project& p) {
                       return core::setCaptionWordTiming(p, id, ref, offset, duration);
                   });
}

bool CaptionController::shiftCaptions(double seconds, bool fromPlayhead) {
    const core::RationalTime from =
        fromPlayhead ? playbackController_.currentTime() : core::RationalTime{0, core::Rational{1000, 1}};
    return std::isfinite(seconds) && seconds != 0.0 &&
           runEdit("Shift Captions", [id = projectController_.activeSequenceId(), seconds, from](core::Project& p) {
               return core::retimeCaptions(p, id, 1.0, seconds, from);
           });
}

bool CaptionController::moveFirstCueToPlayhead() {
    if (captionCues_.isEmpty()) {
        return false;
    }
    const double first = captionCues_.front().toMap().value(QStringLiteral("startSec")).toDouble();
    return shiftCaptions(playbackController_.playheadSeconds() - first, false);
}

bool CaptionController::stretchLastCueToPlayhead() {
    if (captionCues_.size() < 2) {
        projectController_.setStatusMessage(QStringLiteral("This needs at least two captions"));
        return false;
    }
    const double first = captionCues_.front().toMap().value(QStringLiteral("startSec")).toDouble();
    const double last = captionCues_.back().toMap().value(QStringLiteral("startSec")).toDouble();
    const double wanted = playbackController_.playheadSeconds();
    if (last <= first || wanted <= first) {
        projectController_.setStatusMessage(QStringLiteral("Put the playhead where the last caption should start"));
        return false;
    }
    const double scale = (wanted - first) / (last - first);
    return runEdit("Stretch Captions", [id = projectController_.activeSequenceId(), scale, first](core::Project& p) {
        return core::retimeCaptions(p, id, scale, first * (1.0 - scale), core::RationalTime{0, core::Rational{1000, 1}});
    });
}

// ---- Keywords ---------------------------------------------------------------------------------

void CaptionController::setKeywordStyleEnabled(bool enabled) {
    if (style_.keyword.enabled != enabled) {
        editCaptionStyle([enabled](core::CaptionStyle& s) { s.keyword.enabled = enabled; }, "caption_style_kw");
    }
}

QString CaptionController::keywordColorHex() const {
    return colorHex(style_.keyword.color);
}

void CaptionController::setKeywordColorHex(const QString& hex) {
    const core::ColorRGBA color = parseHexColor(hex, style_.keyword.color);
    if (color != style_.keyword.color) {
        editCaptionStyle([color](core::CaptionStyle& s) { s.keyword.color = color; }, "caption_style_kw_color");
    }
}

void CaptionController::setKeywordScale(double scale) {
    const auto value = static_cast<float>(std::clamp(std::isfinite(scale) ? scale : 1.0, 1.0, 1.6));
    if (value != style_.keyword.sizeScale) {
        editCaptionStyle([value](core::CaptionStyle& s) { s.keyword.sizeScale = value; }, "caption_style_kw_size");
    }
}

bool CaptionController::setKeywords(const QString& commaSeparated) {
    std::vector<std::string> list;
    for (const QString& part : commaSeparated.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        if (!part.trimmed().isEmpty()) {
            list.push_back(part.trimmed().toStdString());
        }
    }
    auto count = std::make_shared<std::size_t>(0);
    const bool done = runEdit("Highlight Keywords",
                              [id = projectController_.activeSequenceId(), list, count](core::Project& p) {
                                  const auto marked = core::highlightKeywords(p, id, list);
                                  if (marked) *count = marked.value();
                                  return withoutValue(marked);
                              });
    if (done) {
        projectController_.setStatusMessage(*count == 1 ? QStringLiteral("1 word is highlighted")
                                                        : QStringLiteral("%1 words are highlighted").arg(*count));
    }
    return done;
}

QString CaptionController::suggestedKeywords() const {
    QStringList out;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        for (const std::string& word : core::suggestKeywords(*seq, 8)) {
            out.push_back(stdStrToQString(word));
        }
    }
    return out.join(QStringLiteral(", "));
}

// ---- Translations -----------------------------------------------------------------------------

void CaptionController::setCaptionLanguages(int languages) {
    const auto value = static_cast<core::CaptionLanguages>(std::clamp(languages, 0, 2));
    if (value == languages_) {
        return;
    }
    if (captionCues_.isEmpty()) {
        languages_ = value;
        Q_EMIT settingsChanged();
        return;
    }
    runEdit("Choose Caption Languages", [id = projectController_.activeSequenceId(), value](core::Project& p) {
        return core::setCaptionLanguages(p, id, value);
    });
}

QString CaptionController::translationColorHex() const {
    return colorHex(style_.translationLine.color);
}

void CaptionController::setTranslationColorHex(const QString& hex) {
    const core::ColorRGBA color = parseHexColor(hex, style_.translationLine.color);
    if (color != style_.translationLine.color) {
        editCaptionStyle([color](core::CaptionStyle& s) { s.translationLine.color = color; }, "caption_style_tl_color");
    }
}

void CaptionController::setTranslationScale(double scale) {
    const auto value = static_cast<float>(std::clamp(std::isfinite(scale) ? scale : 1.0, 0.4, 1.2));
    if (value != style_.translationLine.sizeScale) {
        editCaptionStyle([value](core::CaptionStyle& s) { s.translationLine.sizeScale = value; },
                         "caption_style_tl_size");
    }
}

QString CaptionController::translationFolder() const {
    return pathToQString(ai::translationModelsDirectory(projectController_.appDataRoot()));
}

QVariantList CaptionController::translationModels() const {
    QVariantList out;
    for (const ai::TranslationModel& model : translationModels_) {
        QVariantList targets;
        for (const std::string& code : model.targets) {
            targets.push_back(QVariantMap{{QStringLiteral("code"), stdStrToQString(code)},
                                          {QStringLiteral("label"), languageLabel(code)}});
        }
        out.push_back(QVariantMap{{QStringLiteral("id"), stdStrToQString(model.id)},
                                  {QStringLiteral("name"), stdStrToQString(model.id)},
                                  {QStringLiteral("problem"), stdStrToQString(model.problem)},
                                  {QStringLiteral("targets"), targets}});
    }
    return out;
}

void CaptionController::setTranslationModelId(const QString& id) {
    const auto model = std::find_if(translationModels_.begin(), translationModels_.end(),
                                    [&](const auto& m) { return stdStrToQString(m.id) == id; });
    if (model == translationModels_.end() || translationModelId_ == id) {
        return;
    }
    translationModelId_ = id;
    translationTarget_ = model->targets.empty() ? QString() : stdStrToQString(model->targets.front());
    Q_EMIT translationModelsChanged();
}

void CaptionController::setTranslationTarget(const QString& code) {
    if (translationTarget_ != code) {
        translationTarget_ = code;
        Q_EMIT translationModelsChanged();
    }
}

void CaptionController::refreshTranslationModels() {
    worker_.start([this, folder = ai::translationModelsDirectory(projectController_.appDataRoot())] {
        std::error_code ec;
        std::filesystem::create_directories(folder, ec);
        QMetaObject::invokeMethod(
            this,
            [this, models = ai::findTranslationModels(folder)] {
                translationModels_ = models;
                const auto usable = [](const ai::TranslationModel& m) { return m.problem.empty(); };
                const auto current = std::find_if(models.begin(), models.end(), [&](const auto& m) {
                    return stdStrToQString(m.id) == translationModelId_;
                });
                if (current == models.end()) {
                    const auto first = std::find_if(models.begin(), models.end(), usable);
                    translationModelId_.clear();
                    translationTarget_.clear();
                    if (first != models.end()) {
                        setTranslationModelId(stdStrToQString(first->id));
                    }
                }
                Q_EMIT translationModelsChanged();
            },
            Qt::QueuedConnection);
    });
}

void CaptionController::openTranslationFolder() {
    QDesktopServices::openUrl(QUrl::fromLocalFile(translationFolder()));
}

bool CaptionController::attach(const Cues& translated, const QString& from) {
    auto count = std::make_shared<std::size_t>(0);
    const bool done = runEdit("Translate Captions",
                              [id = projectController_.activeSequenceId(), translated, count](core::Project& p) {
                                  const auto matched = core::attachTranslations(p, id, translated);
                                  if (matched) *count = matched.value();
                                  return withoutValue(matched);
                              });
    if (done) {
        projectController_.setStatusMessage(QStringLiteral("%1 of %2 captions translated (%3)")
                                                .arg(*count)
                                                .arg(captionCues_.size())
                                                .arg(from));
    }
    return done;
}

bool CaptionController::translateCaptions() {
    const core::Sequence* seq = projectController_.activeSequence();
    const auto model = std::find_if(translationModels_.begin(), translationModels_.end(),
                                    [&](const auto& m) { return stdStrToQString(m.id) == translationModelId_; });
    if (seq == nullptr || captionCues_.isEmpty() || model == translationModels_.end() || busy()) {
        projectController_.setStatusMessage(captionCues_.isEmpty()
                                                ? QStringLiteral("Generate or add captions first")
                                                : QStringLiteral("Choose a translation model first"));
        return false;
    }
    enqueue(QStringLiteral("Translating captions..."),
            [this, model = *model, target = translationTarget_.toStdString(), translator = translator_,
             cues = core::extractCaptionCuesFromSequence(*seq)](std::stop_token stop) -> std::function<void()> {
                const auto progress = [this](double done) {
                    QMetaObject::invokeMethod(
                        this,
                        [this, done] {
                            jobProgress_ = done;
                            Q_EMIT jobChanged();
                        },
                        Qt::QueuedConnection);
                };
                const auto translated =
                    ai::translateCues(*translator, model, target, cues, modelManager_, progress, stop);
                if (!translated) {
                    return [this, text = stdStrToQString(translated.error().message)] {
                        projectController_.setStatusMessage(QStringLiteral("Translation failed: ") + text);
                    };
                }
                return [this, result = translated.value(), name = stdStrToQString(model.id)] { attach(result, name); };
            });
    return true;
}

bool CaptionController::setCueTranslation(const QString& clipId, const QString& translation) {
    return runEdit("Edit Translation", [id = projectController_.activeSequenceId(),
                                        cue = core::ClipId{clipId.toStdString()},
                                        text = translation.trimmed().toStdString()](core::Project& p) {
        return core::setCaptionTranslation(p, id, cue, text);
    });
}

bool CaptionController::clearTranslations() {
    return runEdit("Remove Translations", [id = projectController_.activeSequenceId()](core::Project& p) {
        return core::clearTranslations(p, id);
    });
}

void CaptionController::setExportLanguages(int languages) {
    const auto value = static_cast<core::SubtitleText>(std::clamp(languages, 0, 2));
    if (value != exportOptions_.text) {
        exportOptions_.text = value;
        Q_EMIT settingsChanged();
    }
}

void CaptionController::setExportWordTimes(bool on) {
    if (on != exportOptions_.wordTimestamps) {
        exportOptions_.wordTimestamps = on;
        Q_EMIT settingsChanged();
    }
}

// ---- Transcript -------------------------------------------------------------------------------

QVariantList CaptionController::cueWords(const QString& clipId) const {
    QVariantList out;
    const core::ClipId id{clipId.toStdString()};
    const auto first = std::find_if(transcript_.begin(), transcript_.end(),
                                    [&](const core::TranscriptWord& w) { return w.ref.cueId == id; });
    for (auto w = first; w != transcript_.end() && w->ref.cueId == id; ++w) {
        out.push_back(QVariantMap{
            {QStringLiteral("index"), static_cast<int>(w - transcript_.begin())},
            {QStringLiteral("text"), stdStrToQString(w->text)},
            {QStringLiteral("startSec"), w->start.toSecondsDouble()},
            {QStringLiteral("endSec"), w->end.toSecondsDouble()},
            {QStringLiteral("emphasized"), w->emphasized},
            {QStringLiteral("filler"), w->filler},
        });
    }
    return out;
}

void CaptionController::seekToWord(int index) {
    if (const core::TranscriptWord* w = word(index)) {
        playbackController_.seekSeconds(w->start.toSecondsDouble());
    }
}

bool CaptionController::setWordsHighlighted(int first, int last, bool highlighted) {
    std::vector<core::CaptionWordRef> refs;
    for (int i = std::max(0, first); i <= last && word(i) != nullptr; ++i) {
        refs.push_back(word(i)->ref);
    }
    return !refs.empty() &&
           runEdit(highlighted ? "Highlight Words" : "Remove Highlight",
                   [id = projectController_.activeSequenceId(), refs, highlighted](core::Project& p) {
                       return core::setWordsEmphasized(p, id, refs, highlighted);
                   });
}

bool CaptionController::cutOut(const char* what, const std::vector<core::TimeRange>& ranges) {
    if (ranges.empty()) {
        return false;
    }
    auto removed = std::make_shared<double>(0.0);
    const bool done = runEdit(what, [id = projectController_.activeSequenceId(), ranges, removed](core::Project& p) {
        const auto cut = core::removeTimeRanges(p, id, ranges);
        if (cut) *removed = cut->toSecondsDouble();
        return withoutValue(cut);
    });
    if (done) {
        playbackController_.seekSeconds(ranges.front().start().toSecondsDouble());
        projectController_.setStatusMessage(QStringLiteral("Cut %1 s out of the video").arg(*removed, 0, 'f', 1));
    }
    return done;
}

bool CaptionController::deleteWords(int first, int last) {
    std::vector<core::CaptionWordRef> refs;
    for (int i = std::max(0, first); i <= last && word(i) != nullptr; ++i) {
        refs.push_back(word(i)->ref);
    }
    return cutOut("Delete Words from Video", core::timeOfWords(transcript_, refs));
}

bool CaptionController::deleteFillers() {
    std::vector<core::CaptionWordRef> refs;
    for (const core::TranscriptWord& w : transcript_) {
        if (w.filler) {
            refs.push_back(w.ref);
        }
    }
    return cutOut("Delete Filler Words", core::timeOfWords(transcript_, refs));
}

namespace {
constexpr double kPauseLeft = 0.3; // Speech without any pause sounds rushed
}

int CaptionController::pauseCount(double minSeconds) const {
    return static_cast<int>(core::pausesBetweenWords(transcript_, minSeconds, kPauseLeft).size());
}

bool CaptionController::deletePauses(double minSeconds) {
    return cutOut("Shorten Pauses", core::pausesBetweenWords(transcript_, minSeconds, kPauseLeft));
}

} // namespace cutpro::app
