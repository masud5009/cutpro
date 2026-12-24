#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/audio_prefetch_worker.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/core/jobs/adaptive_quality.h>
#include <cutpro/core/jobs/preview_load.h>
#include <cutpro/core/jobs/scrub_coalescer.h>
#include <cutpro/core/model/multicam.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/trim_tools.h>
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
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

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
    // Draws coarser while frames are being lost. `previewScaleIndex` stays the finest that is used.
    Q_PROPERTY(bool autoQuality READ autoQuality WRITE setAutoQuality NOTIFY previewScaleChanged)
    // The menu over the picture: 0 = automatic, then full, half and quarter
    Q_PROPERTY(int qualityChoice READ qualityChoice WRITE setQualityChoice NOTIFY previewScaleChanged)
    Q_PROPERTY(int playingScaleIndex READ playingScaleIndex NOTIFY previewScaleChanged)
    Q_PROPERTY(bool sharpenOnPause READ sharpenOnPause WRITE setSharpenOnPause NOTIFY previewScaleChanged)
    Q_PROPERTY(bool proxiesEnabled READ proxiesEnabled WRITE setProxiesEnabled NOTIFY proxiesEnabledChanged)
    Q_PROPERTY(double masterVolume READ masterVolume WRITE setMasterVolume NOTIFY audioControlsChanged)
    Q_PROPERTY(bool masterMuted READ masterMuted WRITE setMasterMuted NOTIFY audioControlsChanged)
    Q_PROPERTY(double sequenceAspectRatio READ sequenceAspectRatio NOTIFY sequenceAspectChanged)

    // Dual-Up (`OUT | IN`) Trim Monitor HUD properties (active during Ripple/Roll/Slip/Slide drags)
    Q_PROPERTY(bool isTrimMonitorActive READ isTrimMonitorActive NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimToolBadge READ trimToolBadge NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimLeftLabel READ trimLeftLabel NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimRightLabel READ trimRightLabel NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimLeftClipName READ trimLeftClipName NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimRightClipName READ trimRightClipName NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimDeltaText READ trimDeltaText NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimLeftHandleText READ trimLeftHandleText NOTIFY trimMonitorChanged)
    Q_PROPERTY(QString trimRightHandleText READ trimRightHandleText NOTIFY trimMonitorChanged)
    Q_PROPERTY(bool trimLeftAtLimit READ trimLeftAtLimit NOTIFY trimMonitorChanged)
    Q_PROPERTY(bool trimRightAtLimit READ trimRightAtLimit NOTIFY trimMonitorChanged)
    Q_PROPERTY(bool trimSyncLockClamped READ trimSyncLockClamped NOTIFY trimMonitorChanged)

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

    [[nodiscard]] bool autoQuality() const noexcept { return autoQuality_; }
    void setAutoQuality(bool enabled);
    [[nodiscard]] int qualityChoice() const noexcept { return autoQuality_ ? 0 : previewScaleIndex() + 1; }
    void setQualityChoice(int choice);
    // What playback uses now: 0 full, 1 half, 2 quarter
    [[nodiscard]] int playingScaleIndex() const noexcept;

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
    [[nodiscard]] audio::BusMeterSnapshot readMasterMeter() const noexcept;
    [[nodiscard]] audio::BusMeterSnapshot readTrackMeter(std::string_view trackId) const noexcept;
    void resetAudioClipIndicators() noexcept;
    [[nodiscard]] std::size_t gpuTextureBudgetBytes() const noexcept { return gpuTextureBudgetBytes_; }
    [[nodiscard]] std::shared_ptr<const render::RenderFrameDescriptor> latestFrameDescriptor() const;
    [[nodiscard]] std::shared_ptr<const render::DualRenderFrameDescriptor>
    latestDualFrameDescriptor() const;

    // How much the pictures in memory may take from now on
    void setMemoryLimits(std::size_t frameCacheBytes, std::size_t gpuTextureBytes);
    // Closes files that nothing has read for this long
    void closeUnusedFiles(std::chrono::milliseconds unusedFor);

    // Finished renderings that take the place of the clips while the timeline plays. They only count
    // for the version of the timeline that they were checked against.
    struct RenderedSpan {
        core::FrameSpan span;
        std::string id;
        std::filesystem::path file;
    };
    struct RenderedSpans {
        std::uint64_t version = 0;
        std::vector<RenderedSpan> spans;
    };
    void setRenderedSpans(RenderedSpans rendered);
    // Closes their files, so that they can be deleted
    void releaseRenderedFiles();

    void setAlphaMatteCache(std::shared_ptr<ai::AlphaMatteCache> cache);

    // Activates or clears Dual-Up (`OUT | IN`) Trim Monitor mode off-thread on the shared QRhi.
    void setTrimMonitorState(const core::TrimMonitorState& state);
    void clearTrimMonitorState();
    [[nodiscard]] std::optional<core::TrimMonitorState> currentTrimMonitorState() const;

    // All cameras of a group side by side, on the clock that they share
    struct MulticamMonitor {
        std::shared_ptr<const core::SequenceSnapshot> grid;
        core::MulticamGroup group;
    };
    // Shows the cameras left of the program picture. Empty: only the program.
    void setMulticamMonitor(std::optional<MulticamMonitor> monitor);

    [[nodiscard]] bool isTrimMonitorActive() const;
    [[nodiscard]] QString trimToolBadge() const;
    [[nodiscard]] QString trimLeftLabel() const;
    [[nodiscard]] QString trimRightLabel() const;
    [[nodiscard]] QString trimLeftClipName() const;
    [[nodiscard]] QString trimRightClipName() const;
    [[nodiscard]] QString trimDeltaText() const;
    [[nodiscard]] QString trimLeftHandleText() const;
    [[nodiscard]] QString trimRightHandleText() const;
    [[nodiscard]] bool trimLeftAtLimit() const;
    [[nodiscard]] bool trimRightAtLimit() const;
    [[nodiscard]] bool trimSyncLockClamped() const;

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
    void trimMonitorChanged();
    void frameReady();
    void memoryLimitsChanged();

