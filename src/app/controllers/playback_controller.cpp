#include "controllers/playback_controller.h"

#include <cutpro/core/model/clip.h>
#include <cutpro/core/timeline/multicam_ops.h>
#include <cutpro/core/timeline/preview_detail.h>
#include <cutpro/render/graph/render_graph_compiler.h>

#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace cutpro::app {

PlaybackController::PlaybackController(ProjectController& projectController,
                                       MediaBinModel& mediaBinModel,
                                       QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      gpuTextureBudgetBytes_(
          projectController.memoryBudgetManager().currentBudgets().gpuTexturePoolMaxBytes),
      sourceResolver_(mediaBinModel.proxyDiskCache()),
      frameCache_(projectController.memoryBudgetManager().currentBudgets().frameCacheMaxBytes) {
    audio::AudioPrefetchOptions prefetchOpts;
    prefetchOpts.targetCushionFrames = 16000;
    prefetchOpts.mixChunkFrames = 1024;

    audioPrefetchWorker_ = std::make_unique<audio::AudioPrefetchWorker>(
        projectController_.snapshotPublisher(),
        clock_,
        audioRingBuffer_,
        prefetchOpts,
        [this](const core::MediaAsset& asset) {
            const auto resolved = sourceResolver_.resolve(
                asset,
                media::ResolveMode::Preview,
                proxiesEnabled_.load(std::memory_order_acquire));
            return resolved.path;
        });

    audioDevice_ = std::make_unique<audio::AudioOutputDevice>(clock_, audioRingBuffer_);

    playbackTickTimer_.setInterval(16); // ~60 Hz UI transport & video frame sync poll
    connect(&playbackTickTimer_, &QTimer::timeout, this, &PlaybackController::onPlaybackTick);

    connect(this,
            &PlaybackController::playbackStateChanged,
            &mediaBinModel_,
            &MediaBinModel::setPlaybackActive);

    connect(&projectController_, &ProjectController::snapshotPublished, this, [this](quint64) {
        updateSequenceMetadataFromSnapshot();
        if (audioPrefetchWorker_) {
            audioPrefetchWorker_->notifyWake();
        }
        requestFrameRefresh();
    });

    connect(&projectController_, &ProjectController::activeSequenceChanged, this, [this]() {
        pause();
        clearTrimMonitorState();
        seekTime(core::RationalTime::fromSamples(0, 48000));
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        pause();
        clearTrimMonitorState();
        frameCache_.clear();
        decoderPool_.clear();
        {
            std::lock_guard<std::mutex> lock(matteCacheMutex_);
            if (alphaMatteCache_) {
                alphaMatteCache_->clearMemory();
            }
        }
        seekTime(core::RationalTime::fromSamples(0, 48000));
    });

    connect(this, &PlaybackController::frameReady, this, [this] {
        if (frameWaiting_ && clock_.isPlaying()) {
            requestPlaybackFrame();
        }
    });

    updateSequenceMetadataFromSnapshot();
    videoWorker_ = std::jthread([this](std::stop_token st) { videoDecodeWorkerLoop(std::move(st)); });
    requestFrameRefresh();
}

PlaybackController::~PlaybackController() {
    shutdown();
}

void PlaybackController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;

    playbackTickTimer_.stop();
    clock_.pause();

    // Stop WASAPI callback FIRST before tearing down prefetch worker or ring buffer
    if (audioDevice_) {
        audioDevice_->stop();
        audioDevice_->close();
        audioDevice_.reset();
    }

    audioPrefetchWorker_.reset();

    if (videoWorker_.joinable()) {
        videoWorker_.request_stop();
        scrubCoalescer_.cancelAll();
        videoWorker_.join();
    }

    decoderPool_.clear();
}

double PlaybackController::playheadSeconds() const noexcept {
    return std::max(0.0, clock_.currentTime().toSecondsDouble());
}

audio::BusMeterSnapshot PlaybackController::readMasterMeter() const noexcept {
    if (audioPrefetchWorker_) {
        return audioPrefetchWorker_->readMasterMeter();
    }
    return {};
}

