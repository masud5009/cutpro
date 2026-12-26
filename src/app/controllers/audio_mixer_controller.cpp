#include "controllers/audio_mixer_controller.h"

#include <cutpro/core/commands/audio_commands.h>

#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>

namespace cutpro::app {

namespace {

constexpr double kEqMinFreqHz = 20.0;
constexpr double kEqMaxFreqHz = 20000.0;
constexpr double kEqMaxAbsGainDb = 18.0;

[[nodiscard]] double freqToLogNormX(double freqHz) noexcept {
    const double f = std::clamp(freqHz, kEqMinFreqHz, kEqMaxFreqHz);
    return std::log(f / kEqMinFreqHz) / std::log(kEqMaxFreqHz / kEqMinFreqHz);
}

[[nodiscard]] double gainDbToNormY(double gainDb) noexcept {
    const double g = std::clamp(gainDb, -kEqMaxAbsGainDb, kEqMaxAbsGainDb);
    return 0.5 - (g / (2.0 * kEqMaxAbsGainDb));
}

[[nodiscard]] QVariantMap meterSnapToMap(const audio::BusMeterSnapshot& s) {
    QVariantMap m;
    m.insert(QStringLiteral("peakLeftDb"), static_cast<double>(s.peakLeftDb));
    m.insert(QStringLiteral("peakRightDb"), static_cast<double>(s.peakRightDb));
    m.insert(QStringLiteral("peakHoldDb"), static_cast<double>(s.peakHoldDb));
    m.insert(QStringLiteral("rmsLeftDb"), static_cast<double>(s.rmsLeftDb));
    m.insert(QStringLiteral("rmsRightDb"), static_cast<double>(s.rmsRightDb));
    m.insert(QStringLiteral("momentaryLufs"), static_cast<double>(s.momentaryLufs));
    m.insert(QStringLiteral("shortTermLufs"), static_cast<double>(s.shortTermLufs));
    m.insert(QStringLiteral("gainReductionDb"), static_cast<double>(s.gainReductionDb));
    m.insert(QStringLiteral("clipped"), s.clipped);
    return m;
}

} // namespace

AudioMixerController::AudioMixerController(ProjectController& projectController,
                                           PlaybackController& playbackController,
                                           QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController) {
    meterPollTimer_.setInterval(33); // ~30 Hz live meter refresh ONLY when panel is open
    connect(&meterPollTimer_, &QTimer::timeout, this, &AudioMixerController::refreshMetersNow);

    connect(&projectController_, &ProjectController::snapshotPublished, this, [this](quint64) {
        ++stateRevision_;
        Q_EMIT mixerChanged();
    });
    connect(&projectController_, &ProjectController::activeSequenceChanged, this, [this]() {
        selectedBusId_ = masterBusIdString();
        ++stateRevision_;
        Q_EMIT mixerChanged();
        refreshMetersNow();
    });
    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        selectedBusId_ = masterBusIdString();
        ++stateRevision_;
        Q_EMIT mixerChanged();
        refreshMetersNow();
    });
}

AudioMixerController::~AudioMixerController() {
    shutdown();
}

void AudioMixerController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    meterPollTimer_.stop();
}

void AudioMixerController::setPanelVisible(bool visible) {
    if (panelVisible_ == visible) {
        return;
    }
    panelVisible_ = visible;
    if (panelVisible_) {
        refreshMetersNow();
        meterPollTimer_.start();
    } else {
        meterPollTimer_.stop();
    }
    Q_EMIT panelVisibleChanged();
}

AudioMixerController::ResolvedBus AudioMixerController::resolveBus(const QString& busId) const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }
    if (busId.isEmpty() || busId == masterBusIdString()) {
        return ResolvedBus{seq, nullptr, &seq->masterBus, true};
    }
    const core::TrackId tid{busId.toStdString()};
    for (const core::Track& tr : seq->tracks) {
        if (tr.id == tid && tr.type != core::TrackType::Caption) {
            return ResolvedBus{seq, &tr, &tr.channelStrip, false};
        }
    }
    return ResolvedBus{seq, nullptr, &seq->masterBus, true};
}

