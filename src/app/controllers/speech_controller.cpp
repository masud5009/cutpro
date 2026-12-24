#include "controllers/speech_controller.h"

#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/command.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/caption_ops.h>

#include <QDateTime>
#include <QLocale>
#include <QMetaObject>

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>

namespace cutpro::app {

namespace {
namespace fs = std::filesystem;
}

SpeechController::SpeechController(ProjectController& projectController,
                                   MediaBinModel& mediaBinModel,
                                   PlaybackController& playbackController,
                                   CaptionController& captionController,
                                   QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      captionController_(captionController) {
    worker_.setMaxThreadCount(1);
    previewWorker_.setMaxThreadCount(1);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        ++projectEpoch_;
        cancel();
        stopPreview();
    });
    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this](bool playing) {
        if (playing) {
            stopPreview();
        }
    });
    previewTimer_.setInterval(150);
    connect(&previewTimer_, &QTimer::timeout, this, [this] {
        if (!player_.isPlaying()) {
            stopPreview();
        }
    });
}

SpeechController::~SpeechController() {
    shutdown();
}

void SpeechController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    previewTimer_.stop();
    jobStop_.request_stop();
    previewWorker_.start([this] { player_.stop(); });
    worker_.waitForDone();
    previewWorker_.waitForDone();
}

QVariantList SpeechController::voices() const {
    QVariantList out;
    for (const ai::SpeechVoice& v : voices_) {
        const QString code = QString::fromStdString(v.language);
        const QLocale locale(code);
        const QString language = locale.language() == QLocale::C ? code : QLocale::languageToString(locale.language());
        out.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromStdString(v.id)},
            {QStringLiteral("name"), QStringLiteral("%1 (%2, %3)")
                                         .arg(QString::fromStdString(v.name),
                                              language,
                                              v.female ? QStringLiteral("female") : QStringLiteral("male"))},
            {QStringLiteral("language"), code},
        });
    }
    return out;
}

void SpeechController::setVoiceId(const QString& id) {
    if (options_.voiceId != id.toStdString()) {
        options_.voiceId = id.toStdString();
        Q_EMIT optionsChanged();
    }
}

void SpeechController::setRate(double rate) {
    if (std::isfinite(rate)) {
        options_.rate = std::clamp(rate, ai::SpeechOptions::kMinRate, 2.0);
        Q_EMIT optionsChanged();
    }
}

void SpeechController::setPitch(double pitch) {
    if (std::isfinite(pitch)) {
        options_.pitch = std::clamp(pitch, 0.5, 1.5);
        Q_EMIT optionsChanged();
    }
}

void SpeechController::setAddCaptions(bool on) {
    if (addCaptions_ != on) {
        addCaptions_ = on;
        Q_EMIT optionsChanged();
    }
}

void SpeechController::setReadTranslation(bool on) {
    if (readTranslation_ != on) {
        readTranslation_ = on;
        Q_EMIT optionsChanged();
    }
}

void SpeechController::setStatus(const QString& text, bool isError) {
    statusText_ = text;
    statusIsError_ = isError;
    Q_EMIT statusChanged();
}

void SpeechController::refreshVoices() {
    if (shutDown_) {
        return;
    }
    worker_.start([this, synthesizer = synthesizer_] {
        QMetaObject::invokeMethod(
            this,
            [this, found = synthesizer->voices()] {
                if (!found) {
                    setStatus(QString::fromStdString(found.error().message), true);
                    return;
                }
                voices_ = found.value();
                const auto known = [&](const ai::SpeechVoice& v) { return v.id == options_.voiceId; };
                if (std::none_of(voices_.begin(), voices_.end(), known)) {
                    options_.voiceId = voices_.empty() ? std::string() : voices_.front().id;
                    Q_EMIT optionsChanged();
                }
                Q_EMIT voicesChanged();
                if (voices_.empty()) {
                    setStatus(QStringLiteral("No voices are installed on this computer"), true);
                }
            },
            Qt::QueuedConnection);
    });
}

// ---- Preview ----------------------------------------------------------------------------------

void SpeechController::togglePreview(const QString& text) {
    const bool wasOn = previewing_;
    stopPreview();
    if (wasOn || shutDown_ || text.trimmed().isEmpty()) {
        return;
    }
    playbackController_.pause();
    previewing_ = true;
    setStatus({}, false);
    previewWorker_.start([this, request = previewRequest_, synthesizer = synthesizer_, options = options_,
                          lines = ai::splitIntoSentences(text.left(400).toStdString(), 0.0),
                          file = projectController_.appDataRoot() / "speech" / "preview.wav"] {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        QString error;
        if (const auto made = ai::renderNarration(*synthesizer, lines, options, file); !made) {
            error = QString::fromStdString(made.error().message);
        } else if (const auto playing = player_.play(file, made->durationSeconds); !playing) {
            error = QString::fromStdString(playing.error().message);
        }
        QMetaObject::invokeMethod(
            this,
            [this, request, error] {
                if (request != previewRequest_) {
                    return; // Stopped meanwhile; that `stop` follows on the worker
                }
                if (error.isEmpty()) {
                    previewTimer_.start();
                } else {
                    previewing_ = false;
                    setStatus(error, true);
                }
            },
            Qt::QueuedConnection);
    });
}

void SpeechController::stopPreview() {
    if (!previewing_ || shutDown_) {
        return;
    }
    ++previewRequest_;
    previewTimer_.stop();
    previewing_ = false;
    previewWorker_.start([this] { player_.stop(); });
    Q_EMIT statusChanged();
}

