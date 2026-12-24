#include "controllers/audio_studio_controller.h"

#include <cutpro/audio/analysis/audio_file_tools.h>
#include <cutpro/audio/dsp/clip_voice_chain.h>
#include <cutpro/audio/library/sound_library.h>
#include <cutpro/core/commands/command.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/media/probe/media_prober.h>

#include <QClipboard>
#include <QDateTime>
#include <QGuiApplication>
#include <QMetaObject>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {

namespace fs = std::filesystem;

const QString kAssetPrefix = QStringLiteral("asset:");
constexpr std::int64_t kRate = 48000;

[[nodiscard]] QString toQString(std::string_view s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

[[nodiscard]] fs::path toPath(const QUrl& url) {
    const QByteArray u8 = url.toLocalFile().toUtf8();
    return fs::path(std::u8string(u8.begin(), u8.end()));
}

[[nodiscard]] QString durationText(double seconds) {
    if (seconds < 10.0) {
        return QStringLiteral("%1 s").arg(seconds, 0, 'f', 1);
    }
    const auto whole = static_cast<int>(std::lround(seconds));
    return QStringLiteral("%1:%2").arg(whole / 60).arg(whole % 60, 2, 10, QLatin1Char('0'));
}

// Path of a library sound, rendered the first time it is asked for. The folder is bounded by the
// fixed catalog. Safe to call from two threads at once: a file only gets its name when complete.
[[nodiscard]] core::Result<fs::path> libraryFile(const fs::path& dir,
                                                 const std::string& id,
                                                 std::stop_token stop) {
    const fs::path file = dir / (id + ".wav");
    std::error_code ec;
    if (fs::exists(file, ec)) {
        return file;
    }
    const std::vector<float> samples = audio::renderSoundLibraryItem(id, stop);
    if (samples.empty()) {
        return core::Err(core::ErrorCode::Cancelled, "Cancelled");
    }
    static std::atomic<int> counter{0};
    const fs::path partial = dir / (id + ".part" + std::to_string(counter.fetch_add(1)));
    {
        auto writer = audio::WavFileWriter::create(
            partial, static_cast<std::uint32_t>(kRate), audio::WavFileWriter::Depth::Pcm16);
        if (!writer) {
            return core::Err(writer.error().code, writer.error().message);
        }
        if (auto written = writer->writeFrames(samples.data(), samples.size() / 2U); !written) {
            return core::Err(written.error().code, written.error().message);
        }
        if (auto finished = writer->finish(); !finished) {
            return core::Err(finished.error().code, finished.error().message);
        }
    }
    fs::rename(partial, file, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(partial, ignored);
        if (!fs::exists(file, ignored)) {
            return core::Err(core::ErrorCode::IoError, "Could not store the sound");
        }
    }
    return file;
}

// ---- Clip voice settings as a table: key, reader, writer -------------------------------------

struct VoiceField {
    const char* key;
    bool slider;
    QVariant (*get)(const core::AudioClipSettings&);
    void (*set)(core::AudioClipSettings&, const QVariant&);
};

[[nodiscard]] float number(const QVariant& v, float lo, float hi, float current) {
    bool ok = false;
    const double x = v.toDouble(&ok);
    return ok && std::isfinite(x) ? std::clamp(static_cast<float>(x), lo, hi) : current;
}

#define CP_NUMBER(KEY, MEMBER, LO, HI)                                                             \
    {KEY, true, [](const core::AudioClipSettings& s) { return QVariant(static_cast<double>(s.MEMBER)); }, \
     [](core::AudioClipSettings& s, const QVariant& v) { s.MEMBER = number(v, LO, HI, s.MEMBER); }}

const VoiceField kVoiceFields[] = {
    {"stem", false, [](const core::AudioClipSettings& s) { return QVariant(static_cast<int>(s.stem.mode)); },
     [](core::AudioClipSettings& s, const QVariant& v) {
         s.stem.mode = static_cast<core::StemMode>(std::clamp(v.toInt(), 0, 2));
     }},
    CP_NUMBER("stemStrength", stem.strength, 0.0f, 1.0f),
    {"denoiseOn", false,
     [](const core::AudioClipSettings& s) { return QVariant(s.denoise.mode != core::NoiseReductionMode::Off); },
     [](core::AudioClipSettings& s, const QVariant& v) {
         s.denoise.mode = v.toBool() ? core::NoiseReductionMode::Spectral : core::NoiseReductionMode::Off;
     }},
    CP_NUMBER("denoiseStrength", denoise.strength, 0.0f, 1.0f),
    {"enhanceOn", false, [](const core::AudioClipSettings& s) { return QVariant(s.enhance.enabled); },
     [](core::AudioClipSettings& s, const QVariant& v) { s.enhance.enabled = v.toBool(); }},
    CP_NUMBER("enhanceAmount", enhance.amount, 0.0f, 1.0f),
    {"character", false,
     [](const core::AudioClipSettings& s) { return QVariant(static_cast<int>(s.voiceChanger.character)); },
     [](core::AudioClipSettings& s, const QVariant& v) {
         s.voiceChanger.character = static_cast<core::VoiceCharacter>(
             std::clamp(v.toInt(), 0, static_cast<int>(core::VoiceCharacter::Underwater)));
     }},
    CP_NUMBER("pitch", voiceChanger.pitchSemitones, -12.0f, 12.0f),
    CP_NUMBER("voiceMix", voiceChanger.mix, 0.0f, 1.0f),
    CP_NUMBER("bass", tone.bassDb, -12.0f, 12.0f),
    CP_NUMBER("mid", tone.midDb, -12.0f, 12.0f),
    CP_NUMBER("treble", tone.trebleDb, -12.0f, 12.0f),
};

#undef CP_NUMBER

} // namespace

