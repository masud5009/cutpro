#pragma once

#include "controllers/playback_controller.h"
#include "controllers/project_controller.h"

#include <cutpro/core/math/audio_dsp_math.h>
#include <cutpro/core/model/audio_model.h>

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>

namespace cutpro::app {

// Studio Pro Audio Mixer & Real-Time DSP Rack controller (`cutpro_app_logic`).
// - Exposes per-track `AudioChannelStrip`s + Master Bus (`"__master__"`)
// - Polls lock-free Peak / RMS / ITU-R BS.1770-4 LUFS / Gain-Reduction meters at ~30 Hz
//   ONLY while `panelVisible == true` (`0%` idle UI timer overhead when closed!)
// - Submits undoable `SetAudioChannelStripCommand` mutations with `mergeKey` drag coalescing.
class AudioMixerController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool panelVisible READ panelVisible WRITE setPanelVisible NOTIFY panelVisibleChanged)
    Q_PROPERTY(quint64 stateRevision READ stateRevision NOTIFY mixerChanged)
    Q_PROPERTY(quint64 meterRevision READ meterRevision NOTIFY metersChanged)

    Q_PROPERTY(QVariantList strips READ strips NOTIFY mixerChanged)
    Q_PROPERTY(QVariantList presets READ presets CONSTANT)

    Q_PROPERTY(QString selectedBusId READ selectedBusId WRITE selectBus NOTIFY mixerChanged)
    Q_PROPERTY(bool isMasterSelected READ isMasterSelected NOTIFY mixerChanged)
    Q_PROPERTY(QString selectedBusName READ selectedBusName NOTIFY mixerChanged)
    Q_PROPERTY(bool selectedBusLocked READ selectedBusLocked NOTIFY mixerChanged)

    // Selected bus channel fader / pan / mute / solo
    Q_PROPERTY(double busGainDb READ busGainDb WRITE setBusGainDb NOTIFY mixerChanged)
    Q_PROPERTY(double busPan READ busPan WRITE setBusPan NOTIFY mixerChanged)
    Q_PROPERTY(bool busMuted READ busMuted WRITE setBusMuted NOTIFY mixerChanged)
    Q_PROPERTY(bool busSolo READ busSolo WRITE setBusSolo NOTIFY mixerChanged)

    // Selected bus 5-band Parametric EQ
    Q_PROPERTY(bool eqEnabled READ eqEnabled WRITE setEqEnabled NOTIFY mixerChanged)
    Q_PROPERTY(int selectedEqBandIndex READ selectedEqBandIndex WRITE setSelectedEqBandIndex NOTIFY mixerChanged)
    Q_PROPERTY(QVariantList eqBands READ eqBands NOTIFY mixerChanged)
    Q_PROPERTY(QVariantList eqCurveSamples READ eqCurveSamples NOTIFY mixerChanged)
    Q_PROPERTY(bool bandEnabled READ bandEnabled WRITE setBandEnabled NOTIFY mixerChanged)
    Q_PROPERTY(int bandType READ bandType WRITE setBandType NOTIFY mixerChanged)
    Q_PROPERTY(double bandFreqHz READ bandFreqHz WRITE setBandFreqHz NOTIFY mixerChanged)
    Q_PROPERTY(double bandGainDb READ bandGainDb WRITE setBandGainDb NOTIFY mixerChanged)
    Q_PROPERTY(double bandQ READ bandQ WRITE setBandQ NOTIFY mixerChanged)

    // Selected bus Compressor & Brickwall Limiter
    Q_PROPERTY(bool compEnabled READ compEnabled WRITE setCompEnabled NOTIFY mixerChanged)
    Q_PROPERTY(double compThresholdDb READ compThresholdDb WRITE setCompThresholdDb NOTIFY mixerChanged)
    Q_PROPERTY(double compRatio READ compRatio WRITE setCompRatio NOTIFY mixerChanged)
    Q_PROPERTY(double compAttackMs READ compAttackMs WRITE setCompAttackMs NOTIFY mixerChanged)
    Q_PROPERTY(double compReleaseMs READ compReleaseMs WRITE setCompReleaseMs NOTIFY mixerChanged)
    Q_PROPERTY(double compKneeDb READ compKneeDb WRITE setCompKneeDb NOTIFY mixerChanged)
    Q_PROPERTY(double compMakeupDb READ compMakeupDb WRITE setCompMakeupDb NOTIFY mixerChanged)

    Q_PROPERTY(bool limiterEnabled READ limiterEnabled WRITE setLimiterEnabled NOTIFY mixerChanged)
    Q_PROPERTY(double limiterCeilingDb READ limiterCeilingDb WRITE setLimiterCeilingDb NOTIFY mixerChanged)
    Q_PROPERTY(double limiterReleaseMs READ limiterReleaseMs WRITE setLimiterReleaseMs NOTIFY mixerChanged)

    // Selected bus Noise Reduction
    Q_PROPERTY(int denoiseMode READ denoiseMode WRITE setDenoiseMode NOTIFY mixerChanged)
    Q_PROPERTY(double denoiseStrength READ denoiseStrength WRITE setDenoiseStrength NOTIFY mixerChanged)
    Q_PROPERTY(QString denoiseModelPath READ denoiseModelPath NOTIFY mixerChanged)
    Q_PROPERTY(QString denoiseModelFileName READ denoiseModelFileName NOTIFY mixerChanged)

    // Ducking of the selected track under other tracks. Not available on the master bus
    Q_PROPERTY(bool duckEnabled READ duckEnabled WRITE setDuckEnabled NOTIFY mixerChanged)
    Q_PROPERTY(double duckAmountDb READ duckAmountDb WRITE setDuckAmountDb NOTIFY mixerChanged)
    Q_PROPERTY(double duckThresholdDb READ duckThresholdDb WRITE setDuckThresholdDb NOTIFY mixerChanged)
    Q_PROPERTY(double duckAttackMs READ duckAttackMs WRITE setDuckAttackMs NOTIFY mixerChanged)
    Q_PROPERTY(double duckReleaseMs READ duckReleaseMs WRITE setDuckReleaseMs NOTIFY mixerChanged)
    // `{id, name}` of every track that can trigger it; the first entry, with an empty id, means all
    Q_PROPERTY(QVariantList duckKeyTracks READ duckKeyTracks NOTIFY mixerChanged)
    Q_PROPERTY(int duckKeyIndex READ duckKeyIndex WRITE setDuckKeyIndex NOTIFY mixerChanged)

    // Live Master & Selected-Bus Meter readouts
    Q_PROPERTY(double masterPeakLeftDb READ masterPeakLeftDb NOTIFY metersChanged)
    Q_PROPERTY(double masterPeakRightDb READ masterPeakRightDb NOTIFY metersChanged)
    Q_PROPERTY(double masterPeakHoldDb READ masterPeakHoldDb NOTIFY metersChanged)
    Q_PROPERTY(double masterRmsLeftDb READ masterRmsLeftDb NOTIFY metersChanged)
    Q_PROPERTY(double masterRmsRightDb READ masterRmsRightDb NOTIFY metersChanged)
    Q_PROPERTY(double masterMomentaryLufs READ masterMomentaryLufs NOTIFY metersChanged)
    Q_PROPERTY(double masterShortTermLufs READ masterShortTermLufs NOTIFY metersChanged)
    Q_PROPERTY(double masterGainReductionDb READ masterGainReductionDb NOTIFY metersChanged)
    Q_PROPERTY(bool masterClipped READ masterClipped NOTIFY metersChanged)
    Q_PROPERTY(double selectedGainReductionDb READ selectedGainReductionDb NOTIFY metersChanged)

