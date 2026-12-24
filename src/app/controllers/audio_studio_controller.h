#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"
#include "controllers/timeline_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/audio/engine/audio_file_player.h>
#include <cutpro/audio/engine/voice_recorder.h>
#include <cutpro/core/timeline/audio_ops.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <vector>

namespace cutpro::app {

// Audio rail and clip audio tools: built-in music and sound effects, credits, microphone recording,
// detaching, merging, vocal split, loudness, voice effects and beats. File, device and analysis work
// runs on worker threads. Recordings and rendered audio are kept in `<appData>`.
class AudioStudioController : public QObject {
    Q_OBJECT

    // Library. Cards: `{id, name, category, description, durationText, bpm, isMusic}`
    Q_PROPERTY(bool showEffects READ showEffects WRITE setShowEffects NOTIFY libraryChanged)
    Q_PROPERTY(QStringList libraryCategories READ libraryCategories NOTIFY libraryChanged)
    Q_PROPERTY(QString libraryCategory READ libraryCategory WRITE setLibraryCategory NOTIFY libraryChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList libraryItems READ libraryItems NOTIFY libraryChanged)
    // Media of the project that has sound: `{id, name, durationText, credit, bpm}`
    Q_PROPERTY(QVariantList projectAudio READ projectAudio NOTIFY projectAudioChanged)
    Q_PROPERTY(bool duckMusic READ duckMusic WRITE setDuckMusic NOTIFY optionsChanged)

    // Audition player. The id is a library id, or `asset:<id>` for project media
    Q_PROPERTY(QString previewId READ previewId NOTIFY previewChanged)
    Q_PROPERTY(double previewSeconds READ previewSeconds NOTIFY previewChanged)

    // Recording: 0 idle, 1 opening the microphone, 2 recording, 3 saving
    Q_PROPERTY(int recordState READ recordState NOTIFY recordingChanged)
    Q_PROPERTY(double recordSeconds READ recordSeconds NOTIFY recordingChanged)
    Q_PROPERTY(double recordLevel READ recordLevel NOTIFY recordingChanged)
    Q_PROPERTY(QStringList microphones READ microphones NOTIFY microphonesChanged)
    Q_PROPERTY(int microphoneIndex READ microphoneIndex WRITE setMicrophoneIndex NOTIFY microphonesChanged)
    Q_PROPERTY(bool playWhileRecording READ playWhileRecording WRITE setPlayWhileRecording NOTIFY optionsChanged)

    // Selection. `soundIsOnLinkedClip`: a video clip whose sound plays from its linked audio clip
    Q_PROPERTY(bool hasSoundClip READ hasSoundClip NOTIFY selectionStateChanged)
    Q_PROPERTY(bool soundIsOnLinkedClip READ soundIsOnLinkedClip NOTIFY selectionStateChanged)
    Q_PROPERTY(bool canDetach READ canDetach NOTIFY selectionStateChanged)
    Q_PROPERTY(bool canSplitVocals READ canSplitVocals NOTIFY selectionStateChanged)
    Q_PROPERTY(int mergeableCount READ mergeableCount NOTIFY selectionStateChanged)
    Q_PROPERTY(QVariantMap voice READ voice NOTIFY selectionStateChanged)
    Q_PROPERTY(QVariantList voiceCharacters READ voiceCharacters CONSTANT)
    Q_PROPERTY(QString loudnessText READ loudnessText NOTIFY selectionStateChanged)
    Q_PROPERTY(int beatCount READ beatCount NOTIFY selectionStateChanged)
    Q_PROPERTY(double beatBpm READ beatBpm NOTIFY selectionStateChanged)
    Q_PROPERTY(int tapCount READ tapCount NOTIFY selectionStateChanged)
    Q_PROPERTY(bool timelineHasBeats READ timelineHasBeats NOTIFY selectionStateChanged)

    Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)

public:
    using RecorderStart = std::function<core::Result<void>(
        audio::VoiceRecorder&, const std::filesystem::path& file, const std::string& device)>;

    AudioStudioController(ProjectController& projectController,
                          MediaBinModel& mediaBinModel,
                          PlaybackController& playbackController,
                          TimelineController& timelineController,
                          QObject* parent = nullptr);
    ~AudioStudioController() override;