AudioStudioController::AudioStudioController(ProjectController& projectController,
                                             MediaBinModel& mediaBinModel,
                                             PlaybackController& playbackController,
                                             TimelineController& timelineController,
                                             QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      timelineController_(timelineController),
      recorderStart_([](audio::VoiceRecorder& r, const fs::path& file, const std::string& device) {
          return r.start(file, device);
      }) {
    worker_.setMaxThreadCount(1);
    previewWorker_.setMaxThreadCount(1);
    recordWorker_.setMaxThreadCount(1);

    connect(&projectController_, &ProjectController::projectMutated, this, [this] {
        Q_EMIT projectAudioChanged();
        Q_EMIT selectionStateChanged();
    });
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        discardTaps();
        cancelJobs();
        cancelRecording();
        Q_EMIT projectAudioChanged();
    });
    connect(&timelineController_, &TimelineController::selectionChanged, this,
            [this] { discardTaps(); }); // Also tells the view about the new selection
    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this](bool playing) {
        if (playing) {
            stopPreview();
        }
    });

    previewTimer_.setInterval(100);
    connect(&previewTimer_, &QTimer::timeout, this, [this] {
        if (!player_.isPlaying()) {
            stopPreview();
        }
        Q_EMIT previewChanged();
    });
    recordTimer_.setInterval(50);
    connect(&recordTimer_, &QTimer::timeout, this, [this] {
        const auto peak = static_cast<double>(recorder_.takePeakLevel());
        recordLevel_ = std::max(peak, recordLevel_ * 0.85);
        Q_EMIT recordingChanged();
    });
}

AudioStudioController::~AudioStudioController() {
    shutdown();
}

void AudioStudioController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    previewTimer_.stop();
    recordTimer_.stop();
    jobStop_.request_stop();
    previewWorker_.start([this] { player_.stop(); });
    worker_.waitForDone();
    previewWorker_.waitForDone();
    recordWorker_.waitForDone();
    if (recorder_.isRecording()) {
        (void)recorder_.stop(); // The take stays on disk
    }
}

// ---- Jobs and status --------------------------------------------------------------------------

void AudioStudioController::enqueue(const QString& what,
                                    std::function<std::function<void()>(std::stop_token)> work) {
    if (shutDown_) {
        return;
    }
    ++pendingJobs_;
    setStatus(what, false);
    // `this` outlives the job: the destructor waits for the worker, and Qt drops a queued call to a
    // destroyed receiver.
    worker_.start([this, work = std::move(work), stop = jobStop_.get_token()] {
        std::function<void()> finish = work(stop);
        QMetaObject::invokeMethod(
            this,
            [this, finish = std::move(finish), stop] {
                --pendingJobs_;
                if (stop.stop_requested()) {
                    setStatus(QStringLiteral("Cancelled"), false);
                } else {
                    finish();
                }
                Q_EMIT statusChanged();
            },
            Qt::QueuedConnection);
    });
}

void AudioStudioController::cancelJobs() {
    if (pendingJobs_ > 0) {
        jobStop_.request_stop();
        jobStop_ = std::stop_source();
    }
}

void AudioStudioController::setStatus(const QString& text, bool isError) {
    statusText_ = text;
    statusIsError_ = isError;
    Q_EMIT statusChanged();
}

void AudioStudioController::clearStatus() {
    setStatus({}, false);
}

bool AudioStudioController::report(bool done, const QString& success) {
    setStatus(done ? success : projectController_.statusMessage(), !done);
    return done;
}

// ---- Library ----------------------------------------------------------------------------------

void AudioStudioController::setShowEffects(bool on) {
    if (showEffects_ != on) {
        showEffects_ = on;
        libraryCategory_ = QStringLiteral("All");
        Q_EMIT libraryChanged();
    }
}

QStringList AudioStudioController::libraryCategories() const {
    QStringList out{QStringLiteral("All")};
    for (const audio::SoundLibraryItem& item : audio::soundLibrary()) {
        const QString category = toQString(item.category);
        if ((item.kind == audio::SoundKind::Effect) == showEffects_ && !out.contains(category)) {
            out.push_back(category);
        }
    }
    return out;
}

void AudioStudioController::setLibraryCategory(const QString& category) {
    if (libraryCategory_ != category && libraryCategories().contains(category)) {
        libraryCategory_ = category;
        Q_EMIT libraryChanged();
    }
}

void AudioStudioController::setSearchQuery(const QString& query) {
    if (searchQuery_ != query) {
        searchQuery_ = query;
        Q_EMIT libraryChanged();
    }
}

QVariantList AudioStudioController::libraryItems() const {
    QVariantList out;
    const QString needle = searchQuery_.trimmed();
    for (const audio::SoundLibraryItem& item : audio::soundLibrary()) {
        const QString name = toQString(item.name);
        const QString category = toQString(item.category);
        const QString description = toQString(item.description);
        if ((item.kind == audio::SoundKind::Effect) != showEffects_ ||
            (libraryCategory_ != QLatin1String("All") && libraryCategory_ != category) ||
            !(name + QLatin1Char(' ') + category + QLatin1Char(' ') + description)
                 .contains(needle, Qt::CaseInsensitive)) {
            continue;
        }
        out.push_back(QVariantMap{
            {QStringLiteral("id"), toQString(item.id)},
            {QStringLiteral("name"), name},
            {QStringLiteral("category"), category},
            {QStringLiteral("description"), description},
            {QStringLiteral("durationText"), durationText(item.durationSeconds)},
            {QStringLiteral("bpm"), item.bpm},
            {QStringLiteral("isMusic"), item.kind == audio::SoundKind::Music},
        });
    }
    return out;
}

QVariantList AudioStudioController::projectAudio() const {
    std::vector<const core::MediaAsset*> assets;
    for (const auto& [id, asset] : projectController_.project().assets) {
        if (asset.audio.has_value() && !asset.filePath.empty()) {
            assets.push_back(&asset);
        }
    }
    std::sort(assets.begin(), assets.end(), [](const auto* a, const auto* b) {
        return a->name != b->name ? a->name < b->name : a->id < b->id;
    });
    QVariantList out;
    for (const core::MediaAsset* asset : assets) {
        out.push_back(QVariantMap{
            {QStringLiteral("id"), toQString(asset->id.value())},
            {QStringLiteral("name"), toQString(asset->name)},
            {QStringLiteral("durationText"), durationText(asset->duration.toSecondsDouble())},
            {QStringLiteral("credit"), toQString(asset->licenseNote)},
            {QStringLiteral("bpm"), asset->beats.has_value() ? asset->beats->bpm : 0.0},
        });
    }
    return out;
}

void AudioStudioController::setDuckMusic(bool on) {
    if (duckMusic_ != on) {
        duckMusic_ = on;
        Q_EMIT optionsChanged();
    }
}