public:
    static inline QString masterBusIdString() { return QStringLiteral("__master__"); }

    AudioMixerController(ProjectController& projectController,
                         PlaybackController& playbackController,
                         QObject* parent = nullptr);
    ~AudioMixerController() override;

    void shutdown();

    [[nodiscard]] bool panelVisible() const noexcept { return panelVisible_; }
    void setPanelVisible(bool visible);
    Q_INVOKABLE void togglePanel() { setPanelVisible(!panelVisible_); }

    [[nodiscard]] quint64 stateRevision() const noexcept { return stateRevision_; }
    [[nodiscard]] quint64 meterRevision() const noexcept { return meterRevision_; }

    [[nodiscard]] QVariantList strips() const;
    [[nodiscard]] QVariantList presets() const;

    [[nodiscard]] QString selectedBusId() const;
    void selectBus(const QString& busId);
    [[nodiscard]] bool isMasterSelected() const;
    [[nodiscard]] QString selectedBusName() const;
    [[nodiscard]] bool selectedBusLocked() const;

    [[nodiscard]] double busGainDb() const;
    void setBusGainDb(double db);
    [[nodiscard]] double busPan() const;
    void setBusPan(double pan);
    [[nodiscard]] bool busMuted() const;
    void setBusMuted(bool muted);
    [[nodiscard]] bool busSolo() const;
    void setBusSolo(bool solo);

    [[nodiscard]] bool eqEnabled() const;
    void setEqEnabled(bool enabled);
    [[nodiscard]] int selectedEqBandIndex() const noexcept { return selectedEqBandIndex_; }
    void setSelectedEqBandIndex(int index);
    [[nodiscard]] QVariantList eqBands() const;
    [[nodiscard]] QVariantList eqCurveSamples() const;

    [[nodiscard]] bool bandEnabled() const;
    void setBandEnabled(bool enabled);
    [[nodiscard]] int bandType() const;
    void setBandType(int typeCode);
    [[nodiscard]] double bandFreqHz() const;
    void setBandFreqHz(double freqHz);
    [[nodiscard]] double bandGainDb() const;
    void setBandGainDb(double gainDb);
    [[nodiscard]] double bandQ() const;
    void setBandQ(double qFactor);

    Q_INVOKABLE bool setEqBandFreqGain(int bandIndex, double freqHz, double gainDb);
    Q_INVOKABLE bool setEqBandParams(int bandIndex,
                                     bool enabled,
                                     int typeCode,
                                     double freqHz,
                                     double gainDb,
                                     double qFactor);

    [[nodiscard]] bool compEnabled() const;
    void setCompEnabled(bool enabled);
    [[nodiscard]] double compThresholdDb() const;
    void setCompThresholdDb(double db);
    [[nodiscard]] double compRatio() const;
    void setCompRatio(double ratio);
    [[nodiscard]] double compAttackMs() const;
    void setCompAttackMs(double ms);
    [[nodiscard]] double compReleaseMs() const;
    void setCompReleaseMs(double ms);
    [[nodiscard]] double compKneeDb() const;
    void setCompKneeDb(double db);
    [[nodiscard]] double compMakeupDb() const;
    void setCompMakeupDb(double db);

    [[nodiscard]] bool limiterEnabled() const;
    void setLimiterEnabled(bool enabled);
    [[nodiscard]] double limiterCeilingDb() const;
    void setLimiterCeilingDb(double db);
    [[nodiscard]] double limiterReleaseMs() const;
    void setLimiterReleaseMs(double ms);

    [[nodiscard]] int denoiseMode() const;
    void setDenoiseMode(int modeCode);
    [[nodiscard]] double denoiseStrength() const;
    void setDenoiseStrength(double strength01);
    [[nodiscard]] QString denoiseModelPath() const;
    [[nodiscard]] QString denoiseModelFileName() const;
    Q_INVOKABLE bool setDenoiseModelFile(const QString& filePath);
    Q_INVOKABLE bool setDenoiseModelFileUrl(const QUrl& fileUrl);
    Q_INVOKABLE void clearDenoiseModelFile();

    [[nodiscard]] bool duckEnabled() const { return ducking().enabled; }
    void setDuckEnabled(bool enabled);
    [[nodiscard]] double duckAmountDb() const { return ducking().amountDb; }
    void setDuckAmountDb(double db);
    [[nodiscard]] double duckThresholdDb() const { return ducking().thresholdDb; }
    void setDuckThresholdDb(double db);
    [[nodiscard]] double duckAttackMs() const { return ducking().attackMs; }
    void setDuckAttackMs(double ms);
    [[nodiscard]] double duckReleaseMs() const { return ducking().releaseMs; }
    void setDuckReleaseMs(double ms);
    [[nodiscard]] QVariantList duckKeyTracks() const;
    [[nodiscard]] int duckKeyIndex() const;
    void setDuckKeyIndex(int index);

    // Quick per-strip fader/mute/solo actions from vertical channel strip faders
    Q_INVOKABLE bool setStripGainDb(const QString& busId, double db);
    Q_INVOKABLE bool setStripPan(const QString& busId, double pan);
    Q_INVOKABLE bool toggleStripMute(const QString& busId);
    Q_INVOKABLE bool toggleStripSolo(const QString& busId);

    Q_INVOKABLE bool applyPreset(const QString& presetId);
    Q_INVOKABLE bool resetSelectedBus();

    Q_INVOKABLE void beginStripDrag();
    Q_INVOKABLE void endStripDrag();

    // Live meter accessors
    Q_INVOKABLE void refreshMetersNow();
    Q_INVOKABLE void resetClipIndicators();
    Q_INVOKABLE QVariantMap meterForBus(const QString& busId) const;

    [[nodiscard]] double masterPeakLeftDb() const noexcept { return cachedMasterMeter_.peakLeftDb; }
    [[nodiscard]] double masterPeakRightDb() const noexcept { return cachedMasterMeter_.peakRightDb; }
    [[nodiscard]] double masterPeakHoldDb() const noexcept { return cachedMasterMeter_.peakHoldDb; }
    [[nodiscard]] double masterRmsLeftDb() const noexcept { return cachedMasterMeter_.rmsLeftDb; }
    [[nodiscard]] double masterRmsRightDb() const noexcept { return cachedMasterMeter_.rmsRightDb; }
    [[nodiscard]] double masterMomentaryLufs() const noexcept { return cachedMasterMeter_.momentaryLufs; }
    [[nodiscard]] double masterShortTermLufs() const noexcept { return cachedMasterMeter_.shortTermLufs; }
    [[nodiscard]] double masterGainReductionDb() const noexcept { return cachedMasterMeter_.gainReductionDb; }
    [[nodiscard]] bool masterClipped() const noexcept { return cachedMasterMeter_.clipped; }
    [[nodiscard]] double selectedGainReductionDb() const noexcept;

