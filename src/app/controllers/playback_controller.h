#pragma once

#include "controllers/project_controller.h"
#include "viewmodels/media_bin_model.h"

#include <cutpro/ai/removal/object_removal_cache.h>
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

    // The source monitor shares the player with the timeline: one of the two sides plays at a time,
    // and the other one keeps its place. `playheadSeconds` always belongs to the timeline.
    Q_PROPERTY(bool sourceOpen READ sourceOpen NOTIFY viewChanged)
    Q_PROPERTY(bool sourceActive READ sourceActive WRITE setSourceActive NOTIFY viewChanged)
    Q_PROPERTY(bool sideBySide READ sideBySide WRITE setSideBySide NOTIFY viewChanged)
    Q_PROPERTY(double sourceAspectRatio READ sourceAspectRatio NOTIFY viewChanged)
    Q_PROPERTY(double sourceSeconds READ sourceSeconds NOTIFY sourceTimeChanged)
    // Of the side that plays
    Q_PROPERTY(QString viewTimecodeText READ viewTimecodeText NOTIFY viewTimeChanged)
    Q_PROPERTY(double viewDurationSeconds READ viewDurationSeconds NOTIFY viewTimeChanged)
    Q_PROPERTY(double viewFps READ viewFps NOTIFY viewTimeChanged)
    // 1 is normal, 2 to 8 faster, below 0 backwards
    Q_PROPERTY(int playbackRate READ playbackRate NOTIFY playbackRateChanged)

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

    // Side-by-side Reference | Matched Clip comparison before applying Match Color
    Q_PROPERTY(bool isColorMatchMonitorActive READ isColorMatchMonitorActive NOTIFY colorMatchMonitorChanged)
    Q_PROPERTY(QString colorMatchLeftLabel READ colorMatchLeftLabel NOTIFY colorMatchMonitorChanged)
    Q_PROPERTY(QString colorMatchRightLabel READ colorMatchRightLabel NOTIFY colorMatchMonitorChanged)

public:
    PlaybackController(ProjectController& projectController,
                       MediaBinModel& mediaBinModel,
                       QObject* parent = nullptr);
    ~PlaybackController() override;

    [[nodiscard]] bool isPlaying() const noexcept { return clock_.isPlaying(); }
    // The place on the timeline, also while the source monitor plays
    [[nodiscard]] core::RationalTime currentTime() const noexcept;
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
    [[nodiscard]] int qualityChoice() const noexcept {
        return autoQuality_ ? (fastPreview_.load() ? 4 : 0) : previewScaleIndex() + 1;
    }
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

    // Shows this sequence, made by `core::makeSourceMonitor`, in the source monitor
    void openSource(std::shared_ptr<const core::SequenceSnapshot> source, const core::RationalTime& at);
    // The same file with other details, such as a finished proxy. Keeps the place.
    void updateSource(std::shared_ptr<const core::SequenceSnapshot> source);
    void closeSource();
    [[nodiscard]] bool sourceOpen() const noexcept { return source_ != nullptr; }
    [[nodiscard]] bool sourceActive() const noexcept { return sourceActive_; }
    void setSourceActive(bool active);
    [[nodiscard]] bool sideBySide() const noexcept { return sideBySide_.load(std::memory_order_acquire); }
    void setSideBySide(bool on);
    [[nodiscard]] double sourceAspectRatio() const noexcept;
    [[nodiscard]] core::RationalTime sourceTime() const noexcept;
    [[nodiscard]] double sourceSeconds() const noexcept { return sourceTime().toSecondsDouble(); }
    void seekSource(const core::RationalTime& time);
    [[nodiscard]] QString viewTimecodeText() const;
    [[nodiscard]] double viewDurationSeconds() const;
    [[nodiscard]] double viewFps() const;

    static constexpr int kFastest = 8;
    [[nodiscard]] int playbackRate() const noexcept { return clock_.rate(); }

    // How much the pictures in memory may take from now on
    void setMemoryLimits(std::size_t frameCacheBytes, std::size_t gpuTextureBytes);
    // Closes files that nothing has read for this long
    void closeUnusedFiles(std::chrono::milliseconds unusedFor);
    [[nodiscard]] std::size_t cachedFrameCount() const { return frameCache_.frameCount(); }
    // Dashboard worker only. The displayed frame has separate shared ownership.
    [[nodiscard]] std::size_t cachedFrameBytes() const { return frameCache_.usedBytes(); }
    [[nodiscard]] std::size_t frameCacheLimit() const { return frameCache_.maxBytes(); }
    void clearCachedFrames() { frameCache_.clear(); }
    void invalidateAssetFrames(const core::AssetId& assetId);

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
    void setObjectRemovalCache(std::shared_ptr<ai::ObjectRemovalCache> cache);
    void setBypassObjectRemoval(bool bypass);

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

    struct ColorMatchMonitor {
        std::shared_ptr<const core::SequenceSnapshot> reference;
        core::RationalTime referenceTime{0, core::kRate30};
        std::string referenceLabel;
        std::shared_ptr<const core::SequenceSnapshot> preview;
        std::vector<core::TimeRange> targetRanges;
        core::RationalTime fallbackPreviewTime{0, core::kRate30};
        std::string previewLabel;
    };
    void setColorMatchMonitor(std::optional<ColorMatchMonitor> monitor);
    void clearColorMatchMonitor();
    [[nodiscard]] bool isColorMatchMonitorActive() const;
    [[nodiscard]] QString colorMatchLeftLabel() const;
    [[nodiscard]] QString colorMatchRightLabel() const;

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
    // The J, K and L keys: 1 plays forwards, -1 backwards, and the same again doubles the speed. 0 stops.
    Q_INVOKABLE void shuttle(int direction);
    Q_INVOKABLE void seekSeconds(double seconds);
    // Seeks to the nearest exact frame boundary of the active sequence's frame rate (clamped >= 0).
    Q_INVOKABLE void seekToNearestFrameSeconds(double seconds);
    // Seeks whichever view is currently active (timeline or source monitor) on a frame boundary.
    Q_INVOKABLE void seekViewSeconds(double seconds);
    Q_INVOKABLE void seekToStart();
    Q_INVOKABLE void seekToEnd();
    Q_INVOKABLE void stepFrames(int deltaFrames);
    Q_INVOKABLE void requestFrameRefresh();

    // Plays from `startTime` on the timeline for `durationSeconds`, then pauses and returns to the
    // playhead and play state from before the preview. A user transport action cancels it first;
    // calling it again while active keeps the original saved position and restarts the range.
    void previewAnimationRange(const core::RationalTime& startTime, double durationSeconds);
    void cancelAnimationPreview(bool restoreState = true);
    [[nodiscard]] bool isAnimationPreviewActive() const noexcept {
        return animationPreviewActive_;
    }

    // Goes to a place on the timeline, and shows the timeline if the source was shown
    void seekTime(const core::RationalTime& targetTime);
    // The same, but the source monitor stays in front
    void movePlayhead(const core::RationalTime& time);
    void shutdown();

