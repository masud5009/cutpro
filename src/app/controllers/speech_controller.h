#pragma once

#include "controllers/caption_controller.h"
#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/speech/narration.h>
#include <cutpro/ai/speech/speech_synthesizer.h>
#include <cutpro/audio/engine/audio_file_player.h>

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <vector>

namespace cutpro::app {

// Text-to-speech with the voices of the operating system. Speech is rendered on a worker into
// `<appData>/speech` and placed on the voiceover track.
class SpeechController : public QObject {
    Q_OBJECT

    // `{id, name, language}`
    Q_PROPERTY(QVariantList voices READ voices NOTIFY voicesChanged)
    Q_PROPERTY(QString voiceId READ voiceId WRITE setVoiceId NOTIFY optionsChanged)
    Q_PROPERTY(double rate READ rate WRITE setRate NOTIFY optionsChanged)
    Q_PROPERTY(double pitch READ pitch WRITE setPitch NOTIFY optionsChanged)
    Q_PROPERTY(bool addCaptions READ addCaptions WRITE setAddCaptions NOTIFY optionsChanged)
    Q_PROPERTY(bool readTranslation READ readTranslation WRITE setReadTranslation NOTIFY optionsChanged)

    Q_PROPERTY(bool previewing READ previewing NOTIFY statusChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(double progress READ progress NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    SpeechController(ProjectController& projectController,
                     MediaBinModel& mediaBinModel,
                     PlaybackController& playbackController,
                     CaptionController& captionController,
                     QObject* parent = nullptr);
    ~SpeechController() override;

    [[nodiscard]] QVariantList voices() const;
    [[nodiscard]] QString voiceId() const { return QString::fromStdString(options_.voiceId); }
    void setVoiceId(const QString& id);
    [[nodiscard]] double rate() const noexcept { return options_.rate; }
    void setRate(double rate);
    [[nodiscard]] double pitch() const noexcept { return options_.pitch; }
    void setPitch(double pitch);
    [[nodiscard]] bool addCaptions() const noexcept { return addCaptions_; }
    void setAddCaptions(bool on);
    [[nodiscard]] bool readTranslation() const noexcept { return readTranslation_; }
    void setReadTranslation(bool on);

    [[nodiscard]] bool previewing() const noexcept { return previewing_; }
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    Q_INVOKABLE void refreshVoices();
    // Reads the text aloud without adding it. Called again, stops.
    Q_INVOKABLE void togglePreview(const QString& text);
    // Adds the spoken text at the playhead, with captions if `addCaptions`
    Q_INVOKABLE bool speakText(const QString& text);
    // Reads all captions, or their translations, each at its own time
    Q_INVOKABLE bool speakCaptions();
    Q_INVOKABLE void cancel();

    void setSynthesizerForTesting(std::shared_ptr<ai::ISpeechSynthesizer> synthesizer) {
        synthesizer_ = std::move(synthesizer);
    }
    void shutdown();

Q_SIGNALS:
    void voicesChanged();
    void optionsChanged();
    void statusChanged();

private:
    void stopPreview();
    void setStatus(const QString& text, bool isError);
    bool narrate(std::vector<ai::NarrationLine> lines, const QString& name, bool withCaptions);
    void place(const std::filesystem::path& file, const QString& name, const ai::Narration& narration, bool withCaptions);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    CaptionController& captionController_;

    std::shared_ptr<ai::ISpeechSynthesizer> synthesizer_ = ai::createSystemSpeechSynthesizer();
    std::vector<ai::SpeechVoice> voices_;
    ai::SpeechOptions options_;
    bool addCaptions_ = true;
    bool readTranslation_ = false;

    bool busy_ = false;
    bool previewing_ = false;
    double progress_ = 0.0;
    QString statusText_;
    bool statusIsError_ = false;
    std::uint64_t projectEpoch_ = 0;
    std::uint64_t previewRequest_ = 0;
    bool shutDown_ = false;

    audio::AudioFilePlayer player_; // `play` and `stop` run on `previewWorker_`
    QTimer previewTimer_;
    std::stop_source jobStop_;
    QThreadPool worker_;
    QThreadPool previewWorker_;
};

} // namespace cutpro::app