audio::BusMeterSnapshot PlaybackController::readTrackMeter(std::string_view trackId) const noexcept {
    if (audioPrefetchWorker_) {
        return audioPrefetchWorker_->readTrackMeter(trackId);
    }
    return {};
}

void PlaybackController::resetAudioClipIndicators() noexcept {
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->resetClipAndHoldIndicators();
    }
}

QString PlaybackController::timecodeText() const {
    core::Rational fps = core::kRate30;
    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        fps = snap->frameRate();
    }
    return formatTimecodeSmpte(clock_.currentTime(), fps);
}

render::PreviewScale PlaybackController::effectivePreviewScale() const noexcept {
    const auto selected = previewScale_.load(std::memory_order_acquire);
    if (!clock_.isPlaying() && sharpenOnPause_.load(std::memory_order_acquire)) {
        return render::PreviewScale::Full;
    }
    return std::max(selected, static_cast<render::PreviewScale>(adaptiveLevel_.load(std::memory_order_acquire)));
}

int PlaybackController::playingScaleIndex() const noexcept {
    return std::max(previewScaleIndex(), adaptiveLevel_.load(std::memory_order_acquire));
}

void PlaybackController::setQualityChoice(int choice) {
    choice = std::clamp(choice, 0, 3);
    setPreviewScaleIndex(std::max(0, choice - 1));
    setAutoQuality(choice == 0);
}

void PlaybackController::setMemoryLimits(std::size_t frameCacheBytes, std::size_t gpuTextureBytes) {
    if (frameCache_.maxBytes() != frameCacheBytes) {
        frameCache_.setMaxBytes(frameCacheBytes);
    }
    if (gpuTextureBudgetBytes_ != gpuTextureBytes) {
        gpuTextureBudgetBytes_ = gpuTextureBytes;
        Q_EMIT memoryLimitsChanged();
    }
}

void PlaybackController::closeUnusedFiles(std::chrono::milliseconds unusedFor) {
    decoderPool_.closeUnusedFor(unusedFor);
}

void PlaybackController::setRenderedSpans(RenderedSpans rendered) {
    auto next = std::make_shared<const RenderedSpans>(std::move(rendered));
    const std::scoped_lock lock(renderedMutex_);
    rendered_ = std::move(next);
}

void PlaybackController::releaseRenderedFiles() {
    {
        const std::scoped_lock lock(renderedMutex_);
        rendered_.reset();
    }
    decoderPool_.clear();
}

std::shared_ptr<const render::RenderFrameDescriptor> PlaybackController::renderedFrame(
    const core::SequenceSnapshot& sequence, const core::ScrubRequest& request, render::PreviewScale scale) {
    std::shared_ptr<const RenderedSpans> rendered;
    {
        const std::scoped_lock lock(renderedMutex_);
        rendered = rendered_;
    }
    if (rendered == nullptr || rendered->version != sequence.version()) {
        return nullptr;
    }
    const core::Rational fps = sequence.frameRate();
    const std::int64_t frame = request.targetTime.toFrameIndex(fps, core::RoundingMode::Floor);
    const auto it = std::find_if(rendered->spans.begin(), rendered->spans.end(), [&](const RenderedSpan& r) {
        return frame >= r.span.first && frame < r.span.end();
    });
    if (it == rendered->spans.end()) {
        return nullptr;
    }
    // Aims at the middle of the frame, so rounded time stamps do not lead to the one before
    const core::RationalTime at{2 * (frame - it->span.first) + 1, core::Rational{fps.num * 2, fps.den}};
    auto picture = decoderPool_.decodeCachedFrame(frameCache_, core::AssetId{"render:" + it->id}, it->file, "render", at,
                                                  false, media::VideoDecoderOptions{}, request.stopToken);
    if (!picture) {
        return nullptr; // Then the clips are drawn as usual
    }
    auto out = std::make_shared<render::RenderFrameDescriptor>();
    std::tie(out->targetWidth, out->targetHeight) =
        render::computePreviewTargetSize(sequence.width(), sequence.height(), scale);
    render::LayerRenderItem layer;
    layer.videoFrame = std::move(picture.value());
    layer.fitMode = render::SpatialFitMode::Stretch;
    out->layers.push_back(std::move(layer));
    return out;
}