AudioMixerController::ResolvedBus AudioMixerController::resolveSelectedBus() const {
    return resolveBus(selectedBusId_);
}

bool AudioMixerController::commitBusMutation(
    const QString& busId,
    const std::string& mergeKey,
    const std::string& description,
    const std::function<bool(core::AudioChannelStrip&,
                             std::optional<bool>& trackMutedOut,
                             std::optional<bool>& trackSoloOut,
                             bool isMaster)>& mutator) {
    const ResolvedBus rb = resolveBus(busId);
    if (rb.sequence == nullptr || rb.strip == nullptr) {
        return false;
    }
    if (!rb.isMaster && rb.track != nullptr && rb.track->locked) {
        return false;
    }

    core::AudioChannelStrip updated = *rb.strip;
    core::ensureFiveBandEq(updated);
    std::optional<bool> trackMutedOut;
    std::optional<bool> trackSoloOut;

    if (!mutator(updated, trackMutedOut, trackSoloOut, rb.isMaster)) {
        return false;
    }

    const bool stripUnchanged = (updated == *rb.strip);
    const bool muteUnchanged =
        !trackMutedOut.has_value() || (rb.track != nullptr && *trackMutedOut == rb.track->muted);
    const bool soloUnchanged =
        !trackSoloOut.has_value() || (rb.track != nullptr && *trackSoloOut == rb.track->solo);
    if (stripUnchanged && muteUnchanged && soloUnchanged) {
        return false;
    }

    std::optional<core::TrackId> optTid;
    if (!rb.isMaster && rb.track != nullptr) {
        optTid = rb.track->id;
    }

    return projectController_.executeCommand(std::make_unique<core::SetAudioChannelStripCommand>(
        projectController_.activeSequenceId(),
        std::move(optTid),
        std::move(updated),
        mergeKey,
        description,
        trackMutedOut,
        trackSoloOut));
}

QVariantList AudioMixerController::strips() const {
    QVariantList out;
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return out;
    }
    const QString curSel = selectedBusId();
    const core::RationalTime now = playbackController_.currentTime();

    for (const core::Track& tr : seq->tracks) {
        if (tr.type != core::TrackType::Audio) {
            continue;
        }
        const QString tid = QString::fromStdString(tr.id.value());
        QVariantMap m;
        m.insert(QStringLiteral("busId"), tid);
        m.insert(QStringLiteral("name"), QString::fromStdString(tr.name));
        m.insert(QStringLiteral("isMaster"), false);
        m.insert(QStringLiteral("locked"), tr.locked);
        m.insert(QStringLiteral("muted"), tr.muted || tr.channelStrip.muted);
        m.insert(QStringLiteral("solo"), tr.solo);
        m.insert(QStringLiteral("gainDb"), static_cast<double>(tr.channelStrip.gainDb.evaluate(now)));
        m.insert(QStringLiteral("pan"), static_cast<double>(tr.channelStrip.pan.evaluate(now)));
        m.insert(QStringLiteral("hasDsp"), core::hasActiveChannelStripDsp(tr.channelStrip) ||
                                             tr.channelStrip.ducking.enabled);
        m.insert(QStringLiteral("selected"), tid == curSel);
        out.push_back(std::move(m));
    }

    // Master Bus entry at the far right of the console
    QVariantMap masterMap;
    masterMap.insert(QStringLiteral("busId"), masterBusIdString());
    masterMap.insert(QStringLiteral("name"), QStringLiteral("MASTER"));
    masterMap.insert(QStringLiteral("isMaster"), true);
    masterMap.insert(QStringLiteral("locked"), false);
    masterMap.insert(QStringLiteral("muted"), seq->masterBus.muted);
    masterMap.insert(QStringLiteral("solo"), false);
    masterMap.insert(QStringLiteral("gainDb"),
                     static_cast<double>(seq->masterBus.gainDb.evaluate(now)));
    masterMap.insert(QStringLiteral("pan"), static_cast<double>(seq->masterBus.pan.evaluate(now)));
    masterMap.insert(QStringLiteral("hasDsp"), core::hasActiveChannelStripDsp(seq->masterBus));
    masterMap.insert(QStringLiteral("selected"), curSel == masterBusIdString());
    out.push_back(std::move(masterMap));

    return out;
}

