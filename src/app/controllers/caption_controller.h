#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"

#include <cutpro/ai/captions/whisper_transcriber.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <memory>

namespace cutpro::app {

// Studio Auto Captions & Subtitle Editor controller (`cutpro_app_logic`):
// - Drives off-UI-thread `WhisperTranscriber` (`whisper.cpp`) with ephemeral model residency
//   (`EphemeralModelManager` — 0 MB idle RAM footprint!).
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

    Q_PROPERTY(bool isTranscribing READ isTranscribing NOTIFY transcriptionStateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY transcriptionStateChanged)
    Q_PROPERTY(QString phaseText READ phaseText NOTIFY transcriptionStateChanged)
    Q_PROPERTY(bool modelCurrentlyLoaded READ modelCurrentlyLoaded NOTIFY residencyChanged)
    Q_PROPERTY(double loadedModelMegabytes READ loadedModelMegabytes NOTIFY residencyChanged)

    Q_PROPERTY(QVariantList captionCues READ captionCues NOTIFY cuesChanged)
    Q_PROPERTY(int cueCount READ cueCount NOTIFY cuesChanged)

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

    [[nodiscard]] bool wordHighlightEnabled() const noexcept { return wordHighlightEnabled_; }
    void setWordHighlightEnabled(bool enabled);

    [[nodiscard]] bool wordHighlightPillEnabled() const noexcept {
        return wordHighlightPillEnabled_;
    }
    void setWordHighlightPillEnabled(bool enabled);

    [[nodiscard]] QString highlightColorHex() const { return highlightColorHex_; }
    void setHighlightColorHex(const QString& hex);

    [[nodiscard]] bool isTranscribing() const noexcept { return isTranscribing_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString phaseText() const { return phaseText_; }
    [[nodiscard]] bool modelCurrentlyLoaded() const noexcept { return modelCurrentlyLoaded_; }
    [[nodiscard]] double loadedModelMegabytes() const noexcept { return loadedModelMb_; }

    [[nodiscard]] QVariantList captionCues() const { return captionCues_; }
    [[nodiscard]] int cueCount() const noexcept { return static_cast<int>(captionCues_.size()); }

    Q_INVOKABLE void refreshModelStatus();
    Q_INVOKABLE bool startAutoCaptions();
    Q_INVOKABLE void cancelAutoCaptions();

    Q_INVOKABLE bool importSubtitlesUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool importSubtitlesPath(const QString& filePath);
    Q_INVOKABLE bool exportSubtitlesUrl(const QUrl& fileUrl);
    Q_INVOKABLE bool exportSubtitlesPath(const QString& filePath);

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

private:
    [[nodiscard]] core::CaptionStyle buildConfiguredStyle() const;
    void pushConfiguredStyleToExistingTrack(const std::string& mergeKey);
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
    bool wordHighlightEnabled_ = true;
    bool wordHighlightPillEnabled_ = true;
    QString highlightColorHex_ = QStringLiteral("#FFD91A");

    bool isTranscribing_ = false;
    double progress_ = 0.0;
    QString phaseText_ = QStringLiteral("Idle");
    bool modelCurrentlyLoaded_ = false;
    double loadedModelMb_ = 0.0;

    QVariantList captionCues_;
};

} // namespace cutpro::app