void PlaybackController::setAutoQuality(bool enabled) {
    if (autoQuality_ == enabled) {
        return;
    }
    autoQuality_ = enabled;
    adaptiveQuality_.forget();
    adaptiveLevel_.store(0, std::memory_order_release);
    Q_EMIT previewScaleChanged();
    requestFrameRefresh();
}

void PlaybackController::setPreviewScaleIndex(int index) {
    const int clamped = std::clamp(index, 0, 2);
    const auto next = static_cast<render::PreviewScale>(clamped);
    if (previewScale_.load(std::memory_order_acquire) == next) {
        return;
    }
    previewScale_.store(next, std::memory_order_release);
    Q_EMIT previewScaleChanged();
    requestFrameRefresh();
}

void PlaybackController::setSharpenOnPause(bool enabled) {
    if (sharpenOnPause_.load(std::memory_order_acquire) == enabled) {
        return;
    }
    sharpenOnPause_.store(enabled, std::memory_order_release);
    Q_EMIT previewScaleChanged();
    if (!clock_.isPlaying()) {
        requestFrameRefresh();
    }
}

void PlaybackController::setProxiesEnabled(bool enabled) {
    if (proxiesEnabled_.load(std::memory_order_acquire) == enabled) {
        return;
    }
    proxiesEnabled_.store(enabled, std::memory_order_release);
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->notifyWake();
    }
    Q_EMIT proxiesEnabledChanged();
    requestFrameRefresh();
}

void PlaybackController::setMasterVolume(double volume01) {
    const double clamped = std::clamp(volume01, 0.0, 1.5);
    if (std::abs(masterVolume_ - clamped) < 1e-6) {
        return;
    }
    masterVolume_ = clamped;
    if (audioDevice_) {
        audioDevice_->setMasterGainLinear(static_cast<float>(masterVolume_));
    }
    Q_EMIT audioControlsChanged();
}

void PlaybackController::setMasterMuted(bool muted) {
    if (masterMuted_ == muted) {
        return;
    }
    masterMuted_ = muted;
    if (audioDevice_) {
        audioDevice_->setMasterMuted(masterMuted_);
    }
    Q_EMIT audioControlsChanged();
}

std::shared_ptr<const render::RenderFrameDescriptor>
PlaybackController::latestFrameDescriptor() const {
    std::lock_guard<std::mutex> lock(latestFrameMutex_);
    return latestFrameDesc_;
}

std::shared_ptr<const render::DualRenderFrameDescriptor>
PlaybackController::latestDualFrameDescriptor() const {
    std::lock_guard<std::mutex> lock(latestFrameMutex_);
    return latestDualFrameDesc_;
}

void PlaybackController::setTrimMonitorState(const core::TrimMonitorState& state) {
    if (clock_.isPlaying()) {
        pause();
    }
    {
        std::lock_guard<std::mutex> lock(trimMonitorMutex_);
        trimMonitorState_ = state.active ? std::optional<core::TrimMonitorState>{state}
                                         : std::nullopt;
    }
    Q_EMIT trimMonitorChanged();
    requestFrameRefresh();
}

void PlaybackController::clearTrimMonitorState() {
    bool hadActive = false;
    {
        std::lock_guard<std::mutex> lock(trimMonitorMutex_);
        hadActive = trimMonitorState_.has_value();
        trimMonitorState_.reset();
    }
    {
        std::lock_guard<std::mutex> lock(latestFrameMutex_);
        latestDualFrameDesc_.reset();
    }
    if (hadActive) {
        Q_EMIT trimMonitorChanged();
        requestFrameRefresh();
    }
}

void PlaybackController::setMulticamMonitor(std::optional<MulticamMonitor> monitor) {
    if (monitor.has_value() && !monitor->grid) {
        monitor.reset();
    }
    {
        std::lock_guard<std::mutex> lock(multicamMonitorMutex_);
        multicamMonitor_ = std::move(monitor);
    }
    requestFrameRefresh();
}

