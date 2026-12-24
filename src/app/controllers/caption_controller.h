#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/ai/captions/whisper_transcriber.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/translation/text_translator.h>
#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/transcript_ops.h>

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QUrl>
#include <QVariantList>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace cutpro::app {

// Studio Auto Captions & Subtitle Editor controller (`cutpro_app_logic`):
// - Drives off-UI-thread `WhisperTranscriber` (`whisper.cpp`) with ephemeral model residency
//   (`EphemeralModelManager` — 0 MB idle RAM footprint!).
// - Manual captions, timing, translations, keywords and editing the video by its transcript.
// - Exposes `.srt` / `.vtt` import & export, inline cue text/timing edits, click-to-seek,
//   and CapCut-style word-level highlight configuration routed through `CommandStack` Undo/Redo.
class CaptionController : public QObject {
    Q_OBJECT

    Q_PROPERTY(QVariantList modelPresets READ modelPresets NOTIFY modelStatusChanged)
    Q_PROPERTY(QString selectedModelId READ selectedModelId WRITE setSelectedModelId NOTIFY modelStatusChanged)
    Q_PROPERTY(QString customModelFilePath READ customModelFilePath WRITE setCustomModelFilePath NOTIFY modelStatusChanged)
    Q_PROPERTY(bool selectedModelAvailable READ selectedModelAvailable NOTIFY modelStatusChanged)
    Q_PROPERTY(QString modelStatusHint READ modelStatusHint NOTIFY modelStatusChanged)
    Q_PROPERTY(QVariantList supportedLanguages READ supportedLanguages CONSTANT)
    Q_PROPERTY(QString selectedLanguage READ selectedLanguage WRITE setSelectedLanguage NOTIFY settingsChanged)
    Q_PROPERTY(int sourceMode READ sourceMode WRITE setSourceMode NOTIFY settingsChanged)
    Q_PROPERTY(bool wordHighlightEnabled READ wordHighlightEnabled WRITE setWordHighlightEnabled NOTIFY settingsChanged)
    Q_PROPERTY(bool wordHighlightPillEnabled READ wordHighlightPillEnabled WRITE setWordHighlightPillEnabled NOTIFY settingsChanged)
    Q_PROPERTY(QString highlightColorHex READ highlightColorHex WRITE setHighlightColorHex NOTIFY settingsChanged)
    // Look of the whole subtitle track (and of the next captions, while there are none yet)
    Q_PROPERTY(QString activeTemplateId READ activeTemplateId NOTIFY settingsChanged) // Empty = custom
    Q_PROPERTY(double captionFontSize READ captionFontSize WRITE setCaptionFontSize NOTIFY settingsChanged)
    // 0 = top, 1 = middle, 2 = bottom, -1 = somewhere else
    Q_PROPERTY(int captionPlacement READ captionPlacement WRITE setCaptionPlacement NOTIFY settingsChanged)

    Q_PROPERTY(bool isTranscribing READ isTranscribing NOTIFY transcriptionStateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY transcriptionStateChanged)
    Q_PROPERTY(QString phaseText READ phaseText NOTIFY transcriptionStateChanged)
    Q_PROPERTY(bool modelCurrentlyLoaded READ modelCurrentlyLoaded NOTIFY residencyChanged)
    Q_PROPERTY(double loadedModelMegabytes READ loadedModelMegabytes NOTIFY residencyChanged)

    Q_PROPERTY(QVariantList captionCues READ captionCues NOTIFY cuesChanged)
    Q_PROPERTY(int cueCount READ cueCount NOTIFY cuesChanged)

    // Keywords
    Q_PROPERTY(QString keywords READ keywords NOTIFY cuesChanged) // Marked words, separated by commas
    Q_PROPERTY(bool keywordStyleEnabled READ keywordStyleEnabled WRITE setKeywordStyleEnabled NOTIFY settingsChanged)
    Q_PROPERTY(QString keywordColorHex READ keywordColorHex WRITE setKeywordColorHex NOTIFY settingsChanged)
    Q_PROPERTY(double keywordScale READ keywordScale WRITE setKeywordScale NOTIFY settingsChanged)