QVariantList AudioMixerController::presets() const {
    QVariantList out;
    for (const auto& spec : core::AudioChannelStripPresetCatalog::builtInPresets()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec.displayName));
        m.insert(QStringLiteral("description"), QString::fromStdString(spec.description));
        out.push_back(std::move(m));
    }
    return out;
}

QString AudioMixerController::selectedBusId() const {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.isMaster || rb.track == nullptr) {
        return masterBusIdString();
    }
    return QString::fromStdString(rb.track->id.value());
}

void AudioMixerController::selectBus(const QString& busId) {
    const ResolvedBus rb = resolveBus(busId);
    const QString normalized = (rb.isMaster || rb.track == nullptr)
                                   ? masterBusIdString()
                                   : QString::fromStdString(rb.track->id.value());
    if (selectedBusId_ == normalized) {
        return;
    }
    selectedBusId_ = normalized;
    ++stateRevision_;
    Q_EMIT mixerChanged();
    Q_EMIT metersChanged();
}

bool AudioMixerController::isMasterSelected() const {
    return resolveSelectedBus().isMaster;
}

QString AudioMixerController::selectedBusName() const {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.isMaster || rb.track == nullptr) {
        return QStringLiteral("Master Bus");
    }
    return QString::fromStdString(rb.track->name);
}

bool AudioMixerController::selectedBusLocked() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (!rb.isMaster && rb.track != nullptr) ? rb.track->locked : false;
}

double AudioMixerController::busGainDb() const {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.strip == nullptr) return 0.0;
    return static_cast<double>(rb.strip->gainDb.evaluate(playbackController_.currentTime()));
}

void AudioMixerController::setBusGainDb(double db) {
    (void)setStripGainDb(selectedBusId(), db);
}

double AudioMixerController::busPan() const {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.strip == nullptr) return 0.0;
    return static_cast<double>(rb.strip->pan.evaluate(playbackController_.currentTime()));
}

void AudioMixerController::setBusPan(double pan) {
    (void)setStripPan(selectedBusId(), pan);
}

bool AudioMixerController::busMuted() const {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.strip == nullptr) return false;
    if (rb.isMaster || rb.track == nullptr) return rb.strip->muted;
    return rb.track->muted || rb.strip->muted;
}

void AudioMixerController::setBusMuted(bool muted) {
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Toggle Bus Mute",
        [muted](core::AudioChannelStrip& s, auto& tMuted, auto&, bool isMaster) {
            if (isMaster) {
                s.muted = muted;
            } else {
                s.muted = false;
                tMuted = muted;
            }
            return true;
        });
}

bool AudioMixerController::busSolo() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (!rb.isMaster && rb.track != nullptr) ? rb.track->solo : false;
}

void AudioMixerController::setBusSolo(bool solo) {
    if (isMasterSelected()) return;
    (void)commitBusMutation(selectedBusId(),
                            {},
                            "Toggle Track Solo",
                            [solo](core::AudioChannelStrip&, auto&, auto& tSolo, bool isMaster) {
                                if (isMaster) return false;
                                tSolo = solo;
                                return true;
                            });
}

bool AudioMixerController::eqEnabled() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? rb.strip->eqEnabled : true;
}

void AudioMixerController::setEqEnabled(bool enabled) {
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Toggle Parametric EQ",
        [enabled](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqEnabled = enabled;
            return true;
        });
}

void AudioMixerController::setSelectedEqBandIndex(int index) {
    const int clamped = std::clamp(index, 0, 4);
    if (selectedEqBandIndex_ == clamped) {
        return;
    }
    selectedEqBandIndex_ = clamped;
    ++stateRevision_;
    Q_EMIT mixerChanged();
}