std::optional<core::TrimMonitorState> PlaybackController::currentTrimMonitorState() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_;
}

bool PlaybackController::isTrimMonitorActive() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value() && trimMonitorState_->active;
}

QString PlaybackController::trimToolBadge() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value()
               ? QString::fromStdString(trimMonitorState_->toolBadge)
               : QString();
}

QString PlaybackController::trimLeftLabel() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value()
               ? QString::fromStdString(trimMonitorState_->leftPane.label)
               : QStringLiteral("OUT");
}

QString PlaybackController::trimRightLabel() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value()
               ? QString::fromStdString(trimMonitorState_->rightPane.label)
               : QStringLiteral("IN");
}

QString PlaybackController::trimLeftClipName() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value()
               ? QString::fromStdString(trimMonitorState_->leftPane.clipName)
               : QString();
}

QString PlaybackController::trimRightClipName() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value()
               ? QString::fromStdString(trimMonitorState_->rightPane.clipName)
               : QString();
}

QString PlaybackController::trimDeltaText() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    if (!trimMonitorState_.has_value()) {
        return QStringLiteral("0f");
    }
    const std::int64_t df = trimMonitorState_->deltaFrames;
    const QString sign = (df > 0) ? QStringLiteral("+") : (df < 0 ? QStringLiteral("-") : QString());
    const core::Rational fps = trimMonitorState_->deltaTime.rate();
    const core::RationalTime absTime{std::abs(df), fps};
    return QStringLiteral("%1%2f  (%1%3)")
        .arg(sign)
        .arg(std::abs(df))
        .arg(formatTimecodeSmpte(absTime, fps));
}

QString PlaybackController::trimLeftHandleText() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    if (!trimMonitorState_.has_value() || !trimMonitorState_->leftPane.hasFiniteHandle) {
        return QString();
    }
    const auto& p = trimMonitorState_->leftPane;
    const core::Rational fps = trimMonitorState_->deltaTime.rate();
    const std::int64_t hf = std::max<std::int64_t>(
        0, p.handleRemaining.toFrameIndex(fps, core::RoundingMode::Floor));
    return p.atMediaLimit ? QStringLiteral("LIMIT 0f")
                          : QStringLiteral("+%1f handle").arg(hf);
}

QString PlaybackController::trimRightHandleText() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    if (!trimMonitorState_.has_value() || !trimMonitorState_->rightPane.hasFiniteHandle) {
        return QString();
    }
    const auto& p = trimMonitorState_->rightPane;
    const core::Rational fps = trimMonitorState_->deltaTime.rate();
    const std::int64_t hf = std::max<std::int64_t>(
        0, p.handleRemaining.toFrameIndex(fps, core::RoundingMode::Floor));
    return p.atMediaLimit ? QStringLiteral("LIMIT 0f")
                          : QStringLiteral("+%1f handle").arg(hf);
}

bool PlaybackController::trimLeftAtLimit() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value() && trimMonitorState_->leftPane.atMediaLimit;
}

bool PlaybackController::trimRightAtLimit() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value() && trimMonitorState_->rightPane.atMediaLimit;
}

bool PlaybackController::trimSyncLockClamped() const {
    std::lock_guard<std::mutex> lock(trimMonitorMutex_);
    return trimMonitorState_.has_value() && trimMonitorState_->hitSyncLockCollision;
}

void PlaybackController::setAlphaMatteCache(std::shared_ptr<ai::AlphaMatteCache> cache) {
    {
        std::lock_guard<std::mutex> lock(matteCacheMutex_);
        alphaMatteCache_ = std::move(cache);
    }
    requestFrameRefresh();
}

void PlaybackController::ensureAudioOutputStarted() {
    if (!audioDevice_) {
        usingWallClockFallback_ = true;
        return;
    }
    if (!audioDevice_->isOpen() && !audioOpenAttempted_) {
        audioOpenAttempted_ = true;
        const auto openRes = audioDevice_->openDefaultDevice();
        if (openRes) {
            audioDevice_->setMasterGainLinear(static_cast<float>(masterVolume_));
            audioDevice_->setMasterMuted(masterMuted_);
        }
    }
    if (audioDevice_->isOpen() && !audioDevice_->isStarted()) {
        const auto startRes = audioDevice_->start();
        usingWallClockFallback_ = !startRes.hasValue();
    } else {
        usingWallClockFallback_ = !audioDevice_->isStarted();
    }
}