    // Translations. Languages shown: 0 = both, 1 = original, 2 = translation
    Q_PROPERTY(bool hasTranslations READ hasTranslations NOTIFY cuesChanged)
    Q_PROPERTY(int captionLanguages READ captionLanguages WRITE setCaptionLanguages NOTIFY settingsChanged)
    Q_PROPERTY(QString translationColorHex READ translationColorHex WRITE setTranslationColorHex NOTIFY settingsChanged)
    Q_PROPERTY(double translationScale READ translationScale WRITE setTranslationScale NOTIFY settingsChanged)
    // `{id, name, problem, targets: [{code, label}]}`
    Q_PROPERTY(QVariantList translationModels READ translationModels NOTIFY translationModelsChanged)
    Q_PROPERTY(QString translationModelId READ translationModelId WRITE setTranslationModelId NOTIFY translationModelsChanged)
    Q_PROPERTY(QString translationTarget READ translationTarget WRITE setTranslationTarget NOTIFY translationModelsChanged)
    Q_PROPERTY(QString translationFolder READ translationFolder CONSTANT)

    // Transcript
    Q_PROPERTY(int fillerCount READ fillerCount NOTIFY cuesChanged)

    // Subtitle files. `exportLanguages` as `captionLanguages`
    Q_PROPERTY(int exportLanguages READ exportLanguages WRITE setExportLanguages NOTIFY settingsChanged)
    Q_PROPERTY(bool exportWordTimes READ exportWordTimes WRITE setExportWordTimes NOTIFY settingsChanged)

    // Subtitle files and translation run on a worker
    Q_PROPERTY(bool busy READ busy NOTIFY jobChanged)
    Q_PROPERTY(double jobProgress READ jobProgress NOTIFY jobChanged)

public:
    CaptionController(ProjectController& projectController,
                      PlaybackController& playbackController,
                      TimelineController& timelineController,
                      QObject* parent = nullptr);
    ~CaptionController() override;

    [[nodiscard]] ai::EphemeralModelManager& modelManager() noexcept { return modelManager_; }
    void setTranscriptionBackendForTesting(std::shared_ptr<ai::ITranscriptionBackend> backend);
    void shutdown();

    [[nodiscard]] QVariantList modelPresets() const;
    [[nodiscard]] QString selectedModelId() const { return selectedModelId_; }
    void setSelectedModelId(const QString& id);

    [[nodiscard]] QString customModelFilePath() const { return customModelFilePath_; }
    void setCustomModelFilePath(const QString& path);
    Q_INVOKABLE void setCustomModelFileUrl(const QUrl& fileUrl);

    [[nodiscard]] bool selectedModelAvailable() const;
    [[nodiscard]] QString modelStatusHint() const;

    [[nodiscard]] QVariantList supportedLanguages() const;
    [[nodiscard]] QString selectedLanguage() const { return selectedLanguage_; }
    void setSelectedLanguage(const QString& langCode);

    // 0 = Full Sequence Mix, 1 = Selected Clip Range
    [[nodiscard]] int sourceMode() const noexcept { return sourceMode_; }
    void setSourceMode(int mode);

    [[nodiscard]] bool wordHighlightEnabled() const noexcept { return style_.wordHighlightEnabled; }
    void setWordHighlightEnabled(bool enabled);

    [[nodiscard]] bool wordHighlightPillEnabled() const noexcept {
        return style_.wordHighlightPillEnabled;
    }
    void setWordHighlightPillEnabled(bool enabled);

    [[nodiscard]] QString highlightColorHex() const;
    void setHighlightColorHex(const QString& hex);

    [[nodiscard]] QString activeTemplateId() const;
    [[nodiscard]] double captionFontSize() const noexcept {
        return static_cast<double>(style_.fontSize);
    }
    void setCaptionFontSize(double px);
    [[nodiscard]] int captionPlacement() const noexcept;
    void setCaptionPlacement(int placement);

    // Restyles every caption with a built-in caption template (`TextPresetCategory::Caption`).
    Q_INVOKABLE bool applyTemplate(const QString& presetId);
    // Copies the style and position of the selected caption cue to every other one.
    Q_INVOKABLE bool applySelectedCueStyleToAll();