QVariantList AudioMixerController::eqBands() const {
    QVariantList out;
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);

    for (std::size_t i = 0; i < copy.eqBands.size(); ++i) {
        const core::ParametricEqBand& b = copy.eqBands[i];
        QVariantMap m;
        m.insert(QStringLiteral("index"), static_cast<int>(i));
        m.insert(QStringLiteral("enabled"), b.enabled);
        m.insert(QStringLiteral("type"), static_cast<int>(b.type));
        m.insert(QStringLiteral("freqHz"), static_cast<double>(b.frequencyHz));
        m.insert(QStringLiteral("gainDb"), static_cast<double>(b.gainDb));
        m.insert(QStringLiteral("q"), static_cast<double>(b.q));
        m.insert(QStringLiteral("normX"), freqToLogNormX(b.frequencyHz));
        m.insert(QStringLiteral("normY"), gainDbToNormY(b.gainDb));
        m.insert(QStringLiteral("selected"), static_cast<int>(i) == selectedEqBandIndex_);
        out.push_back(std::move(m));
    }
    return out;
}

QVariantList AudioMixerController::eqCurveSamples() const {
    QVariantList out;
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);
    const double sr =
        (rb.sequence != nullptr && rb.sequence->sampleRate > 0) ? rb.sequence->sampleRate : 48000.0;

    const std::vector<float> samples =
        core::sampleEqResponseCurveDb(copy, 96U, sr, kEqMinFreqHz, kEqMaxFreqHz);
    out.reserve(static_cast<qsizetype>(samples.size()));
    for (float db : samples) {
        out.push_back(static_cast<double>(db));
    }
    return out;
}

bool AudioMixerController::bandEnabled() const {
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);
    return copy.eqBands[static_cast<std::size_t>(selectedEqBandIndex_)].enabled;
}

void AudioMixerController::setBandEnabled(bool enabled) {
    const int idx = selectedEqBandIndex_;
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Toggle EQ Band",
        [idx, enabled](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqBands[static_cast<std::size_t>(idx)].enabled = enabled;
            return true;
        });
}

int AudioMixerController::bandType() const {
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);
    return static_cast<int>(copy.eqBands[static_cast<std::size_t>(selectedEqBandIndex_)].type);
}

void AudioMixerController::setBandType(int typeCode) {
    const int idx = selectedEqBandIndex_;
    const auto t = static_cast<core::EqFilterType>(std::clamp(typeCode, 0, 4));
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Change EQ Band Filter Type",
        [idx, t](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqBands[static_cast<std::size_t>(idx)].type = t;
            s.eqBands[static_cast<std::size_t>(idx)].enabled = true;
            return true;
        });
}

double AudioMixerController::bandFreqHz() const {
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);
    return static_cast<double>(
        copy.eqBands[static_cast<std::size_t>(selectedEqBandIndex_)].frequencyHz);
}

void AudioMixerController::setBandFreqHz(double freqHz) {
    const int idx = selectedEqBandIndex_;
    const float f = std::clamp(static_cast<float>(freqHz), 20.0f, 20000.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.eq.freq." + std::to_string(dragEpoch_),
        "Adjust EQ Frequency",
        [idx, f](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqBands[static_cast<std::size_t>(idx)].frequencyHz = f;
            return true;
        });
}

double AudioMixerController::bandGainDb() const {
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);
    return static_cast<double>(
        copy.eqBands[static_cast<std::size_t>(selectedEqBandIndex_)].gainDb);
}

void AudioMixerController::setBandGainDb(double gainDb) {
    const int idx = selectedEqBandIndex_;
    const float g = std::clamp(static_cast<float>(gainDb), -18.0f, 18.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.eq.gain." + std::to_string(dragEpoch_),
        "Adjust EQ Gain",
        [idx, g](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqBands[static_cast<std::size_t>(idx)].gainDb = g;
            s.eqBands[static_cast<std::size_t>(idx)].enabled = true;
            return true;
        });
}

double AudioMixerController::bandQ() const {
    const ResolvedBus rb = resolveSelectedBus();
    core::AudioChannelStrip copy = (rb.strip != nullptr) ? *rb.strip : core::AudioChannelStrip{};
    core::ensureFiveBandEq(copy);
    return static_cast<double>(copy.eqBands[static_cast<std::size_t>(selectedEqBandIndex_)].q);
}