    [[nodiscard]] bool showEffects() const noexcept { return showEffects_; }
    void setShowEffects(bool on);
    [[nodiscard]] QStringList libraryCategories() const;
    [[nodiscard]] QString libraryCategory() const { return libraryCategory_; }
    void setLibraryCategory(const QString& category);
    [[nodiscard]] QString searchQuery() const { return searchQuery_; }
    void setSearchQuery(const QString& query);
    [[nodiscard]] QVariantList libraryItems() const;
    [[nodiscard]] QVariantList projectAudio() const;
    [[nodiscard]] bool duckMusic() const noexcept { return duckMusic_; }
    void setDuckMusic(bool on);

    [[nodiscard]] QString previewId() const { return previewId_; }
    [[nodiscard]] double previewSeconds() const noexcept { return player_.positionSeconds(); }

    [[nodiscard]] int recordState() const noexcept { return static_cast<int>(recordState_); }
    [[nodiscard]] double recordSeconds() const noexcept;
    [[nodiscard]] double recordLevel() const noexcept { return recordLevel_; }
    [[nodiscard]] QStringList microphones() const;
    [[nodiscard]] int microphoneIndex() const noexcept { return microphoneIndex_; }
    void setMicrophoneIndex(int index);
    [[nodiscard]] bool playWhileRecording() const noexcept { return playWhileRecording_; }
    void setPlayWhileRecording(bool on);

    [[nodiscard]] bool hasSoundClip() const;
    [[nodiscard]] bool soundIsOnLinkedClip() const;
    [[nodiscard]] bool canDetach() const;
    [[nodiscard]] bool canSplitVocals() const;
    [[nodiscard]] int mergeableCount() const { return static_cast<int>(selectedAudioClips().size()); }
    [[nodiscard]] QVariantMap voice() const;
    [[nodiscard]] QVariantList voiceCharacters() const;
    [[nodiscard]] QString loudnessText() const;
    [[nodiscard]] int beatCount() const;
    [[nodiscard]] double beatBpm() const;
    [[nodiscard]] int tapCount() const noexcept { return static_cast<int>(taps_.size()); }
    [[nodiscard]] bool timelineHasBeats() const;

    [[nodiscard]] bool busy() const noexcept { return pendingJobs_ > 0; }
    [[nodiscard]] QString statusText() const { return statusText_; }
    [[nodiscard]] bool statusIsError() const noexcept { return statusIsError_; }

    // Adding sound. A library sound is rendered on first use, so its clip appears a moment later
    Q_INVOKABLE bool insertSound(const QString& libraryId, double atSeconds = -1.0);
    Q_INVOKABLE bool insertProjectAudio(const QString& assetId, double atSeconds = -1.0);
    Q_INVOKABLE bool useAsBackground(const QString& libraryId);
    Q_INVOKABLE bool useAssetAsBackground(const QString& assetId);
    // Adds only the sound of a video or audio file to the project
    Q_INVOKABLE bool importSoundOf(const QUrl& mediaUrl);

    Q_INVOKABLE void togglePreview(const QString& id);
    Q_INVOKABLE void stopPreview();

    Q_INVOKABLE bool setCredit(const QString& assetId, const QString& credit);
    [[nodiscard]] QString creditsText() const;
    Q_INVOKABLE bool copyCredits();

    Q_INVOKABLE void refreshMicrophones();
    Q_INVOKABLE bool startRecording();
    Q_INVOKABLE void stopRecording();
    Q_INVOKABLE void cancelRecording();

    Q_INVOKABLE bool selectLinkedAudio();
    Q_INVOKABLE bool detachSelectedAudio();
    Q_INVOKABLE bool splitSelectedVocals();
    Q_INVOKABLE bool mergeSelectedAudio();
    Q_INVOKABLE bool saveSelectedSound(const QUrl& wavUrl);
    // Edits one `voice` field of the selected clip
    Q_INVOKABLE bool setVoice(const QString& key, const QVariant& value);
    Q_INVOKABLE void beginVoiceDrag() { ++dragEpoch_; }
    Q_INVOKABLE bool normalizeSelected(double targetLufs);
    Q_INVOKABLE bool clearNormalization();