    [[nodiscard]] bool isTranscribing() const noexcept { return isTranscribing_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString phaseText() const { return phaseText_; }
    [[nodiscard]] bool modelCurrentlyLoaded() const noexcept { return modelCurrentlyLoaded_; }
    [[nodiscard]] double loadedModelMegabytes() const noexcept { return loadedModelMb_; }

    [[nodiscard]] QVariantList captionCues() const { return captionCues_; }
    [[nodiscard]] int cueCount() const noexcept { return static_cast<int>(captionCues_.size()); }

    [[nodiscard]] QString keywords() const { return keywords_; }
    [[nodiscard]] bool keywordStyleEnabled() const noexcept { return style_.keyword.enabled; }
    void setKeywordStyleEnabled(bool enabled);
    [[nodiscard]] QString keywordColorHex() const;
    void setKeywordColorHex(const QString& hex);
    [[nodiscard]] double keywordScale() const noexcept { return static_cast<double>(style_.keyword.sizeScale); }
    void setKeywordScale(double scale);

    [[nodiscard]] bool hasTranslations() const noexcept { return hasTranslations_; }
    [[nodiscard]] int captionLanguages() const noexcept { return static_cast<int>(languages_); }
    void setCaptionLanguages(int languages);
    [[nodiscard]] QString translationColorHex() const;
    void setTranslationColorHex(const QString& hex);
    [[nodiscard]] double translationScale() const noexcept {
        return static_cast<double>(style_.translationLine.sizeScale);
    }
    void setTranslationScale(double scale);
    [[nodiscard]] QVariantList translationModels() const;
    [[nodiscard]] QString translationModelId() const { return translationModelId_; }
    void setTranslationModelId(const QString& id);
    [[nodiscard]] QString translationTarget() const { return translationTarget_; }
    void setTranslationTarget(const QString& code);
    [[nodiscard]] QString translationFolder() const;

    [[nodiscard]] int fillerCount() const noexcept { return fillerCount_; }
    [[nodiscard]] int exportLanguages() const noexcept { return static_cast<int>(exportOptions_.text); }
    void setExportLanguages(int languages);
    [[nodiscard]] bool exportWordTimes() const noexcept { return exportOptions_.wordTimestamps; }
    void setExportWordTimes(bool on);

    [[nodiscard]] bool busy() const noexcept { return pendingJobs_ > 0; }
    [[nodiscard]] double jobProgress() const noexcept { return jobProgress_; }

    // Look and place of the next captions
    [[nodiscard]] const core::CaptionStyle& style() const noexcept { return style_; }
    [[nodiscard]] core::Vec2 position() const noexcept { return position_; }

    void setTranslatorForTesting(std::shared_ptr<ai::ITextTranslator> translator) {
        translator_ = std::move(translator);
    }

    Q_INVOKABLE void refreshModelStatus();
    Q_INVOKABLE bool startAutoCaptions();
    Q_INVOKABLE void cancelAutoCaptions();
    // Captions for the singing in the selected clip. With `lyrics`, one line per caption, only the
    // times come from the recognition.
    Q_INVOKABLE bool startLyrics(const QString& lyrics = QString());
    // Keeps the wording of the captions and moves them to where the words are spoken.
    Q_INVOKABLE bool syncToSpeech();
    // Whisper can translate speech in any language into English.
    Q_INVOKABLE bool translateSpeechToEnglish();

    // These start a job and return whether it was started
    Q_INVOKABLE bool importSubtitlesUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool importSubtitlesPath(const QString& filePath);
    Q_INVOKABLE bool exportSubtitlesUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool exportSubtitlesPath(const QString& filePath);
    // A subtitle file in another language becomes the translation of the captions
    Q_INVOKABLE bool importTranslationUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool translateCaptions();
    Q_INVOKABLE void refreshTranslationModels();
    Q_INVOKABLE void openTranslationFolder();
    Q_INVOKABLE void cancelJobs();

    // Types a caption in at the playhead
    Q_INVOKABLE bool addCaption(const QString& text);
    Q_INVOKABLE bool splitCueAtWord(int word);
    Q_INVOKABLE bool mergeCueWithNext(const QString& clipId);
    Q_INVOKABLE bool regroup(int maxWords);
    Q_INVOKABLE bool setWordTiming(int word, double startSeconds, double endSeconds);
    Q_INVOKABLE bool shiftCaptions(double seconds, bool fromPlayhead);
    // Two-point sync: move everything, then stretch it until the last caption fits too
    Q_INVOKABLE bool moveFirstCueToPlayhead();
    Q_INVOKABLE bool stretchLastCueToPlayhead();

    Q_INVOKABLE bool setKeywords(const QString& commaSeparated);
    Q_INVOKABLE QString suggestedKeywords() const;
    Q_INVOKABLE bool setCueTranslation(const QString& clipId, const QString& translation);
    Q_INVOKABLE bool clearTranslations();

    // Words of one caption: `{index, text, startSec, endSec, emphasized, filler}`, with `index`
    // counting through the whole transcript.
    Q_INVOKABLE QVariantList cueWords(const QString& clipId) const;
    Q_INVOKABLE void seekToWord(int word);
    Q_INVOKABLE bool setWordsHighlighted(int first, int last, bool highlighted);
    // Cuts the time in which the words are spoken out of the video
    Q_INVOKABLE bool deleteWords(int first, int last);
    Q_INVOKABLE bool deleteFillers();
    Q_INVOKABLE int pauseCount(double minSeconds) const;
    Q_INVOKABLE bool deletePauses(double minSeconds);

    Q_INVOKABLE bool updateCueText(const QString& clipId, const QString& newText);
    Q_INVOKABLE bool updateCueTiming(const QString& clipId,
                                     double newStartSeconds,
                                     double newDurationSeconds);
    Q_INVOKABLE bool deleteCue(const QString& clipId);
    Q_INVOKABLE void seekToCue(const QString& clipId);

Q_SIGNALS:
    void modelStatusChanged();
    void settingsChanged();
    void transcriptionStateChanged();
    void residencyChanged();
    void cuesChanged();
    void translationModelsChanged();
    void jobChanged();

private:
    using Cues = std::vector<core::TimedCaptionCue>;

    // Transcribes on the worker of `transcriber_`, then runs `finish` on the UI thread unless another
    // project was opened meanwhile.
    bool transcribe(ai::TranscribeJobRequest request, const QString& what, std::function<void(Cues)> finish);
    // Request for the current model and language, over the whole timeline
    [[nodiscard]] std::optional<ai::TranscribeJobRequest> newRequest();
    // Runs `work` on the file worker, then its result on the UI thread, as above.
    void enqueue(const QString& what, std::function<std::function<void()>(std::stop_token)> work);
    // One undoable edit of the captions. An empty `success` leaves the status alone.
    bool runEdit(const char* what, core::EditTracksCommand::Edit edit, const QString& success = {});
    bool cutOut(const char* what, const std::vector<core::TimeRange>& ranges);
    bool attach(const Cues& translated, const QString& from);
    void loadCues(const QString& filePath, std::function<void(Cues, QString)> use);
    [[nodiscard]] const core::TranscriptWord* word(int index) const;

    // Edits `style_` / `position_` and, in one undo step, every existing caption cue.
    bool editCaptionStyle(const std::function<void(core::CaptionStyle&)>& edit,
                          const std::string& mergeKey,
                          std::optional<core::Vec2> position = std::nullopt);
    void rebuildCueList();
    void syncResidencySnapshot();
    static QString formatCueRangeText(double startSec, double endSec);

    ProjectController& projectController_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    ai::EphemeralModelManager modelManager_;
    ai::WhisperTranscriber transcriber_;

    QString selectedModelId_ = QStringLiteral("base-q5_1");
    QString customModelFilePath_;
    QString selectedLanguage_ = QStringLiteral("auto");
    int sourceMode_ = 0;
    // Follow the first caption cue, so undo and edits made elsewhere show up here too
    core::CaptionStyle style_ = core::CaptionStyle::defaultAutoCaptionStyle();
    core::Vec2 position_{0.0f, 0.34f};

    bool isTranscribing_ = false;
    double progress_ = 0.0;
    QString phaseText_ = QStringLiteral("Idle");
    bool modelCurrentlyLoaded_ = false;
    double loadedModelMb_ = 0.0;

    QVariantList captionCues_;
    std::vector<core::Track> shownTracks_; // Caption tracks `captionCues_` was made from
    std::vector<core::TranscriptWord> transcript_;
    QString keywords_;
    int fillerCount_ = 0;
    bool hasTranslations_ = false;
    core::CaptionLanguages languages_ = core::CaptionLanguages::Both;
    core::SubtitleExportOptions exportOptions_;

    std::vector<ai::TranslationModel> translationModels_;
    QString translationModelId_;
    QString translationTarget_;
    std::shared_ptr<ai::ITextTranslator> translator_ = std::make_shared<ai::MarianTranslator>();

    int pendingJobs_ = 0;
    double jobProgress_ = 0.0;
    std::uint64_t projectEpoch_ = 0;
    std::stop_source jobStop_;
    QThreadPool worker_;
};

} // namespace cutpro::app