void AudioMixerController::setBandQ(double qFactor) {
    const int idx = selectedEqBandIndex_;
    const float q = std::clamp(static_cast<float>(qFactor), 0.15f, 18.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.eq.q." + std::to_string(dragEpoch_),
        "Adjust EQ Q",
        [idx, q](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqBands[static_cast<std::size_t>(idx)].q = q;
            return true;
        });
}

bool AudioMixerController::setEqBandFreqGain(int bandIndex, double freqHz, double gainDb) {
    if (bandIndex < 0 || bandIndex >= 5) {
        return false;
    }
    selectedEqBandIndex_ = bandIndex;
    const float f = std::clamp(static_cast<float>(freqHz), 20.0f, 20000.0f);
    const float g = std::clamp(static_cast<float>(gainDb), -18.0f, 18.0f);
    return commitBusMutation(
        selectedBusId(),
        "mixer.eq.node." + std::to_string(bandIndex) + "." + std::to_string(dragEpoch_),
        "Drag EQ Band",
        [bandIndex, f, g](core::AudioChannelStrip& s, auto&, auto&, bool) {
            auto& b = s.eqBands[static_cast<std::size_t>(bandIndex)];
            b.enabled = true;
            b.frequencyHz = f;
            if (b.type != core::EqFilterType::HighPass &&
                b.type != core::EqFilterType::LowPass) {
                b.gainDb = g;
            }
            return true;
        });
}

bool AudioMixerController::setEqBandParams(int bandIndex,
                                           bool enabled,
                                           int typeCode,
                                           double freqHz,
                                           double gainDb,
                                           double qFactor) {
    if (bandIndex < 0 || bandIndex >= 5) {
        return false;
    }
    selectedEqBandIndex_ = bandIndex;
    const auto t = static_cast<core::EqFilterType>(std::clamp(typeCode, 0, 4));
    const float f = std::clamp(static_cast<float>(freqHz), 20.0f, 20000.0f);
    const float g = std::clamp(static_cast<float>(gainDb), -24.0f, 24.0f);
    const float q = std::clamp(static_cast<float>(qFactor), 0.15f, 18.0f);

    return commitBusMutation(
        selectedBusId(),
        "mixer.eq.params." + std::to_string(dragEpoch_),
        "Edit EQ Band",
        [bandIndex, enabled, t, f, g, q](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.eqBands[static_cast<std::size_t>(bandIndex)] =
                core::ParametricEqBand{enabled, t, f, g, q};
            return true;
        });
}

bool AudioMixerController::compEnabled() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? rb.strip->compressor.enabled : false;
}

void AudioMixerController::setCompEnabled(bool enabled) {
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Toggle Compressor",
        [enabled](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.enabled = enabled;
            return true;
        });
}

double AudioMixerController::compThresholdDb() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->compressor.thresholdDb) : -18.0;
}

void AudioMixerController::setCompThresholdDb(double db) {
    const float v = std::clamp(static_cast<float>(db), -60.0f, 0.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.comp.thresh." + std::to_string(dragEpoch_),
        "Adjust Compressor Threshold",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.enabled = true;
            s.compressor.thresholdDb = v;
            return true;
        });
}

double AudioMixerController::compRatio() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->compressor.ratio) : 4.0;
}

void AudioMixerController::setCompRatio(double ratio) {
    const float v = std::clamp(static_cast<float>(ratio), 1.0f, 20.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.comp.ratio." + std::to_string(dragEpoch_),
        "Adjust Compressor Ratio",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.enabled = true;
            s.compressor.ratio = v;
            return true;
        });
}

double AudioMixerController::compAttackMs() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->compressor.attackMs) : 10.0;
}

void AudioMixerController::setCompAttackMs(double ms) {
    const float v = std::clamp(static_cast<float>(ms), 0.2f, 250.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.comp.attack." + std::to_string(dragEpoch_),
        "Adjust Compressor Attack",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.attackMs = v;
            return true;
        });
}

double AudioMixerController::compReleaseMs() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->compressor.releaseMs) : 100.0;
}

void AudioMixerController::setCompReleaseMs(double ms) {
    const float v = std::clamp(static_cast<float>(ms), 10.0f, 1500.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.comp.release." + std::to_string(dragEpoch_),
        "Adjust Compressor Release",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.releaseMs = v;
            return true;
        });
}