// ---- Narration --------------------------------------------------------------------------------

bool SpeechController::speakText(const QString& text) {
    const std::string body = text.trimmed().toStdString();
    if (body.empty()) {
        return false;
    }
    // Starts on a frame, so the captions match the sound exactly
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational fps = seq != nullptr ? seq->frameRate : core::kRate30;
    const double at =
        playbackController_.currentTime().rescaledTo(fps, core::RoundingMode::Nearest).toSecondsDouble();
    return narrate(ai::splitIntoSentences(body, at), text.simplified().left(32), addCaptions_);
}

bool SpeechController::speakCaptions() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }
    std::vector<ai::NarrationLine> lines;
    for (const core::TimedCaptionCue& cue : core::extractCaptionCuesFromSequence(*seq)) {
        const std::string& text = readTranslation_ ? cue.translation : cue.text;
        if (!text.empty()) {
            lines.push_back(ai::NarrationLine{text, cue.startTime.toSecondsDouble()});
        }
    }
    if (lines.empty()) {
        setStatus(readTranslation_ ? QStringLiteral("The captions have no translation yet")
                                   : QStringLiteral("There are no captions to read"),
                  true);
        return false;
    }
    return narrate(std::move(lines), QStringLiteral("Narration"), false);
}

bool SpeechController::narrate(std::vector<ai::NarrationLine> lines, const QString& name, bool withCaptions) {
    if (busy_ || shutDown_) {
        return false;
    }
    stopPreview();
    busy_ = true;
    progress_ = 0.0;
    setStatus(QStringLiteral("Reading the text aloud..."), false);
    const std::string stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")).toStdString();
    worker_.start([this, lines = std::move(lines), name, withCaptions, options = options_, synthesizer = synthesizer_,
                   epoch = projectEpoch_, stop = jobStop_.get_token(),
                   file = projectController_.appDataRoot() / "speech" / ("speech_" + stamp + ".wav")] {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        const auto onProgress = [this](double done) {
            QMetaObject::invokeMethod(
                this,
                [this, done] {
                    progress_ = done;
                    Q_EMIT statusChanged();
                },
                Qt::QueuedConnection);
        };
        const auto made = ai::renderNarration(*synthesizer, lines, options, file, onProgress, stop);
        QMetaObject::invokeMethod(
            this,
            [this, made, file, name, withCaptions, epoch, stop] {
                if (stop.stop_requested() || epoch != projectEpoch_) {
                    busy_ = false;
                    std::error_code ignored;
                    fs::remove(file, ignored); // Finished just before it was cancelled
                    setStatus(QStringLiteral("Cancelled"), false);
                } else if (!made) {
                    busy_ = false;
                    setStatus(QString::fromStdString(made.error().message), true);
                } else {
                    place(file, name, made.value(), withCaptions);
                }
            },
            Qt::QueuedConnection);
    });
    return true;
}

void SpeechController::place(const fs::path& file,
                             const QString& name,
                             const ai::Narration& narration,
                             bool withCaptions) {
    MediaBinModel::ImportRequest request;
    request.path = file;
    request.name = "Speech: " + name.toStdString();
    request.place = [this, sequenceId = projectController_.activeSequenceId(), narration, withCaptions,
                     style = captionController_.style(),
                     position = captionController_.position()](const core::MediaAsset& asset) {
        return std::make_unique<core::EditTracksCommand>(
            sequenceId, "Add Speech",
            [=, id = asset.id](core::Project& project) -> core::Result<void> {
                const core::MediaAsset& media = project.assets.at(id);
                const core::Rational fps = project.sequences.at(sequenceId).frameRate;
                core::Clip clip;
                clip.id = core::makeUniqueClipId(project, "clip_speech_");
                clip.name = media.name;
                clip.source = core::MediaClipSource{id};
                clip.timelineStart = core::RationalTime{std::llround(narration.startSeconds * fps.toDouble()), fps};
                clip.duration = std::max(core::RationalTime{1, fps},
                                         media.duration.rescaledTo(fps, core::RoundingMode::Floor));
                clip.sourceIn = core::RationalTime{0, fps};
                const core::TimeRange range = clip.timelineRange();
                const auto placed =
                    core::placeAudioClip(project, sequenceId, std::move(clip), core::kVoiceoverTrackName);
                if (!placed) return core::Err(placed.error().code, placed.error().message);
                if (!withCaptions) return core::Result<void>::ok();
                const auto cues = core::groupWords(core::absoluteWords(narration.cues), core::CaptionGrouping{});
                return core::placeCaptionCues(project, sequenceId, range, cues, style, position);
            });
    };
    QString done = QStringLiteral("Speech is on the voiceover track");
    if (narration.lateLines > 0) {
        done += QStringLiteral(". %1 captions are too short to be read in time").arg(narration.lateLines);
    } else if (narration.spedUpLines > 0) {
        done += QStringLiteral(". %1 captions were read faster to fit").arg(narration.spedUpLines);
    }
    request.done = [this, done](const QString& error) {
        busy_ = false;
        setStatus(error.isEmpty() ? done : error, !error.isEmpty());
    };
    mediaBinModel_.importFile(std::move(request));
}

void SpeechController::cancel() {
    if (busy_) {
        jobStop_.request_stop();
        jobStop_ = std::stop_source();
    }
}

} // namespace cutpro::app