AudioStudioController::Placement AudioStudioController::placeAtTime(double seconds,
                                                                    std::string_view trackName) const {
    const double at = seconds >= 0.0 ? seconds : playbackController_.playheadSeconds();
    return [sequenceId = projectController_.activeSequenceId(), at, trackName](const core::MediaAsset& asset) {
        auto edit = [sequenceId, at, trackName, id = asset.id](core::Project& project) -> core::Result<void> {
            const core::MediaAsset& media = project.assets.at(id);
            const core::Rational fps = project.sequences.at(sequenceId).frameRate;
            core::Clip clip;
            clip.id = core::makeUniqueClipId(project, "clip_audio_");
            clip.name = media.name;
            clip.source = core::MediaClipSource{id};
            clip.timelineStart = core::RationalTime{std::llround(at * fps.toDouble()), fps};
            clip.duration = std::max(core::RationalTime{1, fps},
                                     media.duration.rescaledTo(fps, core::RoundingMode::Floor));
            clip.sourceIn = core::RationalTime{0, fps};
            const auto placed = core::placeAudioClip(project, sequenceId, std::move(clip), trackName);
            return placed ? core::Result<void>::ok()
                          : core::Result<void>(core::Err(placed.error().code, placed.error().message));
        };
        return std::make_unique<core::EditTracksCommand>(sequenceId, "Add " + asset.name, std::move(edit));
    };
}

AudioStudioController::Placement AudioStudioController::placeAsBackground() const {
    core::BackgroundMusicOptions options;
    options.duckUnderVoice = duckMusic_;
    return [sequenceId = projectController_.activeSequenceId(), options](const core::MediaAsset& asset) {
        return std::make_unique<core::EditTracksCommand>(
            sequenceId,
            "Add Background Music",
            [sequenceId, options, id = asset.id](core::Project& project) -> core::Result<void> {
                const auto added = core::addBackgroundMusic(project, sequenceId, id, options);
                return added ? core::Result<void>::ok()
                             : core::Result<void>(core::Err(added.error().code, added.error().message));
            });
    };
}

void AudioStudioController::addFile(const fs::path& file,
                                    const QString& name,
                                    std::string credit,
                                    std::optional<core::BeatGrid> beats,
                                    Placement place,
                                    const QString& success) {
    for (const auto& [id, asset] : projectController_.project().assets) {
        if (asset.filePath == file) { // Used before: no second copy in the project
            report(!place || projectController_.executeCommand(place(asset)), success);
            return;
        }
    }
    MediaBinModel::ImportRequest request;
    request.path = file;
    request.name = name.toStdString();
    request.licenseNote = std::move(credit);
    request.place = std::move(place);
    if (beats.has_value()) {
        request.prepare = [beats = std::move(beats)](core::MediaAsset& asset) { asset.beats = beats; };
    }
    request.done = [this, success](const QString& error) {
        setStatus(error.isEmpty() ? success : error, !error.isEmpty());
    };
    mediaBinModel_.importFile(std::move(request));
}

bool AudioStudioController::addLibrarySound(const QString& libraryId, Placement place) {
    const audio::SoundLibraryItem* item = audio::findSoundLibraryItem(libraryId.toStdString());
    if (item == nullptr) {
        return false;
    }
    const QString name = toQString(item->name);
    enqueue(QStringLiteral("Preparing %1...").arg(name),
            [this, item, name, place = std::move(place), dir = projectController_.appDataRoot() / "sound_library"](
                std::stop_token stop) -> std::function<void()> {
                const auto file = libraryFile(dir, std::string(item->id), stop);
                if (!file) {
                    return [this, error = QString::fromStdString(file.error().message)] { setStatus(error, true); };
                }
                return [this, item, name, place, path = file.value()] {
                    std::optional<core::BeatGrid> beats;
                    if (item->bpm > 0.0) {
                        beats = core::makeSteadyBeatGrid(item->bpm, 0.0, item->durationSeconds);
                    }
                    addFile(path, name, std::string(audio::kBuiltInSoundLicense), std::move(beats), place,
                            QStringLiteral("Added %1").arg(name));
                };
            });
    return true;
}

bool AudioStudioController::insertSound(const QString& libraryId, double atSeconds) {
    const audio::SoundLibraryItem* item = audio::findSoundLibraryItem(libraryId.toStdString());
    return item != nullptr &&
           addLibrarySound(libraryId,
                           placeAtTime(atSeconds,
                                       item->kind == audio::SoundKind::Music ? core::kMusicTrackName
                                                                             : core::kSoundEffectsTrackName));
}

bool AudioStudioController::useAsBackground(const QString& libraryId) {
    return addLibrarySound(libraryId, placeAsBackground());
}

bool AudioStudioController::insertProjectAudio(const QString& assetId, double atSeconds) {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.toStdString()});
    if (it == assets.end() || !it->second.audio.has_value()) {
        return false;
    }
    const QString name = toQString(it->second.name);
    return report(projectController_.executeCommand(placeAtTime(atSeconds, core::kMusicTrackName)(it->second)),
                  QStringLiteral("Added %1").arg(name));
}

bool AudioStudioController::useAssetAsBackground(const QString& assetId) {
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(core::AssetId{assetId.toStdString()});
    return it != assets.end() && report(projectController_.executeCommand(placeAsBackground()(it->second)),
                                        QStringLiteral("Added background music"));
}

bool AudioStudioController::importSoundOf(const QUrl& mediaUrl) {
    if (!mediaUrl.isLocalFile()) {
        return false;
    }
    const QString name = mediaUrl.fileName().section(QLatin1Char('.'), 0, -2) + QStringLiteral(" (Audio)");
    enqueue(QStringLiteral("Extracting audio..."),
            [this, name, source = toPath(mediaUrl), out = newFile("generated_audio", "extracted")](
                std::stop_token stop) -> std::function<void()> {
                const auto probed = media::MediaProber::probeFile(source, core::AssetId{"probe"});
                QString error;
                if (!probed) {
                    error = QString::fromStdString(probed.error().message);
                } else if (!probed->asset.audio.has_value()) {
                    error = QStringLiteral("This file has no sound");
                } else if (const auto done = audio::extractAudioToWav(
                               source, 0.0, probed->asset.duration.toSecondsDouble(), out, stop);
                           !done) {
                    error = QString::fromStdString(done.error().message);
                }
                return [this, name, out, error] {
                    if (error.isEmpty()) {
                        addFile(out, name, {}, std::nullopt, nullptr,
                                QStringLiteral("Extracted audio is in Project Audio"));
                    } else {
                        setStatus(error, true);
                    }
                };
            });
    return true;
}