double AudioMixerController::compKneeDb() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->compressor.kneeDb) : 3.0;
}

void AudioMixerController::setCompKneeDb(double db) {
    const float v = std::clamp(static_cast<float>(db), 0.0f, 18.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.comp.knee." + std::to_string(dragEpoch_),
        "Adjust Compressor Knee",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.kneeDb = v;
            return true;
        });
}

double AudioMixerController::compMakeupDb() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->compressor.makeupGainDb) : 0.0;
}

void AudioMixerController::setCompMakeupDb(double db) {
    const float v = std::clamp(static_cast<float>(db), -12.0f, 24.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.comp.makeup." + std::to_string(dragEpoch_),
        "Adjust Compressor Makeup Gain",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.compressor.makeupGainDb = v;
            return true;
        });
}

bool AudioMixerController::limiterEnabled() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? rb.strip->limiter.enabled : false;
}

void AudioMixerController::setLimiterEnabled(bool enabled) {
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Toggle Brickwall Limiter",
        [enabled](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.limiter.enabled = enabled;
            return true;
        });
}

double AudioMixerController::limiterCeilingDb() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->limiter.ceilingDb) : -1.0;
}

void AudioMixerController::setLimiterCeilingDb(double db) {
    const float v = std::clamp(static_cast<float>(db), -24.0f, 0.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.lim.ceil." + std::to_string(dragEpoch_),
        "Adjust Limiter Ceiling",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.limiter.enabled = true;
            s.limiter.ceilingDb = v;
            return true;
        });
}

double AudioMixerController::limiterReleaseMs() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->limiter.releaseMs) : 50.0;
}

void AudioMixerController::setLimiterReleaseMs(double ms) {
    const float v = std::clamp(static_cast<float>(ms), 5.0f, 500.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.lim.rel." + std::to_string(dragEpoch_),
        "Adjust Limiter Release",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.limiter.releaseMs = v;
            return true;
        });
}

int AudioMixerController::denoiseMode() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<int>(rb.strip->denoise.mode) : 0;
}

void AudioMixerController::setDenoiseMode(int modeCode) {
    const auto m = static_cast<core::NoiseReductionMode>(std::clamp(modeCode, 0, 2));
    (void)commitBusMutation(
        selectedBusId(),
        {},
        "Set Noise Reduction Mode",
        [m](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.denoise.mode = m;
            return true;
        });
}

double AudioMixerController::denoiseStrength() const {
    const ResolvedBus rb = resolveSelectedBus();
    return (rb.strip != nullptr) ? static_cast<double>(rb.strip->denoise.strength) : 0.5;
}

void AudioMixerController::setDenoiseStrength(double strength01) {
    const float v = std::clamp(static_cast<float>(strength01), 0.0f, 1.0f);
    (void)commitBusMutation(
        selectedBusId(),
        "mixer.denoise.str." + std::to_string(dragEpoch_),
        "Adjust Noise Reduction Strength",
        [v](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.denoise.strength = v;
            return true;
        });
}

QString AudioMixerController::denoiseModelPath() const {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.strip == nullptr || rb.strip->denoise.modelPath.empty()) {
        return {};
    }
    const std::u8string u8 = rb.strip->denoise.modelPath.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

QString AudioMixerController::denoiseModelFileName() const {
    const QString full = denoiseModelPath();
    return full.isEmpty() ? QStringLiteral("Built-in Spectral Noise Reduction")
                          : QFileInfo(full).fileName();
}

bool AudioMixerController::setDenoiseModelFile(const QString& filePath) {
    const QString trimmed = filePath.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    const QByteArray u8 = trimmed.toUtf8();
    const std::filesystem::path p(
        std::u8string_view(reinterpret_cast<const char8_t*>(u8.constData()),
                           static_cast<std::size_t>(u8.size())));
    return commitBusMutation(
        selectedBusId(),
        {},
        "Set AI Denoise Model",
        [p](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.denoise.modelPath = p;
            s.denoise.mode = core::NoiseReductionMode::AiOnnx;
            return true;
        });
}

