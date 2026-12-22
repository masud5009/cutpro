#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/audio_prefetch_worker.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/core/jobs/scrub_coalescer.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/proxy/media_source_resolver.h>
#include <cutpro/render/graph/render_types.h>

#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

namespace cutpro::app {

// Drives real-time A/V playback, `MasterAudioClock` synchronization, `ScrubCoalescer`
// background video decoding, `FrameCache` + `DecoderPool` management, `PreviewScale`
// (`Full` / `1/2` / `1/4` with automatic full-res sharpen on pause), and `MediaSourceResolver`
// proxy switching strictly off the UI thread.
class PlaybackController : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool isPlaying READ isPlaying NOTIFY playbackStateChanged)
    Q_PROPERTY(double playheadSeconds READ playheadSeconds NOTIFY playheadChanged)
    Q_PROPERTY(QString timecodeText READ timecodeText NOTIFY playheadChanged)
    Q_PROPERTY(int previewScaleIndex READ previewScaleIndex WRITE setPreviewScaleIndex NOTIFY previewScaleChanged)
    Q_PROPERTY(bool sharpenOnPause READ sharpenOnPause WRITE setSharpenOnPause NOTIFY previewScaleChanged)
    Q_PROPERTY(bool proxiesEnabled READ proxiesEnabled WRITE setProxiesEnabled NOTIFY proxiesEnabledChanged)
    Q_PROPERTY(double masterVolume READ masterVolume WRITE setMasterVolume NOTIFY audioControlsChanged)
    Q_PROPERTY(bool masterMuted READ masterMuted WRITE setMasterMuted NOTIFY audioControlsChanged)
    Q_PROPERTY(double sequenceAspectRatio READ sequenceAspectRatio NOTIFY sequenceAspectChanged)

public:
    PlaybackController(ProjectController& projectController,
                       MediaBinModel& mediaBinModel,
                       QObject* parent = nullptr);
    ~PlaybackController() override;

    [[nodiscard]] bool isPlaying() const noexcept { return clock_.isPlaying(); }
    [[nodiscard]] core::RationalTime currentTime() const noexcept { return clock_.currentTime(); }
    [[nodiscard]] double playheadSeconds() const noexcept;
    [[nodiscard]] QString timecodeText() const;

    [[nodiscard]] int previewScaleIndex() const noexcept {
        return static_cast<int>(previewScale_.load(std::memory_order_acquire));
    }
    void setPreviewScaleIndex(int index);

    [[nodiscard]] render::PreviewScale previewScale() const noexcept {
        return previewScale_.load(std::memory_order_acquire);
    }
    [[nodiscard]] render::PreviewScale effectivePreviewScale() const noexcept;

    [[nodiscard]] bool sharpenOnPause() const noexcept {
        return sharpenOnPause_.load(std::memory_order_acquire);
    }
    void setSharpenOnPause(bool enabled);

    [[nodiscard]] bool proxiesEnabled() const noexcept {
        return proxiesEnabled_.load(std::memory_order_acquire);
    }
    void setProxiesEnabled(bool enabled);

    [[nodiscard]] double masterVolume() const noexcept { return masterVolume_; }
    void setMasterVolume(double volume01);

    [[nodiscard]] bool masterMuted() const noexcept { return masterMuted_; }
    void setMasterMuted(bool muted);

    [[nodiscard]] double sequenceAspectRatio() const noexcept { return sequenceAspectRatio_; }

    [[nodiscard]] const audio::MasterAudioClock& masterClock() const noexcept { return clock_; }
    [[nodiscard]] std::size_t gpuTextureBudgetBytes() const noexcept { return gpuTextureBudgetBytes_; }
    [[nodiscard]] std::shared_ptr<const render::RenderFrameDescriptor> latestFrameDescriptor() const;

    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void togglePlayPause();
    Q_INVOKABLE void seekSeconds(double seconds);
    Q_INVOKABLE void seekToStart();
    Q_INVOKABLE void seekToEnd();
    Q_INVOKABLE void stepFrames(int deltaFrames);
    Q_INVOKABLE void requestFrameRefresh();

    void seekTime(const core::RationalTime& targetTime);
    void shutdown();

Q_SIGNALS:
    void playbackStateChanged(bool playing);
    void playheadChanged();
    void previewScaleChanged();
    void proxiesEnabledChanged();
    void audioControlsChanged();
    void sequenceAspectChanged();
    void frameReady();

private:
    void onPlaybackTick();
    void ensureAudioOutputStarted();
    void updateSequenceMetadataFromSnapshot();
    void videoDecodeWorkerLoop(std::stop_token stopToken);
    [[nodiscard]] static QString formatTimecodeSmpte(const core::RationalTime& time,
                                                     const core::Rational& fps);

    ProjectController& projectController_;
    MediaBinModel& mediaBinModel_;
    std::size_t gpuTextureBudgetBytes_ = 192ULL * 1024ULL * 1024ULL;

    audio::MasterAudioClock clock_{48000};
    audio::LockFreePcmRingBuffer audioRingBuffer_{48000 * 2}; // 2 seconds stereo float32 cushion
    media::MediaSourceResolver sourceResolver_;

    std::atomic<bool> proxiesEnabled_{true};
    std::atomic<render::PreviewScale> previewScale_{render::PreviewScale::Full};
    std::atomic<bool> sharpenOnPause_{true};

    std::unique_ptr<audio::AudioPrefetchWorker> audioPrefetchWorker_;
    std::unique_ptr<audio::AudioOutputDevice> audioDevice_;

    media::DecoderPool decoderPool_{8};
    media::FrameCache frameCache_;
    core::ScrubCoalescer scrubCoalescer_;

    mutable std::mutex latestFrameMutex_;
    std::shared_ptr<const render::RenderFrameDescriptor> latestFrameDesc_;

    double masterVolume_ = 1.0;
    bool masterMuted_ = false;
    double sequenceAspectRatio_ = 16.0 / 9.0;

    bool audioOpenAttempted_ = false;
    bool usingWallClockFallback_ = false;
    std::uint64_t lastObservedHwFrames_ = 0;
    std::chrono::steady_clock::time_point lastWallTick_{};
    double fractionalSampleCarry_ = 0.0;

    QTimer playbackTickTimer_;
    std::jthread videoWorker_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