// ---- Audition ---------------------------------------------------------------------------------

void AudioStudioController::togglePreview(const QString& id) {
    const bool same = previewId_ == id;
    stopPreview();
    if (same || shutDown_ || recordState_ != RecordState::Idle) {
        return;
    }
    fs::path assetFile;
    std::string libraryId;
    double seconds = 0.0;
    if (id.startsWith(kAssetPrefix)) {
        const auto& assets = projectController_.project().assets;
        const auto it = assets.find(core::AssetId{id.mid(kAssetPrefix.size()).toStdString()});
        if (it == assets.end()) {
            return;
        }
        assetFile = it->second.filePath;
        seconds = it->second.duration.toSecondsDouble();
    } else if (const auto* item = audio::findSoundLibraryItem(id.toStdString())) {
        libraryId = std::string(item->id);
        seconds = item->durationSeconds;
    } else {
        return;
    }
    playbackController_.pause();
    previewId_ = id;
    Q_EMIT previewChanged();
    previewWorker_.start([this, request = previewRequest_, assetFile, libraryId, seconds,
                          dir = projectController_.appDataRoot() / "sound_library"] {
        core::Result<fs::path> file = assetFile;
        if (!libraryId.empty()) {
            file = libraryFile(dir, libraryId, {});
        }
        QString error;
        if (!file) {
            error = QString::fromStdString(file.error().message);
        } else if (const auto playing = player_.play(file.value(), seconds); !playing) {
            error = QString::fromStdString(playing.error().message);
        }
        QMetaObject::invokeMethod(
            this,
            [this, request, error] {
                if (request != previewRequest_) {
                    return; // Another sound was picked meanwhile; its own job or `stop` follows
                }
                if (error.isEmpty()) {
                    previewTimer_.start();
                } else {
                    stopPreview();
                    setStatus(error, true);
                }
            },
            Qt::QueuedConnection);
    });
}

void AudioStudioController::stopPreview() {
    if (previewId_.isEmpty()) {
        return;
    }
    ++previewRequest_;
    previewId_.clear();
    previewTimer_.stop();
    previewWorker_.start([this] { player_.stop(); });
    Q_EMIT previewChanged();
}

// ---- Credits ----------------------------------------------------------------------------------

bool AudioStudioController::setCredit(const QString& assetId, const QString& credit) {
    const core::AssetId id{assetId.toStdString()};
    const auto it = projectController_.project().assets.find(id);
    const std::string note = credit.trimmed().left(500).toStdString();
    return it != projectController_.project().assets.end() && it->second.licenseNote != note &&
           projectController_.executeCommand(std::make_unique<core::SetAssetLicenseNoteCommand>(id, note));
}