bool AudioMixerController::setDenoiseModelFileUrl(const QUrl& fileUrl) {
    return setDenoiseModelFile(fileUrl.isLocalFile() ? fileUrl.toLocalFile()
                                                     : fileUrl.toString());
}

void AudioMixerController::clearDenoiseModelFile() {
    (void)commitBusMutation(selectedBusId(),
                            {},
                            "Clear AI Denoise Model",
                            [](core::AudioChannelStrip& s, auto&, auto&, bool) {
                                s.denoise.modelPath.clear();
                                return true;
                            });
}

core::DuckingSettings AudioMixerController::ducking() const {
    const ResolvedBus rb = resolveSelectedBus();
    return rb.strip != nullptr && !rb.isMaster ? rb.strip->ducking : core::DuckingSettings{};
}

void AudioMixerController::editDucking(const char* mergeField,
                                       const std::function<void(core::DuckingSettings&)>& edit) {
    (void)commitBusMutation(
        selectedBusId(),
        mergeField != nullptr ? "mixer.duck." + std::string(mergeField) + "." + std::to_string(dragEpoch_)
                              : std::string(),
        "Edit Audio Ducking",
        [&edit](core::AudioChannelStrip& s, auto&, auto&, bool isMaster) {
            if (isMaster) {
                return false;
            }
            edit(s.ducking);
            return true;
        });
}

void AudioMixerController::setDuckEnabled(bool enabled) {
    editDucking(nullptr, [enabled](core::DuckingSettings& d) { d.enabled = enabled; });
}

void AudioMixerController::setDuckAmountDb(double db) {
    const auto v = static_cast<float>(std::clamp(db, 0.0, 36.0));
    editDucking("amount", [v](core::DuckingSettings& d) { d.amountDb = v; });
}

void AudioMixerController::setDuckThresholdDb(double db) {
    const auto v = static_cast<float>(std::clamp(db, -60.0, -6.0));
    editDucking("threshold", [v](core::DuckingSettings& d) { d.thresholdDb = v; });
}

void AudioMixerController::setDuckAttackMs(double ms) {
    const auto v = static_cast<float>(std::clamp(ms, 5.0, 1000.0));
    editDucking("attack", [v](core::DuckingSettings& d) { d.attackMs = v; });
}

void AudioMixerController::setDuckReleaseMs(double ms) {
    const auto v = static_cast<float>(std::clamp(ms, 20.0, 4000.0));
    editDucking("release", [v](core::DuckingSettings& d) { d.releaseMs = v; });
}

QVariantList AudioMixerController::duckKeyTracks() const {
    QVariantList out{QVariantMap{{QStringLiteral("id"), QString()},
                                 {QStringLiteral("name"), QStringLiteral("All other tracks")}}};
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.sequence == nullptr || rb.track == nullptr) {
        return out;
    }
    for (const core::Track& t : rb.sequence->tracks) {
        if (t.type != core::TrackType::Caption && t.id != rb.track->id && !t.channelStrip.ducking.enabled) {
            out.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(t.id.value())},
                                      {QStringLiteral("name"), QString::fromStdString(t.name)}});
        }
    }
    return out;
}

int AudioMixerController::duckKeyIndex() const {
    const QString key = QString::fromStdString(ducking().keyTrackId.value());
    const QVariantList tracks = duckKeyTracks();
    for (qsizetype i = 0; i < tracks.size(); ++i) {
        if (tracks[i].toMap().value(QStringLiteral("id")).toString() == key) {
            return static_cast<int>(i);
        }
    }
    return -1; // The chosen track is gone or ducked itself
}

void AudioMixerController::setDuckKeyIndex(int index) {
    const QVariantList tracks = duckKeyTracks();
    if (index < 0 || index >= tracks.size()) {
        return;
    }
    const core::TrackId key{tracks[index].toMap().value(QStringLiteral("id")).toString().toStdString()};
    editDucking(nullptr, [&key](core::DuckingSettings& d) { d.keyTrackId = key; });
}