void PlaybackController::play() {
    if (shutDown_ || clock_.isPlaying()) {
        return;
    }

    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        const core::RationalTime dur = snap->totalDuration();
        if (dur.value() > 0 && clock_.currentTime() >= dur) {
            clock_.seekSamples(0);
        }
    }

    ensureAudioOutputStarted();
    lastWallTick_ = std::chrono::steady_clock::now();
    fractionalSampleCarry_ = 0.0;
    lastObservedHwFrames_ = audioDevice_ ? audioDevice_->renderedCallbackFrames() : 0ULL;
    lastPlayedFrame_ = -1;
    frameWaiting_ = false;
    adaptiveQuality_.restart();

    clock_.play();
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->notifyWake();
    }

    playbackTickTimer_.start();
    Q_EMIT playbackStateChanged(true);
    Q_EMIT playheadChanged();
    requestFrameRefresh();
}

void PlaybackController::pause() {
    if (!clock_.isPlaying()) {
        return;
    }

    clock_.pause();
    playbackTickTimer_.stop();
    Q_EMIT playbackStateChanged(false);
    Q_EMIT playheadChanged();

    // Re-render current paused frame (automatically sharpens to Full resolution if enabled)
    requestFrameRefresh();
}

void PlaybackController::togglePlayPause() {
    if (clock_.isPlaying()) {
        pause();
    } else {
        play();
    }
}

void PlaybackController::seekSeconds(double seconds) {
    const double clampedSec = std::max(0.0, seconds);
    const auto sampleIdx = static_cast<std::int64_t>(
        std::llround(clampedSec * static_cast<double>(clock_.sampleRate())));
    seekTime(core::RationalTime::fromSamples(
        sampleIdx, static_cast<std::int64_t>(clock_.sampleRate())));
}

void PlaybackController::seekTime(const core::RationalTime& targetTime) {
    if (shutDown_) {
        return;
    }

    core::RationalTime clamped =
        (targetTime.value() < 0) ? core::RationalTime{0, targetTime.rate()} : targetTime;

    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        const core::RationalTime dur = snap->totalDuration();
        if (dur.value() > 0 && clamped > dur) {
            clamped = dur;
        }
    }

    clock_.seek(clamped);
    lastWallTick_ = std::chrono::steady_clock::now();
    fractionalSampleCarry_ = 0.0;
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->notifyWake();
    }

    Q_EMIT playheadChanged();
    requestFrameRefresh();
}

void PlaybackController::seekToStart() {
    seekTime(core::RationalTime::fromSamples(
        0, static_cast<std::int64_t>(clock_.sampleRate())));
}

void PlaybackController::seekToEnd() {
    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        seekTime(snap->totalDuration());
    } else {
        seekToStart();
    }
}

void PlaybackController::stepFrames(int deltaFrames) {
    if (deltaFrames == 0) {
        return;
    }
    if (clock_.isPlaying()) {
        pause();
    }

    core::Rational fps = core::kRate30;
    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        fps = snap->frameRate();
    }

    const std::int64_t curFrame = clock_.currentTime().toFrameIndex(fps, core::RoundingMode::Nearest);
    const std::int64_t nextFrame = std::max<std::int64_t>(0, curFrame + deltaFrames);
    seekTime(core::RationalTime::fromFrames(nextFrame, fps));
}

void PlaybackController::requestFrameRefresh() {
    if (shutDown_) {
        return;
    }
    scrubCoalescer_.submit(projectController_.activeSequenceId(), clock_.currentTime());
}