QString AudioStudioController::creditsText() const {
    QStringList lines;
    for (const QVariant& entry : projectAudio()) {
        const QVariantMap m = entry.toMap();
        if (const QString credit = m.value(QStringLiteral("credit")).toString(); !credit.isEmpty()) {
            lines.push_back(m.value(QStringLiteral("name")).toString() + QStringLiteral(": ") + credit);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

bool AudioStudioController::copyCredits() {
    const QString text = creditsText();
    if (text.isEmpty()) {
        setStatus(QStringLiteral("No media in this project has a credit note"), false);
        return false;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("Credits copied"), false);
    return true;
}

// ---- Recording --------------------------------------------------------------------------------

double AudioStudioController::recordSeconds() const noexcept {
    return recordState_ == RecordState::Recording ? recorder_.recordedSeconds() : 0.0;
}

QStringList AudioStudioController::microphones() const {
    return QStringList{QStringLiteral("System default microphone")} + microphones_;
}

void AudioStudioController::setMicrophoneIndex(int index) {
    if (index != microphoneIndex_ && index >= 0 && index <= microphones_.size()) {
        microphoneIndex_ = index;
        Q_EMIT microphonesChanged();
    }
}

void AudioStudioController::setPlayWhileRecording(bool on) {
    if (playWhileRecording_ != on) {
        playWhileRecording_ = on;
        Q_EMIT optionsChanged();
    }
}

void AudioStudioController::refreshMicrophones() {
    if (shutDown_) {
        return;
    }
    recordWorker_.start([this] {
        QStringList names;
        if (const auto found = audio::VoiceRecorder::enumerateMicrophones()) {
            for (const audio::AudioDeviceInfo& info : found.value()) {
                names.push_back(QString::fromStdString(info.name));
            }
        }
        QMetaObject::invokeMethod(
            this,
            [this, names] {
                if (names == microphones_) {
                    return;
                }
                const QString chosen = microphones().value(microphoneIndex_);
                microphones_ = names;
                microphoneIndex_ = std::max(0, static_cast<int>(microphones().indexOf(chosen)));
                Q_EMIT microphonesChanged();
            },
            Qt::QueuedConnection);
    });
}

fs::path AudioStudioController::newFile(const char* folder, const char* prefix) const {
    const std::string stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")).toStdString();
    return projectController_.appDataRoot() / folder / (std::string(prefix) + "_" + stamp + ".wav");
}

void AudioStudioController::setRecordState(RecordState state) {
    recordState_ = state;
    recordLevel_ = 0.0;
    state == RecordState::Recording ? recordTimer_.start() : recordTimer_.stop();
    Q_EMIT recordingChanged();
}

bool AudioStudioController::startRecording() {
    if (shutDown_ || recordState_ != RecordState::Idle) {
        return false;
    }
    stopPreview();
    playbackController_.pause();
    cancelAfterOpening_ = false;
    recordFile_ = newFile("recordings", "voiceover");
    setRecordState(RecordState::Opening);
    const std::string device =
        microphoneIndex_ > 0 ? microphones().value(microphoneIndex_).toStdString() : std::string();
    recordWorker_.start([this, device, file = recordFile_, open = recorderStart_] {
        const core::Result<void> opened = open(recorder_, file, device);
        QMetaObject::invokeMethod(
            this, [this, opened] { onRecordingOpened(opened); }, Qt::QueuedConnection);
    });
    return true;
}

void AudioStudioController::onRecordingOpened(const core::Result<void>& opened) {
    if (!opened) {
        setRecordState(RecordState::Idle);
        setStatus(QString::fromStdString(opened.error().message), true);
        return;
    }
    setRecordState(RecordState::Recording);
    if (cancelAfterOpening_) {
        cancelRecording();
        return;
    }
    if (playWhileRecording_) {
        playbackController_.play();
    }
    recordLeadSeconds_ = recorder_.recordedSeconds();
    recordStart_ = playbackController_.currentTime();
    setStatus({}, false);
}

void AudioStudioController::stopRecording() {
    if (recordState_ != RecordState::Recording) {
        return;
    }
    playbackController_.pause();
    setRecordState(RecordState::Saving);
    recordWorker_.start([this] {
        const core::Result<void> saved = recorder_.stop();
        QMetaObject::invokeMethod(
            this,
            [this, saved, dropped = recorder_.droppedFrames()] {
                setRecordState(RecordState::Idle);
                if (!saved) {
                    setStatus(QString::fromStdString(saved.error().message), true);
                    return;
                }
                const core::SequenceId sequenceId = projectController_.activeSequenceId();
                int take = 1;
                for (const auto& [id, asset] : projectController_.project().assets) {
                    take += asset.name.starts_with("Voiceover ") ? 1 : 0;
                }
                addFile(
                    recordFile_, QStringLiteral("Voiceover %1").arg(take), {}, std::nullopt,
                    [sequenceId, at = recordStart_, lead = recordLeadSeconds_](const core::MediaAsset& asset) {
                        return std::make_unique<core::EditTracksCommand>(
                            sequenceId, "Record Voiceover",
                            [sequenceId, at, lead, id = asset.id](core::Project& project) -> core::Result<void> {
                                const core::MediaAsset& media = project.assets.at(id);
                                const core::Rational fps = project.sequences.at(sequenceId).frameRate;
                                core::Clip clip;
                                clip.id = core::makeUniqueClipId(project, "clip_voice_");
                                clip.name = media.name;
                                clip.source = core::MediaClipSource{id};
                                clip.timelineStart = at.rescaledTo(fps, core::RoundingMode::Nearest);
                                const core::RationalTime whole =
                                    media.duration.rescaledTo(fps, core::RoundingMode::Floor);
                                clip.sourceIn = core::RationalTime{std::llround(lead * fps.toDouble()), fps};
                                if (clip.sourceIn >= whole) {
                                    clip.sourceIn = core::RationalTime{0, fps};
                                }
                                clip.duration = std::max(core::RationalTime{1, fps}, whole - clip.sourceIn);
                                const auto placed = core::placeAudioClip(
                                    project, sequenceId, std::move(clip), core::kVoiceoverTrackName);
                                return placed ? core::Result<void>::ok()
                                              : core::Result<void>(
                                                    core::Err(placed.error().code, placed.error().message));
                            });
                    },
                    dropped > 0 ? QStringLiteral("Recording added, but the disk was too slow and parts are missing")
                                : QStringLiteral("Recording added at its start position"));
            },
            Qt::QueuedConnection);
    });
}

void AudioStudioController::cancelRecording() {
    if (recordState_ == RecordState::Opening) {
        cancelAfterOpening_ = true;
        return;
    }
    if (recordState_ != RecordState::Recording) {
        return;
    }
    playbackController_.pause();
    setRecordState(RecordState::Saving);
    recordWorker_.start([this] {
        recorder_.cancel();
        QMetaObject::invokeMethod(
            this,
            [this] {
                setRecordState(RecordState::Idle);
                setStatus(QStringLiteral("Recording discarded"), false);
            },
            Qt::QueuedConnection);
    });
}

// ---- Selection --------------------------------------------------------------------------------

AudioStudioController::Selected AudioStudioController::findClip(const core::ClipId& id) const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || id.empty()) {
        return {};
    }
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id != id) {
                continue;
            }
            Selected s{&t, &c, nullptr};
            if (const auto* source = std::get_if<core::MediaClipSource>(&c.source)) {
                const auto& assets = projectController_.project().assets;
                if (const auto it = assets.find(source->assetId); it != assets.end()) {
                    s.asset = &it->second;
                }
            }
            return s;
        }
    }
    return {};
}

AudioStudioController::Selected AudioStudioController::selected() const {
    return findClip(core::ClipId{timelineController_.selectedClipId().toStdString()});
}

const core::Clip* AudioStudioController::linkedAudioClip() const {
    const Selected s = selected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (s.clip == nullptr || s.track->type != core::TrackType::Video || !s.clip->linkGroupId.has_value()) {
        return nullptr;
    }
    for (const core::ClipLocation& loc : core::findClipsInLinkGroup(*seq, *s.clip->linkGroupId)) {
        const core::Track& t = seq->tracks[loc.trackIndex];
        if (t.type == core::TrackType::Audio && t.clips[loc.clipIndex].source == s.clip->source) {
            return &t.clips[loc.clipIndex];
        }
    }
    return nullptr;
}

std::vector<core::ClipId> AudioStudioController::selectedAudioClips() const {
    std::vector<core::ClipId> out;
    for (const QString& id : timelineController_.selectedClipIds()) {
        const Selected s = findClip(core::ClipId{id.toStdString()});
        if (s.clip != nullptr && s.track->type == core::TrackType::Audio) {
            out.push_back(s.clip->id);
        }
    }
    return out;
}

bool AudioStudioController::hasSoundClip() const {
    const Selected s = selected();
    return s.clip != nullptr && !soundIsOnLinkedClip() &&
           ((s.asset != nullptr && s.asset->audio.has_value()) ||
            std::holds_alternative<core::SequenceClipSource>(s.clip->source));
}

bool AudioStudioController::soundIsOnLinkedClip() const {
    return linkedAudioClip() != nullptr;
}

bool AudioStudioController::canDetach() const {
    const Selected s = selected();
    if (s.clip == nullptr || s.asset == nullptr || !s.asset->audio.has_value()) {
        return false;
    }
    return s.track->type == core::TrackType::Video
               ? soundIsOnLinkedClip() || (!s.clip->audioSettings.muted && !s.clip->timeRemap.isFreezeFrame())
               : s.clip->linkGroupId.has_value();
}

bool AudioStudioController::canSplitVocals() const {
    const Selected s = selected();
    return s.clip != nullptr && s.track->type == core::TrackType::Audio && s.asset != nullptr &&
           s.clip->audioSettings.stem.mode == core::StemMode::FullMix;
}