bool AudioMixerController::setStripGainDb(const QString& busId, double db) {
    const float clamped = std::clamp(static_cast<float>(db), -60.0f, 12.0f);
    return commitBusMutation(
        busId,
        "mixer.fader." + busId.toStdString() + "." + std::to_string(dragEpoch_),
        "Adjust Channel Fader",
        [clamped](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.gainDb.clearKeyframes();
            s.gainDb.setStaticValue(clamped);
            return true;
        });
}

bool AudioMixerController::setStripPan(const QString& busId, double pan) {
    const float clamped = std::clamp(static_cast<float>(pan), -1.0f, 1.0f);
    return commitBusMutation(
        busId,
        "mixer.pan." + busId.toStdString() + "." + std::to_string(dragEpoch_),
        "Adjust Channel Pan",
        [clamped](core::AudioChannelStrip& s, auto&, auto&, bool) {
            s.pan.clearKeyframes();
            s.pan.setStaticValue(clamped);
            return true;
        });
}

bool AudioMixerController::toggleStripMute(const QString& busId) {
    const ResolvedBus rb = resolveBus(busId);
    if (rb.strip == nullptr) return false;
    const bool nextMuted = rb.isMaster ? !rb.strip->muted
                                       : !(rb.track != nullptr && (rb.track->muted || rb.strip->muted));
    return commitBusMutation(
        busId,
        {},
        "Toggle Channel Mute",
        [nextMuted](core::AudioChannelStrip& s, auto& tMuted, auto&, bool isMaster) {
            if (isMaster) {
                s.muted = nextMuted;
            } else {
                s.muted = false;
                tMuted = nextMuted;
            }
            return true;
        });
}

bool AudioMixerController::toggleStripSolo(const QString& busId) {
    const ResolvedBus rb = resolveBus(busId);
    if (rb.isMaster || rb.track == nullptr) return false;
    const bool nextSolo = !rb.track->solo;
    return commitBusMutation(
        busId,
        {},
        "Toggle Track Solo",
        [nextSolo](core::AudioChannelStrip&, auto&, auto& tSolo, bool isMaster) {
            if (isMaster) return false;
            tSolo = nextSolo;
            return true;
        });
}

bool AudioMixerController::applyPreset(const QString& presetId) {
    const ResolvedBus rb = resolveSelectedBus();
    if (rb.strip == nullptr) return false;
    const auto built =
        core::AudioChannelStripPresetCatalog::buildPreset(presetId.toStdString(), rb.strip);
    if (!built.has_value()) {
        return false;
    }
    return commitBusMutation(
        selectedBusId(),
        {},
        "Apply Audio Strip Preset",
        [presetStrip = *built, isReset = presetId == QLatin1String("reset")](
            core::AudioChannelStrip& s, auto&, auto&, bool) {
            const core::DuckingSettings ducking = isReset ? core::DuckingSettings{} : s.ducking;
            s = presetStrip;
            s.ducking = ducking; // Tone presets say nothing about ducking
            return true;
        });
}

bool AudioMixerController::resetSelectedBus() {
    return applyPreset(QStringLiteral("reset"));
}

void AudioMixerController::beginStripDrag() {
    ++dragEpoch_;
}

void AudioMixerController::endStripDrag() {
    ++dragEpoch_;
}

void AudioMixerController::refreshMetersNow() {
    cachedMasterMeter_ = playbackController_.readMasterMeter();
    ++meterRevision_;
    Q_EMIT metersChanged();
}

void AudioMixerController::resetClipIndicators() {
    playbackController_.resetAudioClipIndicators();
    refreshMetersNow();
}

QVariantMap AudioMixerController::meterForBus(const QString& busId) const {
    if (busId.isEmpty() || busId == masterBusIdString()) {
        return meterSnapToMap(playbackController_.readMasterMeter());
    }
    return meterSnapToMap(playbackController_.readTrackMeter(busId.toStdString()));
}

double AudioMixerController::selectedGainReductionDb() const noexcept {
    if (selectedBusId_.isEmpty() || selectedBusId_ == masterBusIdString()) {
        return static_cast<double>(cachedMasterMeter_.gainReductionDb);
    }
    return static_cast<double>(
        playbackController_.readTrackMeter(selectedBusId_.toStdString()).gainReductionDb);
}

} // namespace cutpro::app