void PlaybackController::onPlaybackTick() {
    if (!clock_.isPlaying()) {
        playbackTickTimer_.stop();
        return;
    }

    const auto nowTp = std::chrono::steady_clock::now();
    const double dtSec = std::chrono::duration<double>(nowTp - lastWallTick_).count();
    lastWallTick_ = nowTp;

    bool needSoftwareAdvance = usingWallClockFallback_;
    if (!needSoftwareAdvance && audioDevice_) {
        const std::uint64_t curHw = audioDevice_->renderedCallbackFrames();
        if (curHw == lastObservedHwFrames_ && dtSec >= 0.05) {
            // Audio endpoint has not pulled frames (e.g. disconnected / headless endpoint)
            needSoftwareAdvance = true;
        }
        lastObservedHwFrames_ = curHw;
    }

    if (needSoftwareAdvance && dtSec > 0.0) {
        const double exactFrames =
            dtSec * static_cast<double>(clock_.sampleRate()) + fractionalSampleCarry_;
        const auto wholeFrames = static_cast<std::int64_t>( std::floor(exactFrames) );
        fractionalSampleCarry_ = exactFrames - static_cast<double>(wholeFrames);
        if (wholeFrames > 0) {
            clock_.advanceSamplesIfGeneration(wholeFrames, clock_.seekGeneration());
        }
    }

    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        const core::RationalTime dur = snap->totalDuration();
        if (dur.value() > 0 && clock_.currentTime() >= dur) {
            clock_.seek(dur);
            pause();
            return;
        }
    }

    Q_EMIT playheadChanged();
    requestPlaybackFrame();
}

void PlaybackController::requestPlaybackFrame() {
    if (frameInWork_.load(std::memory_order_acquire)) {
        frameWaiting_ = true;
        return;
    }
    frameWaiting_ = false;
    core::Rational fps = core::kRate30;
    if (const auto snap = projectController_.snapshotPublisher().acquire()) {
        fps = snap->frameRate();
    }
    // The export has one picture for each frame of the timeline, so the preview needs no more
    const std::int64_t frame = clock_.currentTime().toFrameIndex(fps, core::RoundingMode::Floor);
    if (frame == lastPlayedFrame_) {
        return;
    }
    if (autoQuality_) {
        const std::int64_t advanced = lastPlayedFrame_ < 0 ? 0 : frame - lastPlayedFrame_;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const int level = adaptiveQuality_.onFrame(advanced, now);
        if (adaptiveLevel_.exchange(level, std::memory_order_acq_rel) != level) {
            Q_EMIT previewScaleChanged();
        }
    }
    lastPlayedFrame_ = frame;
    requestFrameRefresh();
}

void PlaybackController::updateSequenceMetadataFromSnapshot() {
    const auto snap = projectController_.snapshotPublisher().acquire();
    if (!snap || snap->height() == 0) {
        return;
    }
    const double nextAspect =
        static_cast<double>(snap->width()) / static_cast<double>(snap->height());
    if (std::abs(sequenceAspectRatio_ - nextAspect) > 1e-5) {
        sequenceAspectRatio_ = nextAspect;
        Q_EMIT sequenceAspectChanged();
    }
}