bool AudioStudioController::selectLinkedAudio() {
    const core::Clip* clip = linkedAudioClip();
    if (clip == nullptr) {
        return false;
    }
    timelineController_.selectClip(QString::fromStdString(clip->id.value()));
    return true;
}

// ---- Clip edits -------------------------------------------------------------------------------

bool AudioStudioController::runTrackEdit(const char* description,
                                         core::EditTracksCommand::Edit edit,
                                         const QString& success) {
    return report(projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
                      projectController_.activeSequenceId(), description, std::move(edit))),
                  success);
}

bool AudioStudioController::detachSelectedAudio() {
    const Selected s = selected();
    if (s.clip == nullptr) {
        return false;
    }
    core::ClipId sound;
    const bool done = runTrackEdit(
        "Detach Audio",
        [&sound, id = s.clip->id, seq = projectController_.activeSequenceId()](
            core::Project& project) -> core::Result<void> {
            const auto detached = core::detachAudio(project, seq, id);
            if (!detached) {
                return core::Err(detached.error().code, detached.error().message);
            }
            sound = detached.value();
            return core::Result<void>::ok();
        },
        QStringLiteral("Audio is now its own clip"));
    if (done) {
        timelineController_.selectClip(QString::fromStdString(sound.value()));
    }
    return done;
}

bool AudioStudioController::splitSelectedVocals() {
    const Selected s = selected();
    if (s.clip == nullptr) {
        return false;
    }
    return runTrackEdit(
        "Split Vocals and Music",
        [id = s.clip->id, seq = projectController_.activeSequenceId()](core::Project& project) -> core::Result<void> {
            const auto split = core::splitVocalsAndMusic(project, seq, id);
            return split ? core::Result<void>::ok()
                         : core::Result<void>(core::Err(split.error().code, split.error().message));
        },
        QStringLiteral("Vocals and music are on separate clips"));
}

bool AudioStudioController::mergeSelectedAudio() {
    const std::vector<core::ClipId> ids = selectedAudioClips();
    const core::SequenceId sequenceId = projectController_.activeSequenceId();
    if (ids.size() < 2U) {
        setStatus(QStringLiteral("Select at least two audio clips to merge"), true);
        return false;
    }
    const auto isolated = core::isolateAudioClips(
        projectController_.project(), sequenceId, ids, core::IsolatedClipUse::Mixdown);
    if (!isolated) {
        return false;
    }
    std::vector<core::Clip> originals;
    core::RationalTime start = findClip(ids.front()).clip->timelineStart;
    core::RationalTime end = start;
    for (const core::ClipId& id : ids) {
        const core::Clip& c = *findClip(id).clip;
        originals.push_back(c);
        start = std::min(start, c.timelineStart);
        end = std::max(end, c.timelineRange().end());
    }
    const auto snapshot = core::SequenceSnapshot::create(isolated.value(), sequenceId, 1);
    if (!snapshot) {
        return false;
    }
    enqueue(
        QStringLiteral("Merging %1 audio clips...").arg(ids.size()),
        [this, sequenceId, ids, originals, start, end, snap = snapshot.value(),
         out = newFile("generated_audio", "merged")](std::stop_token stop) -> std::function<void()> {
            const std::int64_t from = start.toSampleIndex(kRate, core::RoundingMode::Nearest);
            const auto done = audio::renderSequenceToWav(
                *snap, from, end.toSampleIndex(kRate, core::RoundingMode::Nearest) - from, out, stop);
            if (!done) {
                return [this, error = QString::fromStdString(done.error().message)] { setStatus(error, true); };
            }
            return [this, sequenceId, ids, originals, start, end, out] {
                for (const core::Clip& original : originals) {
                    const Selected now = findClip(original.id);
                    if (sequenceId != projectController_.activeSequenceId() || now.clip == nullptr ||
                        *now.clip != original) {
                        setStatus(QStringLiteral("The clips changed while they were being merged. Try again."), true);
                        return;
                    }
                }
                addFile(
                    out, QStringLiteral("Merged Audio"), {}, std::nullopt,
                    [sequenceId, ids, start, end](const core::MediaAsset& asset) {
                        return std::make_unique<core::EditTracksCommand>(
                            sequenceId, "Merge Audio Clips",
                            [sequenceId, ids, start, end, id = asset.id](core::Project& project) {
                                core::Clip clip;
                                clip.id = core::makeUniqueClipId(project, "clip_merged_");
                                clip.name = "Merged Audio";
                                clip.source = core::MediaClipSource{id};
                                clip.timelineStart = start;
                                clip.duration = end - start;
                                clip.sourceIn = core::RationalTime{0, start.rate()};
                                // The mixdown has the centre pan in it already
                                clip.audioSettings.gainDb.setStaticValue(-audio::MultiTrackMixer::kCentrePanDb);
                                return core::replaceWithMergedAudio(project, sequenceId, ids, std::move(clip));
                            });
                    },
                    QStringLiteral("Merged %1 clips into one").arg(ids.size()));
            };
        });
    return true;
}

bool AudioStudioController::saveSelectedSound(const QUrl& wavUrl) {
    const Selected s = selected();
    if (s.clip == nullptr || s.asset == nullptr || !s.asset->audio.has_value() || !wavUrl.isLocalFile()) {
        return false;
    }
    fs::path out = toPath(wavUrl);
    if (out.extension().empty()) {
        out += ".wav";
    }
    const double from = s.clip->sourceIn.toSecondsDouble();
    const double length = s.clip->timeRemap.effectiveSourceSpan(s.clip->duration).toSecondsDouble();
    enqueue(QStringLiteral("Saving audio..."),
            [this, source = s.asset->filePath, from, length, out](std::stop_token stop) -> std::function<void()> {
                // Written beside the target first, so a failure leaves an existing file alone
                fs::path partial = out;
                partial += ".part";
                auto done = audio::extractAudioToWav(source, from, length, partial, stop);
                if (done) {
                    std::error_code ec;
                    fs::rename(partial, out, ec);
                    if (ec) {
                        std::error_code ignored;
                        fs::remove(partial, ignored);
                        done = core::Err(core::ErrorCode::IoError, "Could not write to that location");
                    }
                }
                return [this, done] {
                    setStatus(done ? QStringLiteral("Audio saved") : QString::fromStdString(done.error().message),
                              !done);
                };
            });
    return true;
}