    Q_INVOKABLE bool findBeats();
    Q_INVOKABLE bool tapBeat();
    Q_INVOKABLE bool applyTaps();
    Q_INVOKABLE void discardTaps();
    Q_INVOKABLE bool clearBeats();
    Q_INVOKABLE bool cutAtBeats(int beatsPerCut);
    Q_INVOKABLE bool fitClipsToBeats(int beatsPerCut);

    Q_INVOKABLE void cancelJobs();
    Q_INVOKABLE void clearStatus();

    // Replaces how the recorder is opened, so tests can run without a microphone.
    void setRecorderStart(RecorderStart start) { recorderStart_ = std::move(start); }

    // Stops recording, preview and background work. Called before exit.
    void shutdown();

Q_SIGNALS:
    void libraryChanged();
    void projectAudioChanged();
    void optionsChanged();
    void previewChanged();
    void recordingChanged();
    void microphonesChanged();
    void selectionStateChanged();
    void statusChanged();

private:
    enum class RecordState { Idle, Opening, Recording, Saving };
    struct Selected {
        const core::Track* track = nullptr;
        const core::Clip* clip = nullptr;
        const core::MediaAsset* asset = nullptr;
    };
    using Placement = std::function<std::unique_ptr<core::ICommand>(const core::MediaAsset&)>;

    // Runs `work` on the worker, then its result, a step for the UI thread, on the UI thread.
    void enqueue(const QString& what, std::function<std::function<void()>(std::stop_token)> work);
    void setStatus(const QString& text, bool isError);
    bool report(bool done, const QString& success);

    [[nodiscard]] Selected findClip(const core::ClipId& id) const;
    [[nodiscard]] Selected selected() const;
    [[nodiscard]] const core::Clip* linkedAudioClip() const;
    [[nodiscard]] std::vector<core::ClipId> selectedAudioClips() const;

    bool addLibrarySound(const QString& libraryId, Placement place);
    void addFile(const std::filesystem::path& file,
                 const QString& name,
                 std::string credit,
                 std::optional<core::BeatGrid> beats,
                 Placement place,
                 const QString& success);
    [[nodiscard]] Placement placeAtTime(double seconds, std::string_view trackName) const;
    [[nodiscard]] Placement placeAsBackground() const;
    bool runTrackEdit(const char* description, core::EditTracksCommand::Edit edit, const QString& success);
    void setRecordState(RecordState state);
    void onRecordingOpened(const core::Result<void>& opened);
    [[nodiscard]] std::filesystem::path newFile(const char* folder, const char* prefix) const;

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    PlaybackController& playbackController_;
    TimelineController& timelineController_;

    bool showEffects_ = false;
    QString libraryCategory_ = QStringLiteral("All");
    QString searchQuery_;
    bool duckMusic_ = true;

    QString previewId_;
    std::uint64_t previewRequest_ = 0;
    QTimer previewTimer_;
    audio::AudioFilePlayer player_; // `play` and `stop` only on `previewWorker_`

    RecordState recordState_ = RecordState::Idle;
    bool cancelAfterOpening_ = false;
    bool playWhileRecording_ = true;
    double recordLevel_ = 0.0;
    core::RationalTime recordStart_{0, core::kRate30};
    double recordLeadSeconds_ = 0.0; // Recorded before the timeline started moving
    std::filesystem::path recordFile_;
    QStringList microphones_;
    int microphoneIndex_ = 0;
    QTimer recordTimer_;
    audio::VoiceRecorder recorder_; // Opened and closed only on `recordWorker_`
    RecorderStart recorderStart_;

    std::vector<double> taps_; // Media seconds
    core::AssetId tapAsset_;
    std::uint64_t dragEpoch_ = 1;

    QString statusText_;
    bool statusIsError_ = false;
    int pendingJobs_ = 0;
    std::stop_source jobStop_;
    bool shutDown_ = false;
    // One thread each; destroyed first, so no job outlives the members above
    QThreadPool worker_;
    QThreadPool previewWorker_;
    QThreadPool recordWorker_;
};

} // namespace cutpro::app