Q_SIGNALS:
    void panelVisibleChanged();
    void mixerChanged();
    void metersChanged();

private:
    struct ResolvedBus {
        const core::Sequence* sequence = nullptr;
        const core::Track* track = nullptr; // nullptr when Master bus
        const core::AudioChannelStrip* strip = nullptr;
        bool isMaster = false;
    };

    [[nodiscard]] ResolvedBus resolveBus(const QString& busId) const;
    [[nodiscard]] ResolvedBus resolveSelectedBus() const;
    bool commitBusMutation(const QString& busId,
                           const std::string& mergeKey,
                           const std::string& description,
                           const std::function<bool(core::AudioChannelStrip&,
                                                    std::optional<bool>& trackMutedOut,
                                                    std::optional<bool>& trackSoloOut,
                                                    bool isMaster)>& mutator);

    [[nodiscard]] core::DuckingSettings ducking() const;
    void editDucking(const char* mergeField, const std::function<void(core::DuckingSettings&)>& edit);

    ProjectController& projectController_;
    PlaybackController& playbackController_;

    bool panelVisible_ = false;
    QString selectedBusId_{masterBusIdString()};
    int selectedEqBandIndex_ = 2; // Default to Mid-Presence band
    std::uint64_t dragEpoch_ = 1;
    quint64 stateRevision_ = 1;
    quint64 meterRevision_ = 1;

    audio::BusMeterSnapshot cachedMasterMeter_{};
    QTimer meterPollTimer_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