QVariantMap AudioStudioController::voice() const {
    const Selected s = selected();
    const core::AudioClipSettings settings = s.clip != nullptr ? s.clip->audioSettings : core::AudioClipSettings{};
    QVariantMap map;
    for (const VoiceField& field : kVoiceFields) {
        map.insert(QString::fromLatin1(field.key), field.get(settings));
    }
    map.insert(QStringLiteral("normalized"), settings.loudness.enabled);
    return map;
}

bool AudioStudioController::setVoice(const QString& key, const QVariant& value) {
    const auto* field = std::find_if(std::begin(kVoiceFields), std::end(kVoiceFields), [&key](const auto& f) {
        return key == QLatin1String(f.key);
    });
    const Selected s = selected();
    if (field == std::end(kVoiceFields) || s.clip == nullptr || s.track->locked) {
        return false;
    }
    core::Clip clip = *s.clip;
    field->set(clip.audioSettings, value);
    if (clip == *s.clip) {
        return false;
    }
    const core::ClipId id = clip.id;
    return projectController_.executeCommand(std::make_unique<core::ModifyClipPropertiesCommand>(
        projectController_.activeSequenceId(), id, std::move(clip),
        field->slider ? "voice." + std::string(field->key) + "." + std::to_string(dragEpoch_) : std::string(),
        "Edit Clip Sound"));
}

QVariantList AudioStudioController::voiceCharacters() const {
    QVariantList out;
    for (const audio::VoiceCharacterInfo& info : audio::voiceCharacters()) {
        out.push_back(QVariantMap{{QStringLiteral("value"), static_cast<int>(info.character)},
                                  {QStringLiteral("name"), toQString(info.name)},
                                  {QStringLiteral("description"), toQString(info.description)}});
    }
    return out;
}

// ---- Loudness ---------------------------------------------------------------------------------

QString AudioStudioController::loudnessText() const {
    const Selected s = selected();
    if (s.clip == nullptr || !s.clip->audioSettings.loudness.enabled) {
        return {};
    }
    const core::LoudnessSettings& l = s.clip->audioSettings.loudness;
    return QStringLiteral("%1 LUFS measured, %2%3 dB applied")
        .arg(static_cast<double>(l.measuredLufs), 0, 'f', 1)
        .arg(l.gainDb >= 0.0f ? QStringLiteral("+") : QString())
        .arg(static_cast<double>(l.gainDb), 0, 'f', 1);
}

bool AudioStudioController::normalizeSelected(double targetLufs) {
    struct Item {
        core::Clip original;
        std::shared_ptr<const core::SequenceSnapshot> snapshot;
        core::LoudnessSettings result;
    };
    const core::SequenceId sequenceId = projectController_.activeSequenceId();
    std::vector<core::ClipId> ids = selectedAudioClips();
    if (const Selected s = selected(); hasSoundClip() && s.track->type != core::TrackType::Audio) {
        ids.push_back(s.clip->id);
    }
    const auto target = static_cast<float>(std::clamp(targetLufs, -40.0, -5.0));
    std::vector<Item> items;
    for (const core::ClipId& id : ids) {
        const Selected s = findClip(id);
        const auto isolated = core::isolateAudioClips(
            projectController_.project(), sequenceId, {id}, core::IsolatedClipUse::Measure);
        if (s.track->locked || !isolated) {
            continue;
        }
        if (const auto snapshot = core::SequenceSnapshot::create(isolated.value(), sequenceId, 1)) {
            items.push_back({*s.clip, snapshot.value(), {}});
        }
    }
    if (items.empty()) {
        setStatus(QStringLiteral("Select an unlocked clip with sound"), true);
        return false;
    }
    enqueue(QStringLiteral("Measuring loudness..."),
            [this, sequenceId, target, items = std::move(items)](std::stop_token stop) mutable -> std::function<void()> {
                for (Item& item : items) {
                    const auto measured = audio::measureSequenceLoudness(
                        *item.snapshot, 0,
                        item.original.duration.toSampleIndex(kRate, core::RoundingMode::Nearest), stop);
                    if (!measured) {
                        return [this, error = QString::fromStdString(measured.error().message)] {
                            setStatus(error, true);
                        };
                    }
                    item.result = {.enabled = true,
                                   .targetLufs = target,
                                   .measuredLufs = measured->integratedLufs,
                                   .gainDb = audio::normalizationGainDb(measured.value(), target)};
                }
                return [this, sequenceId, items] {
                    auto macro = std::make_unique<core::MacroCommand>("Normalize Loudness");
                    for (const Item& item : items) {
                        const Selected now = findClip(item.original.id);
                        if (now.clip == nullptr || now.clip->source != item.original.source ||
                            item.result.measuredLufs <= -70.0f) {
                            continue; // Deleted meanwhile, or silent
                        }
                        core::Clip clip = *now.clip;
                        clip.audioSettings.loudness = item.result;
                        macro->addCommand(std::make_unique<core::ModifyClipPropertiesCommand>(
                            sequenceId, item.original.id, std::move(clip), "", "Normalize Loudness"));
                    }
                    if (macro->empty()) {
                        setStatus(QStringLiteral("There is no sound to normalize"), true);
                        return;
                    }
                    const bool held = std::any_of(items.begin(), items.end(), [](const Item& i) {
                        return i.result.gainDb < i.result.targetLufs - i.result.measuredLufs - 0.05f;
                    });
                    report(projectController_.executeCommand(std::move(macro)),
                           held ? QStringLiteral("Normalized. Loud peaks keep it below the target")
                                : QStringLiteral("Loudness normalized"));
                };
            });
    return true;
}

bool AudioStudioController::clearNormalization() {
    const Selected s = selected();
    if (s.clip == nullptr || !s.clip->audioSettings.loudness.enabled) {
        return false;
    }
    core::Clip clip = *s.clip;
    clip.audioSettings.loudness = {};
    const core::ClipId id = clip.id;
    return projectController_.executeCommand(std::make_unique<core::ModifyClipPropertiesCommand>(
        projectController_.activeSequenceId(), id, std::move(clip), "", "Remove Normalization"));
}

// ---- Beats ------------------------------------------------------------------------------------