private:
    void onPlaybackTick();
    void requestPlaybackFrame();
    [[nodiscard]] std::shared_ptr<const render::RenderFrameDescriptor> renderedFrame(
        const core::SequenceSnapshot& sequence, const core::ScrubRequest& request, render::PreviewScale scale);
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
    bool autoQuality_ = true;
    core::AdaptiveQuality adaptiveQuality_;
    std::atomic<int> adaptiveLevel_{0};

    std::unique_ptr<audio::AudioPrefetchWorker> audioPrefetchWorker_;
    std::unique_ptr<audio::AudioOutputDevice> audioDevice_;

    media::DecoderPool decoderPool_{core::MulticamGroup::kMaxAngles + 1U};
    media::FrameCache frameCache_;
    core::ScrubCoalescer scrubCoalescer_;

    mutable std::mutex latestFrameMutex_;
    std::shared_ptr<const render::RenderFrameDescriptor> latestFrameDesc_;
    std::shared_ptr<const render::DualRenderFrameDescriptor> latestDualFrameDesc_;

    mutable std::mutex trimMonitorMutex_;
    std::optional<core::TrimMonitorState> trimMonitorState_;

    mutable std::mutex multicamMonitorMutex_;
    std::optional<MulticamMonitor> multicamMonitor_;
    // A frame can take longer than one tick, and a new request would drop the one in work
    std::atomic<bool> frameInWork_{false};
    bool frameWaiting_ = false;           // A tick came while a frame was in work
    std::int64_t lastPlayedFrame_ = -1;

    std::mutex renderedMutex_;
    std::shared_ptr<const RenderedSpans> rendered_;

    mutable std::mutex matteCacheMutex_;
    std::shared_ptr<ai::AlphaMatteCache> alphaMatteCache_;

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