void PlaybackController::videoDecodeWorkerLoop(std::stop_token stopToken) {
    QPointer<PlaybackController> self(this);
    std::shared_ptr<const core::SequenceSnapshot> shrinksOf;
    std::unordered_map<core::AssetId, int> shrinks;

    while (!stopToken.stop_requested()) {
        auto optReq = scrubCoalescer_.waitForLatest(stopToken);
        if (!optReq.has_value() || stopToken.stop_requested()) {
            break;
        }

        const core::ScrubRequest& req = *optReq;
        frameInWork_.store(true, std::memory_order_release);
        const auto idle = [this](void*) { frameInWork_.store(false, std::memory_order_release); };
        const std::unique_ptr<void, decltype(idle)> whileWorking(this, idle);
        const auto snapshot = projectController_.snapshotPublisher().acquire();
        if (!snapshot) {
            continue;
        }

        const render::PreviewScale scale = effectivePreviewScale();
        const bool useProxies = proxiesEnabled_.load(std::memory_order_acquire);
        std::shared_ptr<ai::AlphaMatteCache> matteCache;
        {
            std::lock_guard<std::mutex> lock(matteCacheMutex_);
            matteCache = alphaMatteCache_;
        }
        std::optional<core::TrimMonitorState> activeTrim;
        {
            std::lock_guard<std::mutex> lock(trimMonitorMutex_);
            activeTrim = trimMonitorState_;
        }
        std::optional<MulticamMonitor> cameras;
        {
            std::lock_guard<std::mutex> lock(multicamMonitorMutex_);
            cameras = multicamMonitor_;
        }
        bool cancelledMidFrame = false;
        if (snapshot != shrinksOf) {
            shrinks = core::previewShrinks(*snapshot);
            shrinksOf = snapshot;
        }

        auto decodePreviewFrame =
            [&](const core::MediaAsset& asset,
                const core::RationalTime& sourcePts,
                bool reversePlaybackHint) -> std::shared_ptr<const media::VideoFrame> {
            if (req.stopToken.stop_requested() || stopToken.stop_requested()) {
                cancelledMidFrame = true;
                return nullptr;
            }

            const auto resolved = sourceResolver_.resolve(
                asset, media::ResolveMode::Preview, useProxies);

            media::VideoDecoderOptions decodeOpts;
            decodeOpts.hwMode = media::HwAccelMode::Auto;
            std::string variant = resolved.streamVariantTag;
            if (!resolved.isProxy) {
                // No more than the canvas can show: a 4K frame on a 1080p canvas needs a quarter of the memory
                if (const auto it = shrinks.find(asset.id); it != shrinks.end()) {
                    decodeOpts.shrink = it->second;
                    variant += "/" + std::to_string(it->second);
                }
            }
            auto decodedRes = decoderPool_.decodeCachedFrame(frameCache_,
                                                             asset.id,
                                                             resolved.path,
                                                             variant,
                                                             sourcePts,
                                                             reversePlaybackHint,
                                                             decodeOpts,
                                                             req.stopToken);
            if (!decodedRes) {
                if (req.stopToken.stop_requested() || stopToken.stop_requested()) {
                    cancelledMidFrame = true;
                }
                return nullptr;
            }
            return decodedRes.value();
        };

        auto lookupPreviewMatte =
            [&](const core::Clip& clip,
                const core::MediaAsset& asset,
                const core::RationalTime& sourcePts) -> std::shared_ptr<const render::R8MattePlane> {
            if (!matteCache || !core::isMatteCacheValidForClip(clip, asset)) {
                return nullptr;
            }
            const auto mf = matteCache->lookupFrame(
                clip.backgroundRemoval.matteCacheKey,
                clip.backgroundRemoval.matteCachePath,
                sourcePts);
            if (!mf || mf->byteSize() == 0) {
                return nullptr;
            }
            auto plane = std::make_shared<render::R8MattePlane>();
            plane->width = mf->width;
            plane->height = mf->height;
            plane->strideBytes = mf->strideBytes;
            plane->externalData = mf->r8Pixels.data();
            plane->externalByteSize = mf->byteSize();
            plane->ownerKeepAlive = mf;
            return plane;
        };

        if (activeTrim.has_value() && activeTrim->active) {
            // Dual-Up (`OUT | IN`) Trim Monitor decode pass (uses Half scale for ultra-responsive scrubbing)
            const render::PreviewScale dualPaneScale =
                (snapshot->height() > 720) ? render::PreviewScale::Half : scale;
            const auto [paneW, paneH] = render::computePreviewTargetSize(
                snapshot->width(), snapshot->height(), dualPaneScale);

            auto dual = std::make_shared<render::DualRenderFrameDescriptor>();
            dual->targetWidth = std::max<std::uint32_t>(4U, paneW * 2U + 4U);
            dual->targetHeight = std::max<std::uint32_t>(2U, paneH);
            dual->clearColor = core::ColorRGBA{0.024f, 0.028f, 0.038f, 1.0f};

            if (activeTrim->leftPane.hasFrame) {
                dual->leftFrame = std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(
                        *snapshot,
                        activeTrim->leftPane.timelineTime,
                        dualPaneScale,
                        decodePreviewFrame,
                        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                        lookupPreviewMatte));
            }
            if (!cancelledMidFrame && activeTrim->rightPane.hasFrame) {
                dual->rightFrame = std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(
                        *snapshot,
                        activeTrim->rightPane.timelineTime,
                        dualPaneScale,
                        decodePreviewFrame,
                        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                        lookupPreviewMatte));
            }

            if (cancelledMidFrame || stopToken.stop_requested()) {
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(latestFrameMutex_);
                latestDualFrameDesc_ = std::move(dual);
            }
        } else if (cameras.has_value()) {
            const render::PreviewScale paneScale =
                (snapshot->height() > 720) ? render::PreviewScale::Half : scale;
            const auto [paneW, paneH] =
                render::computePreviewTargetSize(snapshot->width(), snapshot->height(), paneScale);
            const auto compile = [&](const core::SequenceSnapshot& shown, const core::RationalTime& time) {
                return std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(shown,
                                                                  time,
                                                                  paneScale,
                                                                  decodePreviewFrame,
                                                                  core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                                                                  lookupPreviewMatte));
            };

            auto dual = std::make_shared<render::DualRenderFrameDescriptor>();
            dual->targetWidth = std::max<std::uint32_t>(4U, paneW * 2U + 4U);
            dual->targetHeight = std::max<std::uint32_t>(2U, paneH);
            dual->clearColor = core::ColorRGBA{0.024f, 0.028f, 0.038f, 1.0f};
            const auto program = compile(*snapshot, req.targetTime);
            dual->rightFrame = program;
            if (const auto at = core::multicamTimeAt(*snapshot, cameras->group, req.targetTime);
                at.has_value() && !cancelledMidFrame) {
                dual->leftFrame = compile(*cameras->grid, *at);
            }
            if (cancelledMidFrame || stopToken.stop_requested()) {
                continue;
            }
            std::lock_guard<std::mutex> lock(latestFrameMutex_);
            latestFrameDesc_ = program;
            latestDualFrameDesc_ = std::move(dual);
        } else {
            // Only while it plays: a still picture is always drawn from the clips themselves
            std::shared_ptr<const render::RenderFrameDescriptor> desc =
                clock_.isPlaying() ? renderedFrame(*snapshot, req, scale) : nullptr;
            if (desc == nullptr) {
                desc = std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(
                        *snapshot,
                        req.targetTime,
                        scale,
                        decodePreviewFrame,
                        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f}, // Opaque black: the canvas background of the sequence
                        lookupPreviewMatte));
            }

            if (cancelledMidFrame || stopToken.stop_requested()) {
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(latestFrameMutex_);
                latestFrameDesc_ = desc;
                latestDualFrameDesc_.reset();
            }
        }

        frameInWork_.store(false, std::memory_order_release); // Before the news of it arrives
        QMetaObject::invokeMethod(
            this,
            [self]() {
                if (self) {
                    Q_EMIT self->frameReady();
                }
            },
            Qt::QueuedConnection);
    }
}

QString PlaybackController::formatTimecodeSmpte(const core::RationalTime& time,
                                                const core::Rational& fps) {
    const int nominalFps = std::max(1, static_cast<int>(std::llround(fps.toDouble())));
    const std::int64_t totalFrames =
        std::max<std::int64_t>(0, time.toFrameIndex(fps, core::RoundingMode::Floor));

    const int ff = static_cast<int>(totalFrames % nominalFps);
    const std::int64_t totalSeconds = totalFrames / nominalFps;
    const int ss = static_cast<int>(totalSeconds % 60);
    const int mm = static_cast<int>((totalSeconds / 60) % 60);
    const int hh = static_cast<int>(totalSeconds / 3600);

    return QStringLiteral("%1:%2:%3:%4")
        .arg(hh, 2, 10, QLatin1Char('0'))
        .arg(mm, 2, 10, QLatin1Char('0'))
        .arg(ss, 2, 10, QLatin1Char('0'))
        .arg(ff, 2, 10, QLatin1Char('0'));
}

} // namespace cutpro::app