Q_SIGNALS:
    void playbackStateChanged(bool playing);
    void playheadChanged();
    void previewScaleChanged();
    void proxiesEnabledChanged();
    void audioControlsChanged();
    void sequenceAspectChanged();
    void trimMonitorChanged();
    void colorMatchMonitorChanged();
    void viewChanged();
    void viewTimeChanged();
    void sourceTimeChanged();
    void playbackRateChanged();
    void frameReady();
    void memoryLimitsChanged();

private:
    void onPlaybackTick();
    void startPlaying(int rate);
    void pauseInternal();
    void finishAnimationPreview();
    void setRate(int rate);
    // What the clock runs on: the source or the timeline
    [[nodiscard]] std::shared_ptr<const core::SequenceSnapshot> activeSequence() const;
    // The first sample at or behind a time. The start of a frame can lie between two samples.
    [[nodiscard]] std::int64_t sampleIn(const core::RationalTime& time) const noexcept;
    [[nodiscard]] core::RationalTime lastPosition(const core::SequenceSnapshot& of) const;
    void seekActive(const core::RationalTime& time);
    void timeChanged();
    void submitFrame();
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
    std::atomic<bool> fastPreview_{false};
    core::AdaptiveQuality adaptiveQuality_;
    std::atomic<int> adaptiveLevel_{0};

    std::unique_ptr<audio::AudioPrefetchWorker> audioPrefetchWorker_;
    std::unique_ptr<audio::AudioOutputDevice> audioDevice_;

    media::DecoderPool decoderPool_{core::MulticamGroup::kMaxAngles + 1U};
    media::FrameCache frameCache_;
    std::unordered_map<core::AssetId, core::InputColorProfile> assetInputProfiles_;
    std::unordered_map<std::string, std::pair<core::AssetId, core::ClipInputColorSettings>> clipInputColors_;
    core::ScrubCoalescer scrubCoalescer_;

    mutable std::mutex latestFrameMutex_;
    std::shared_ptr<const render::RenderFrameDescriptor> latestFrameDesc_;
    std::shared_ptr<const render::DualRenderFrameDescriptor> latestDualFrameDesc_;

    mutable std::mutex trimMonitorMutex_;
    std::optional<core::TrimMonitorState> trimMonitorState_;

    mutable std::mutex multicamMonitorMutex_;
    std::optional<MulticamMonitor> multicamMonitor_;

    mutable std::mutex colorMatchMonitorMutex_;
    std::optional<ColorMatchMonitor> colorMatchMonitor_;
    // A frame can take longer than one tick, and a new request would drop the one in work
    std::atomic<bool> frameInWork_{false};
    bool frameWaiting_ = false;           // A tick came while a frame was in work
    std::int64_t lastPlayedFrame_ = -1;

    std::mutex renderedMutex_;
    std::shared_ptr<const RenderedSpans> rendered_;

    mutable std::mutex matteCacheMutex_;
    std::shared_ptr<ai::AlphaMatteCache> alphaMatteCache_;

    mutable std::mutex objectRemovalCacheMutex_;
    std::shared_ptr<ai::ObjectRemovalCache> objectRemovalCache_;
    std::atomic<bool> bypassObjectRemoval_{false};

    double masterVolume_ = 1.0;
    bool masterMuted_ = false;
    double sequenceAspectRatio_ = 16.0 / 9.0;

    mutable std::mutex sourceMutex_; // The UI thread writes, the decode worker reads
    std::shared_ptr<const core::SequenceSnapshot> source_;
    bool sourceActive_ = false;
    std::atomic<bool> sideBySide_{false};
    std::atomic<std::int64_t> parkedSample_{0};    // Where the side is that does not play
    std::atomic<std::uint64_t> refreshSerial_{0};  // Goes up when a picture must be made anew

    bool audioOpenAttempted_ = false;
    bool usingWallClockFallback_ = false;
    std::uint64_t lastObservedHwFrames_ = 0;
    std::chrono::steady_clock::time_point lastWallTick_{};
    double fractionalSampleCarry_ = 0.0;

    QTimer playbackTickTimer_;
    QTimer animationPreviewTimer_;
    bool animationPreviewActive_ = false;
    bool animationPreviewSavedPlaying_ = false;
    core::RationalTime animationPreviewSavedTime_{};
    std::jthread videoWorker_;
    bool shutDown_ = false;
};

} // namespace cutpro::app