int AudioStudioController::beatCount() const {
    const Selected s = selected();
    return s.asset != nullptr && s.asset->beats.has_value() ? static_cast<int>(s.asset->beats->beatSamples.size()) : 0;
}

double AudioStudioController::beatBpm() const {
    const Selected s = selected();
    return s.asset != nullptr && s.asset->beats.has_value() ? s.asset->beats->bpm : 0.0;
}

bool AudioStudioController::timelineHasBeats() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const auto& assets = projectController_.project().assets;
    return std::any_of(seq->tracks.begin(), seq->tracks.end(), [&assets](const core::Track& t) {
        return !t.muted && std::any_of(t.clips.begin(), t.clips.end(), [&assets](const core::Clip& c) {
            const auto* source = std::get_if<core::MediaClipSource>(&c.source);
            const auto it = source != nullptr ? assets.find(source->assetId) : assets.end();
            return it != assets.end() && it->second.beats.has_value() && !c.audioSettings.muted;
        });
    });
}

bool AudioStudioController::findBeats() {
    const Selected s = selected();
    if (s.asset == nullptr || !s.asset->audio.has_value()) {
        setStatus(QStringLiteral("Select a music clip first"), true);
        return false;
    }
    enqueue(QStringLiteral("Finding beats..."),
            [this, id = s.asset->id, file = s.asset->filePath, seconds = s.asset->duration.toSecondsDouble()](
                std::stop_token stop) -> std::function<void()> {
                const auto found = audio::findBeatsInFile(file, seconds, stop);
                return [this, id, found] {
                    if (!found) {
                        setStatus(QString::fromStdString(found.error().message) +
                                      QStringLiteral(". You can tap the beat instead."),
                                  true);
                        return;
                    }
                    report(projectController_.executeCommand(
                               std::make_unique<core::SetAssetBeatsCommand>(id, found.value(), "Find Beats")),
                           QStringLiteral("Found %1 beats at %2 BPM")
                               .arg(found->beatSamples.size())
                               .arg(found->bpm, 0, 'f', 1));
                };
            });
    return true;
}

bool AudioStudioController::tapBeat() {
    const Selected s = selected();
    if (s.asset == nullptr || !s.asset->audio.has_value()) {
        return false;
    }
    const core::RationalTime local = playbackController_.currentTime() - s.clip->timelineStart;
    if (!playbackController_.isPlaying() || local.isNegative() || local >= s.clip->duration) {
        setStatus(QStringLiteral("Play the selected music clip, then tap along"), true);
        return false;
    }
    if (tapAsset_ != s.asset->id || taps_.size() >= 2000U) {
        taps_.clear();
    }
    tapAsset_ = s.asset->id;
    taps_.push_back(s.clip->mapToExactSourceTime(local).toSecondsDouble());
    Q_EMIT selectionStateChanged();
    return true;
}

bool AudioStudioController::applyTaps() {
    const auto it = projectController_.project().assets.find(tapAsset_);
    if (it == projectController_.project().assets.end()) {
        return false;
    }
    const auto grid = core::beatGridFromTaps(taps_, it->second.duration.toSecondsDouble());
    if (!grid) {
        setStatus(QString::fromStdString(grid.error().message), true);
        return false;
    }
    const core::AssetId id = tapAsset_;
    discardTaps();
    return report(projectController_.executeCommand(
                      std::make_unique<core::SetAssetBeatsCommand>(id, grid.value(), "Tap Beats")),
                  QStringLiteral("Beats set to %1 BPM").arg(grid->bpm, 0, 'f', 1));
}

void AudioStudioController::discardTaps() {
    taps_.clear();
    tapAsset_ = {};
    Q_EMIT selectionStateChanged();
}

bool AudioStudioController::clearBeats() {
    const Selected s = selected();
    return s.asset != nullptr && s.asset->beats.has_value() &&
           report(projectController_.executeCommand(std::make_unique<core::SetAssetBeatsCommand>(
                      s.asset->id, std::nullopt, "Remove Beats")),
                  QStringLiteral("Beats removed"));
}

bool AudioStudioController::cutAtBeats(int beatsPerCut) {
    const Selected s = selected();
    if (s.clip == nullptr) {
        setStatus(QStringLiteral("Select the clip to cut"), true);
        return false;
    }
    const core::SequenceId seq = projectController_.activeSequenceId();
    const auto times = core::everyNthBeat(core::sequenceBeatTimes(projectController_.project(), seq), beatsPerCut);
    return runTrackEdit(
        "Cut at Beats",
        [id = s.clip->id, seq, times](core::Project& project) -> core::Result<void> {
            const auto cuts = core::splitClipAtTimes(project, seq, id, times);
            if (!cuts) {
                return core::Err(cuts.error().code, cuts.error().message);
            }
            return cuts.value() > 0U ? core::Result<void>::ok()
                                     : core::Result<void>(core::Err(core::ErrorCode::NotFound,
                                                                    "No beat falls inside the selected clip"));
        },
        QStringLiteral("Clip cut at the beats"));
}

bool AudioStudioController::fitClipsToBeats(int beatsPerCut) {
    std::vector<core::ClipId> ids;
    for (const QString& id : timelineController_.selectedClipIds()) {
        const Selected s = findClip(core::ClipId{id.toStdString()});
        if (s.clip != nullptr && s.track->type == core::TrackType::Video) {
            ids.push_back(s.clip->id);
        }
    }
    if (ids.empty()) {
        setStatus(QStringLiteral("Select the video or photo clips to line up"), true);
        return false;
    }
    const core::SequenceId seq = projectController_.activeSequenceId();
    const auto times = core::everyNthBeat(core::sequenceBeatTimes(projectController_.project(), seq), beatsPerCut);
    std::size_t onBeat = 0;
    const bool done = runTrackEdit(
        "Fit Clips to Beats",
        [&onBeat, ids, seq, times](core::Project& project) -> core::Result<void> {
            const auto fitted = core::fitClipsToTimes(project, seq, ids, times);
            if (!fitted) {
                return core::Err(fitted.error().code, fitted.error().message);
            }
            onBeat = fitted.value();
            return core::Result<void>::ok();
        },
        {});
    if (done) {
        setStatus(QStringLiteral("%1 of %2 cuts are on the beat").arg(onBeat).arg(ids.size()), false);
    }
    return done;
}

} // namespace cutpro::app
