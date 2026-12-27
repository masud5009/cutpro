#include "controllers/playback_controller.h"

#include <cutpro/ai/imaging/image_pipeline.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/timeline/multicam_ops.h>
#include <cutpro/core/timeline/preview_detail.h>
#include <cutpro/core/timeline/source_edit.h>
#include <cutpro/render/graph/render_graph_compiler.h>

#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <array>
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
    animationPreviewTimer_.setSingleShot(true);
    connect(&animationPreviewTimer_, &QTimer::timeout, this,
            &PlaybackController::finishAnimationPreview);

    connect(this,
            &PlaybackController::playbackStateChanged,
            &mediaBinModel_,
            &MediaBinModel::setPlaybackActive);

    connect(&projectController_, &ProjectController::snapshotPublished, this, [this](quint64) {
        updateSequenceMetadataFromSnapshot();
        Q_EMIT viewTimeChanged(); // The length can be another one
        if (audioPrefetchWorker_) {
            audioPrefetchWorker_->notifyWake();
        }
        requestFrameRefresh();
    });

    connect(&projectController_, &ProjectController::projectMutated, this,
            [this]() { cancelAnimationPreview(true); });

    connect(&projectController_, &ProjectController::activeSequenceChanged, this, [this]() {
        cancelAnimationPreview(false);
        pauseInternal();
        clearTrimMonitorState();
        clearColorMatchMonitor();
        seekTime(core::RationalTime::fromSamples(0, 48000));
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        cancelAnimationPreview(false);
        closeSource();
        pause();
        clearTrimMonitorState();
        clearColorMatchMonitor();
        frameCache_.clear();
        assetInputProfiles_.clear();
        clipInputColors_.clear();
        decoderPool_.clear();
        {
            std::lock_guard<std::mutex> lock(matteCacheMutex_);
            if (alphaMatteCache_) {
                alphaMatteCache_->clearMemory();
            }
        }
        {
            std::lock_guard<std::mutex> lock(objectRemovalCacheMutex_);
            if (objectRemovalCache_) {
                objectRemovalCache_->clearMemory();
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

    cancelAnimationPreview(false);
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
    return std::max(0.0, currentTime().toSecondsDouble());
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
    return formatTimecodeSmpte(currentTime(), fps);
}

// ---- Source monitor ----

core::RationalTime PlaybackController::currentTime() const noexcept {
    return sourceActive_ ? core::RationalTime::fromSamples(parkedSample_.load(std::memory_order_acquire),
                                                           static_cast<std::int64_t>(clock_.sampleRate()))
                         : clock_.currentTime();
}

core::RationalTime PlaybackController::sourceTime() const noexcept {
    return sourceActive_ ? clock_.currentTime()
                         : core::RationalTime::fromSamples(parkedSample_.load(std::memory_order_acquire),
                                                           static_cast<std::int64_t>(clock_.sampleRate()));
}

std::shared_ptr<const core::SequenceSnapshot> PlaybackController::activeSequence() const {
    return sourceActive_ ? source_ : projectController_.snapshotPublisher().acquire();
}

std::int64_t PlaybackController::sampleIn(const core::RationalTime& time) const noexcept {
    return std::max<std::int64_t>(0, time.toSampleIndex(static_cast<std::int64_t>(clock_.sampleRate()), core::RoundingMode::Ceil));
}

core::RationalTime PlaybackController::lastPosition(const core::SequenceSnapshot& of) const {
    const core::RationalTime end = of.totalDuration();
    if (!sourceActive_ || end.value() <= 0) {
        return end;
    }
    // Behind its last frame a source has no picture
    const std::int64_t frames = end.toFrameIndex(of.frameRate(), core::RoundingMode::Nearest);
    return core::RationalTime::fromFrames(std::max<std::int64_t>(0, frames - 1), of.frameRate());
}

void PlaybackController::openSource(std::shared_ptr<const core::SequenceSnapshot> source, const core::RationalTime& at) {
    if (shutDown_ || source == nullptr) {
        return;
    }
    cancelAnimationPreview(true);
    setSourceActive(false);
    pause();
    {
        const std::scoped_lock lock(sourceMutex_);
        source_ = std::move(source);
    }
    parkedSample_.store(sampleIn(at), std::memory_order_release);
    setSourceActive(true);
}

void PlaybackController::updateSource(std::shared_ptr<const core::SequenceSnapshot> source) {
    if (source_ == nullptr || source == nullptr) {
        return;
    }
    {
        const std::scoped_lock lock(sourceMutex_);
        source_ = std::move(source);
    }
    if (sourceActive_ && audioPrefetchWorker_) {
        audioPrefetchWorker_->playInstead(source_);
    }
    Q_EMIT viewChanged();
    requestFrameRefresh();
}

void PlaybackController::closeSource() {
    if (source_ == nullptr) {
        return;
    }
    setSourceActive(false);
    {
        const std::scoped_lock lock(sourceMutex_);
        source_.reset();
    }
    Q_EMIT viewChanged();
    requestFrameRefresh();
}

void PlaybackController::setSourceActive(bool active) {
    if (active == sourceActive_ || (active && source_ == nullptr)) {
        return;
    }
    cancelAnimationPreview(true);
    pause();
    const std::int64_t here = clock_.currentSample();
    const std::int64_t there = parkedSample_.load(std::memory_order_acquire);
    sourceActive_ = active;
    parkedSample_.store(here, std::memory_order_release);
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->playInstead(active ? source_ : nullptr);
    }
    clock_.seekSamples(there);
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->notifyWake();
    }
    lastPlayedFrame_ = -1;
    Q_EMIT viewChanged();
    Q_EMIT playheadChanged();
    Q_EMIT sourceTimeChanged();
    Q_EMIT viewTimeChanged();
    submitFrame();
}

void PlaybackController::setSideBySide(bool on) {
    if (sideBySide_.exchange(on, std::memory_order_acq_rel) != on) {
        Q_EMIT viewChanged();
        requestFrameRefresh();
    }
}

double PlaybackController::sourceAspectRatio() const noexcept {
    return source_ != nullptr && source_->height() > 0
               ? static_cast<double>(source_->width()) / static_cast<double>(source_->height())
               : sequenceAspectRatio_;
}

QString PlaybackController::viewTimecodeText() const {
    const auto shown = activeSequence();
    return formatTimecodeSmpte(clock_.currentTime(), shown ? shown->frameRate() : core::kRate30);
}

double PlaybackController::viewDurationSeconds() const {
    const auto shown = activeSequence();
    return shown ? shown->totalDuration().toSecondsDouble() : 0.0;
}

double PlaybackController::viewFps() const {
    const auto shown = activeSequence();
    return (shown ? shown->frameRate() : core::kRate30).toDouble();
}

void PlaybackController::seekSource(const core::RationalTime& time) {
    if (source_ != nullptr) {
        setSourceActive(true);
        seekActive(time);
    }
}

void PlaybackController::timeChanged() {
    if (sourceActive_) {
        Q_EMIT sourceTimeChanged();
    } else {
        Q_EMIT playheadChanged();
    }
    Q_EMIT viewTimeChanged();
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
    const bool fast = choice == 4;
    const bool changed = fastPreview_.exchange(fast) != fast;
    const bool automatic = fast || choice <= 0;
    setPreviewScaleIndex(automatic ? 0 : std::min(choice, 3) - 1);
    if (autoQuality_ != automatic) {
        setAutoQuality(automatic);
    } else if (changed) {
        Q_EMIT previewScaleChanged();
        requestFrameRefresh();
    }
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

void PlaybackController::invalidateAssetFrames(const core::AssetId& assetId) {
    frameCache_.invalidateAsset(assetId);
    requestFrameRefresh();
}

void PlaybackController::setRenderedSpans(RenderedSpans rendered) {
    std::shared_ptr<const RenderedSpans> previous;
    auto next = std::make_shared<const RenderedSpans>(std::move(rendered));
    {
        const std::scoped_lock lock(renderedMutex_);
        previous = std::move(rendered_);
        rendered_ = next;
    }
    if (previous != nullptr) {
        for (const RenderedSpan& oldSpan : previous->spans) {
            const bool kept = std::any_of(
                next->spans.begin(), next->spans.end(), [&](const RenderedSpan& cur) {
                    return cur.id == oldSpan.id;
                });
            if (!kept) {
                frameCache_.invalidateAsset(core::AssetId{"render:" + oldSpan.id});
            }
        }
    }
}

void PlaybackController::releaseRenderedFiles() {
    std::shared_ptr<const RenderedSpans> previous;
    {
        const std::scoped_lock lock(renderedMutex_);
        previous = std::move(rendered_);
    }
    if (previous != nullptr) {
        for (const RenderedSpan& oldSpan : previous->spans) {
            frameCache_.invalidateAsset(core::AssetId{"render:" + oldSpan.id});
        }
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
    const bool backwards = clock_.rate() < 0;
    auto picture = decoderPool_.decodeCachedFrame(frameCache_, core::AssetId{"render:" + it->id}, it->file, "render", at,
                                                  backwards, media::VideoDecoderOptions{}, request.stopToken);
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
    if (!enabled) {
        fastPreview_.store(false);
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
    cancelAnimationPreview(true);
    if (clock_.isPlaying()) {
        pauseInternal();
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

void PlaybackController::setColorMatchMonitor(std::optional<ColorMatchMonitor> monitor) {
    if (monitor.has_value() && (!monitor->reference || !monitor->preview)) {
        monitor.reset();
    }
    if (monitor.has_value()) {
        cancelAnimationPreview(true);
        if (clock_.isPlaying()) {
            pauseInternal();
        }
        if (sourceActive_) {
            setSourceActive(false);
        }
    }
    {
        std::lock_guard<std::mutex> lock(colorMatchMonitorMutex_);
        colorMatchMonitor_ = std::move(monitor);
    }
    if (!colorMatchMonitor_.has_value()) {
        std::lock_guard<std::mutex> lock(latestFrameMutex_);
        latestDualFrameDesc_.reset();
    }
    Q_EMIT colorMatchMonitorChanged();
    requestFrameRefresh();
}

void PlaybackController::clearColorMatchMonitor() {
    bool hadActive = false;
    {
        std::lock_guard<std::mutex> lock(colorMatchMonitorMutex_);
        hadActive = colorMatchMonitor_.has_value();
        colorMatchMonitor_.reset();
    }
    if (hadActive) {
        {
            std::lock_guard<std::mutex> lock(latestFrameMutex_);
            latestDualFrameDesc_.reset();
        }
        Q_EMIT colorMatchMonitorChanged();
        requestFrameRefresh();
    }
}

bool PlaybackController::isColorMatchMonitorActive() const {
    std::lock_guard<std::mutex> lock(colorMatchMonitorMutex_);
    return colorMatchMonitor_.has_value() && colorMatchMonitor_->reference != nullptr &&
           colorMatchMonitor_->preview != nullptr;
}

QString PlaybackController::colorMatchLeftLabel() const {
    std::lock_guard<std::mutex> lock(colorMatchMonitorMutex_);
    return colorMatchMonitor_.has_value()
               ? QString::fromStdString(colorMatchMonitor_->referenceLabel)
               : QStringLiteral("Reference");
}

QString PlaybackController::colorMatchRightLabel() const {
    std::lock_guard<std::mutex> lock(colorMatchMonitorMutex_);
    return colorMatchMonitor_.has_value()
               ? QString::fromStdString(colorMatchMonitor_->previewLabel)
               : QStringLiteral("Current Clip");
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

void PlaybackController::setObjectRemovalCache(std::shared_ptr<ai::ObjectRemovalCache> cache) {
    {
        std::lock_guard<std::mutex> lock(objectRemovalCacheMutex_);
        objectRemovalCache_ = std::move(cache);
    }
    requestFrameRefresh();
}

void PlaybackController::setBypassObjectRemoval(bool bypass) {
    if (bypassObjectRemoval_.exchange(bypass, std::memory_order_acq_rel) != bypass) {
        requestFrameRefresh();
    }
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
    cancelAnimationPreview(true);
    startPlaying(1);
}

void PlaybackController::setRate(int rate) {
    if (clock_.rate() != rate) {
        clock_.setRate(rate); // Also drops the sound that was mixed ahead
        Q_EMIT playbackRateChanged();
    }
}

void PlaybackController::shuttle(int direction) {
    cancelAnimationPreview(true);
    if (direction == 0) {
        pauseInternal();
        return;
    }
    const int way = direction > 0 ? 1 : -1;
    if (!clock_.isPlaying()) {
        startPlaying(way);
        return;
    }
    const int now = clock_.rate();
    setRate((now > 0) == (way > 0) ? std::clamp(now * 2, -kFastest, kFastest) : way);
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->notifyWake();
    }
    adaptiveQuality_.restart();
}

void PlaybackController::startPlaying(int rate) {
    if (shutDown_ || clock_.isPlaying()) {
        return;
    }

    if (const auto snap = activeSequence()) {
        const core::RationalTime end = lastPosition(*snap);
        if (rate > 0 && end.value() > 0 && clock_.currentTime() >= end) {
            clock_.seekSamples(0);
        }
    }
    if (rate < 0 && clock_.currentSample() <= 0) {
        return;
    }
    setRate(rate);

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
    timeChanged();
    submitFrame();
}

void PlaybackController::pause() {
    cancelAnimationPreview(true);
    pauseInternal();
}

void PlaybackController::pauseInternal() {
    if (!clock_.isPlaying()) {
        return;
    }

    clock_.pause();
    setRate(1);
    playbackTickTimer_.stop();
    Q_EMIT playbackStateChanged(false);
    timeChanged();

    // Re-render current paused frame (automatically sharpens to Full resolution if enabled)
    submitFrame();
}

void PlaybackController::togglePlayPause() {
    if (animationPreviewActive_) {
        cancelAnimationPreview(true);
        return;
    }
    if (clock_.isPlaying()) {
        pauseInternal();
    } else {
        startPlaying(1);
    }
}

void PlaybackController::previewAnimationRange(const core::RationalTime& startTime,
                                               double durationSeconds) {
    if (shutDown_ || !std::isfinite(durationSeconds) || durationSeconds <= 0.0) {
        return;
    }
    const double clampedDuration = std::clamp(durationSeconds, 0.05, 30.0);
    if (!animationPreviewActive_) {
        animationPreviewSavedTime_ = currentTime();
        animationPreviewSavedPlaying_ = clock_.isPlaying();
        animationPreviewActive_ = true;
    }

    // Stop whatever played before, make the timeline the shown side, then play the range.
    pauseInternal();
    if (sourceActive_ && source_ != nullptr) {
        const std::int64_t here = clock_.currentSample();
        const std::int64_t there = parkedSample_.load(std::memory_order_acquire);
        sourceActive_ = false;
        parkedSample_.store(here, std::memory_order_release);
        if (audioPrefetchWorker_) {
            audioPrefetchWorker_->playInstead(nullptr);
        }
        clock_.seekSamples(there);
        if (audioPrefetchWorker_) {
            audioPrefetchWorker_->notifyWake();
        }
        lastPlayedFrame_ = -1;
        Q_EMIT viewChanged();
        Q_EMIT playheadChanged();
        Q_EMIT sourceTimeChanged();
        Q_EMIT viewTimeChanged();
        submitFrame();
    }

    seekActive(startTime);
    startPlaying(1);
    animationPreviewTimer_.start(static_cast<int>(std::llround(clampedDuration * 1000.0)));
}

void PlaybackController::finishAnimationPreview() {
    cancelAnimationPreview(true);
}

void PlaybackController::cancelAnimationPreview(bool restoreState) {
    if (!animationPreviewActive_) {
        return;
    }
    animationPreviewActive_ = false;
    animationPreviewTimer_.stop();
    if (!restoreState) {
        return;
    }
    const core::RationalTime savedTime = animationPreviewSavedTime_;
    const bool wasPlaying = animationPreviewSavedPlaying_;
    pauseInternal();
    seekActive(savedTime);
    if (wasPlaying) {
        startPlaying(1);
    }
}

void PlaybackController::seekSeconds(double seconds) {
    cancelAnimationPreview(true);
    const double clampedSec = std::max(0.0, seconds);
    const auto sampleIdx = static_cast<std::int64_t>(
        std::llround(clampedSec * static_cast<double>(clock_.sampleRate())));
    seekTime(core::RationalTime::fromSamples(
        sampleIdx, static_cast<std::int64_t>(clock_.sampleRate())));
}

void PlaybackController::seekToNearestFrameSeconds(double seconds) {
    cancelAnimationPreview(true);
    const double clampedSec = std::max(0.0, seconds);
    core::Rational fps = core::kRate30;
    if (const auto snap = activeSequence()) {
        fps = snap->frameRate();
    }
    const auto frameIdx = static_cast<std::int64_t>(
        std::max<double>(0.0, std::llround(clampedSec * fps.toDouble())));
    seekTime(core::RationalTime::fromFrames(frameIdx, fps));
}

void PlaybackController::seekViewSeconds(double seconds) {
    cancelAnimationPreview(true);
    const double clampedSec = std::max(0.0, seconds);
    core::Rational fps = core::kRate30;
    if (const auto snap = activeSequence()) {
        fps = snap->frameRate();
    }
    const auto frameIdx = static_cast<std::int64_t>(
        std::max<double>(0.0, std::llround(clampedSec * fps.toDouble())));
    seekActive(core::RationalTime::fromFrames(frameIdx, fps));
}

void PlaybackController::seekTime(const core::RationalTime& targetTime) {
    cancelAnimationPreview(true);
    setSourceActive(false);
    seekActive(targetTime);
}

void PlaybackController::movePlayhead(const core::RationalTime& time) {
    cancelAnimationPreview(true);
    if (!sourceActive_) {
        seekActive(time);
        return;
    }
    parkedSample_.store(sampleIn(time), std::memory_order_release);
    Q_EMIT playheadChanged();
    submitFrame();
}

void PlaybackController::seekActive(const core::RationalTime& targetTime) {
    if (shutDown_) {
        return;
    }

    core::RationalTime clamped =
        (targetTime.value() < 0) ? core::RationalTime{0, targetTime.rate()} : targetTime;

    if (const auto snap = activeSequence()) {
        const core::RationalTime end = lastPosition(*snap);
        if (snap->totalDuration().value() > 0 && clamped > end) {
            clamped = end;
        }
    }

    clock_.seekSamples(sampleIn(clamped));
    lastWallTick_ = std::chrono::steady_clock::now();
    fractionalSampleCarry_ = 0.0;
    if (audioPrefetchWorker_) {
        audioPrefetchWorker_->notifyWake();
    }

    timeChanged();
    submitFrame();
}

void PlaybackController::seekToStart() {
    cancelAnimationPreview(true);
    seekActive(core::RationalTime::fromSamples(
        0, static_cast<std::int64_t>(clock_.sampleRate())));
}

void PlaybackController::seekToEnd() {
    cancelAnimationPreview(true);
    if (const auto snap = activeSequence()) {
        seekActive(snap->totalDuration());
    } else {
        seekToStart();
    }
}

void PlaybackController::stepFrames(int deltaFrames) {
    if (deltaFrames == 0) {
        return;
    }
    cancelAnimationPreview(true);
    if (clock_.isPlaying()) {
        pauseInternal();
    }

    core::Rational fps = core::kRate30;
    if (const auto snap = activeSequence()) {
        fps = snap->frameRate();
    }

    const std::int64_t curFrame = clock_.currentTime().toFrameIndex(fps, core::RoundingMode::Nearest);
    const std::int64_t nextFrame = std::max<std::int64_t>(0, curFrame + deltaFrames);
    seekActive(core::RationalTime::fromFrames(nextFrame, fps));
}

void PlaybackController::requestFrameRefresh() {
    refreshSerial_.fetch_add(1, std::memory_order_acq_rel);
    submitFrame();
}

void PlaybackController::submitFrame() {
    if (!shutDown_) {
        scrubCoalescer_.submit(sourceActive_ ? core::sourceMonitorSequenceId() : projectController_.activeSequenceId(),
                               clock_.currentTime());
    }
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

    if (const auto snap = activeSequence()) {
        const core::RationalTime dur = snap->totalDuration();
        if (clock_.rate() > 0 && dur.value() > 0 && clock_.currentTime() >= dur) {
            clock_.seekSamples(sampleIn(lastPosition(*snap)));
            pauseInternal();
            return;
        }
    }
    if (clock_.rate() < 0 && clock_.currentSample() <= 0) {
        pauseInternal();
        return;
    }

    timeChanged();
    requestPlaybackFrame();
}

void PlaybackController::requestPlaybackFrame() {
    if (frameInWork_.load(std::memory_order_acquire)) {
        frameWaiting_ = true;
        return;
    }
    frameWaiting_ = false;
    core::Rational fps = core::kRate30;
    if (const auto snap = activeSequence()) {
        fps = snap->frameRate();
    }
    // The export has one picture for each frame of the timeline, so the preview needs no more
    const std::int64_t frame = clock_.currentTime().toFrameIndex(fps, core::RoundingMode::Floor);
    if (frame == lastPlayedFrame_) {
        return;
    }
    if (autoQuality_ && clock_.rate() == 1) { // Faster than normal it skips frames anyway
        const std::int64_t advanced = lastPlayedFrame_ < 0 ? 0 : frame - lastPlayedFrame_;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const int level = adaptiveQuality_.onFrame(advanced, now);
        if (adaptiveLevel_.exchange(level, std::memory_order_acq_rel) != level) {
            Q_EMIT previewScaleChanged();
        }
    }
    lastPlayedFrame_ = frame;
    submitFrame();
}

void PlaybackController::updateSequenceMetadataFromSnapshot() {
    // Evict cached frames of any media asset whose effective input colour profile or per-clip
    // input colour setting changed.
    std::unordered_map<core::AssetId, core::InputColorProfile> currentProfiles;
    const auto& project = projectController_.project();
    const auto& assets = project.assets;
    currentProfiles.reserve(assets.size());
    for (const auto& [id, asset] : assets) {
        const core::InputColorProfile resolved = core::resolveAssetInputColorProfile(asset);
        currentProfiles.emplace(id, resolved);
        if (const auto prevIt = assetInputProfiles_.find(id);
            prevIt != assetInputProfiles_.end() && prevIt->second != resolved) {
            frameCache_.invalidateAsset(id);
        }
    }
    assetInputProfiles_ = std::move(currentProfiles);

    std::unordered_map<std::string, std::pair<core::AssetId, core::ClipInputColorSettings>>
        currentClipColors;
    for (const auto& [seqId, seq] : project.sequences) {
        for (const core::Track& track : seq.tracks) {
            for (const core::Clip& clip : track.clips) {
                const auto* ms = std::get_if<core::MediaClipSource>(&clip.source);
                if (ms == nullptr || ms->assetId.empty()) {
                    continue;
                }
                std::string key = seqId.value() + ":" + clip.id.value();
                if (const auto prevIt = clipInputColors_.find(key);
                    prevIt != clipInputColors_.end() &&
                    (prevIt->second.first != ms->assetId ||
                     prevIt->second.second != clip.inputColor)) {
                    frameCache_.invalidateAsset(prevIt->second.first);
                    if (ms->assetId != prevIt->second.first) {
                        frameCache_.invalidateAsset(ms->assetId);
                    }
                }
                currentClipColors.emplace(
                    std::move(key), std::make_pair(ms->assetId, clip.inputColor));
            }
        }
    }
    clipInputColors_ = std::move(currentClipColors);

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

namespace {

// The middle of the frame at this time. Some files round their time stamps, so that the frame begins
// a little after its start, and a source is marked by the frame that is seen.
[[nodiscard]] core::RationalTime middleOfFrame(const core::RationalTime& time, const core::Rational& fps) {
    return core::RationalTime{2 * time.toFrameIndex(fps, core::RoundingMode::Floor) + 1, core::Rational{fps.num * 2, fps.den}};
}

} // namespace

void PlaybackController::videoDecodeWorkerLoop(std::stop_token stopToken) {
    QPointer<PlaybackController> self(this);
    // How small the files may be decoded for a sequence. One for the timeline and one for the source.
    struct Shrinks {
        std::shared_ptr<const core::SequenceSnapshot> of;
        std::unordered_map<core::AssetId, int> files;
    };
    // 0 = timeline, 1 = source, 2 = color match reference, 3 = color match preview
    std::array<Shrinks, 4> shrinks;
    // One half of the double picture. The half that does not play is only made again when it changed.
    struct Half {
        std::shared_ptr<const core::SequenceSnapshot> of;
        core::RationalTime at;
        std::uint64_t serial = 0;
        render::PreviewEffects effects = render::PreviewEffects::Full;
        std::shared_ptr<const render::RenderFrameDescriptor> picture;
    };
    std::array<Half, 2> halves;

    while (!stopToken.stop_requested()) {
        // The published descriptor owns the paused picture independently of the decode cache.
        // Reclaim once on this worker, then sleep until the next request without polling.
        auto optReq = scrubCoalescer_.waitForLatest(stopToken, std::chrono::seconds(30));
        if (!optReq && !stopToken.stop_requested()) {
            if (clock_.isPlaying()) {
                continue;
            }
            decoderPool_.closeUnusedFor(std::chrono::milliseconds(0));
            frameCache_.clear();
            optReq = scrubCoalescer_.waitForLatest(stopToken);
        }
        if (!optReq.has_value() || stopToken.stop_requested()) {
            break;
        }

        const core::ScrubRequest& req = *optReq;
        frameInWork_.store(true, std::memory_order_release);
        const auto idle = [this](void*) { frameInWork_.store(false, std::memory_order_release); };
        const std::unique_ptr<void, decltype(idle)> whileWorking(this, idle);
        const auto snapshot = projectController_.snapshotPublisher().acquire();
        std::shared_ptr<const core::SequenceSnapshot> source;
        {
            const std::scoped_lock lock(sourceMutex_);
            source = source_;
        }
        const bool ofSource = req.sequenceId == core::sourceMonitorSequenceId();
        if (!snapshot || (ofSource && !source)) {
            continue;
        }
        const bool playingNow = clock_.isPlaying();
        const bool backwards = playingNow && clock_.rate() < 0;
        const auto effects = playingNow && fastPreview_.load()
                                 ? render::PreviewEffects::Fast : render::PreviewEffects::Full;
        const std::uint64_t serial = refreshSerial_.load(std::memory_order_acquire);

        const render::PreviewScale scale = effectivePreviewScale();
        const bool useProxies = proxiesEnabled_.load(std::memory_order_acquire);
        std::shared_ptr<ai::AlphaMatteCache> matteCache;
        {
            std::lock_guard<std::mutex> lock(matteCacheMutex_);
            matteCache = alphaMatteCache_;
        }
        std::shared_ptr<ai::ObjectRemovalCache> objRemovalCache;
        {
            std::lock_guard<std::mutex> lock(objectRemovalCacheMutex_);
            objRemovalCache = objectRemovalCache_;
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
        std::optional<ColorMatchMonitor> colorMatch;
        {
            std::lock_guard<std::mutex> lock(colorMatchMonitorMutex_);
            colorMatch = colorMatchMonitor_;
        }
        bool cancelledMidFrame = false;
        const Shrinks* shrink = nullptr;
        const auto shrinkFor = [&](const std::shared_ptr<const core::SequenceSnapshot>& of, std::size_t slot = 0) {
            const std::size_t idx = (slot > 0) ? slot : (of == source ? 1U : 0U);
            Shrinks& s = shrinks[std::min<std::size_t>(idx, shrinks.size() - 1U)];
            if (s.of != of) {
                s = {of, core::previewShrinks(*of)};
            }
            shrink = &s;
        };
        shrinkFor(snapshot);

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
            std::string variant = media::frameVariant(resolved);
            if (!resolved.isProxy) {
                // No more than the canvas can show: a 4K frame on a 1080p canvas needs a quarter of the memory
                if (const auto it = shrink->files.find(asset.id); it != shrink->files.end()) {
                    decodeOpts.shrink = it->second;
                    variant += "/" + std::to_string(it->second);
                }
            }
            auto decodedRes = decoderPool_.decodeCachedFrame(frameCache_,
                                                             asset.id,
                                                             resolved.path,
                                                             variant,
                                                             sourcePts,
                                                             reversePlaybackHint != backwards,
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

        const bool bypassObjRem = bypassObjectRemoval_.load(std::memory_order_acquire);
        std::optional<std::filesystem::path> cachedLamaPath;
        auto patchPreviewFrame =
            [&](const core::Clip& clip,
                const core::MediaAsset& asset,
                std::shared_ptr<const media::VideoFrame> frame)
            -> std::shared_ptr<const media::VideoFrame> {
            if (bypassObjRem || !objRemovalCache || !frame || !clip.objectRemoval.active()) {
                return frame;
            }
            const auto origResolved = sourceResolver_.resolve(
                asset, media::ResolveMode::Export, /*proxiesEnabled=*/false);
            if (origResolved.path.empty()) {
                return frame;
            }
            if (clip.objectRemoval.useLamaModel && !cachedLamaPath.has_value()) {
                cachedLamaPath = ai::findImageModels(
                                     ai::imageModelsDirectory(projectController_.appDataRoot()))
                                     .removal;
            }
            const std::filesystem::path emptyPath;
            const std::filesystem::path& lamaRef =
                (clip.objectRemoval.useLamaModel && cachedLamaPath.has_value())
                    ? *cachedLamaPath
                    : emptyPath;
            return objRemovalCache->applyCachedRemovalToFrame(
                clip.objectRemoval,
                origResolved.path,
                std::move(frame),
                /*allowPreviewDraft=*/true,
                lamaRef);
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
                        lookupPreviewMatte,
                        patchPreviewFrame));
            }
            if (!cancelledMidFrame && activeTrim->rightPane.hasFrame) {
                dual->rightFrame = std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(
                        *snapshot,
                        activeTrim->rightPane.timelineTime,
                        dualPaneScale,
                        decodePreviewFrame,
                        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                        lookupPreviewMatte,
                        patchPreviewFrame));
            }

            if (cancelledMidFrame || stopToken.stop_requested()) {
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(latestFrameMutex_);
                latestDualFrameDesc_ = std::move(dual);
            }
        } else if (colorMatch.has_value() && colorMatch->reference && colorMatch->preview && !ofSource) {
            const render::PreviewScale refScale =
                (colorMatch->reference->height() > 720) ? std::max(scale, render::PreviewScale::Half) : scale;
            const render::PreviewScale prevScale =
                (colorMatch->preview->height() > 720) ? std::max(scale, render::PreviewScale::Half) : scale;

            shrinkFor(colorMatch->reference, 2U);
            auto leftDesc = std::make_shared<render::RenderFrameDescriptor>(
                render::RenderGraphCompiler::compileWithHints(
                    *colorMatch->reference,
                    middleOfFrame(colorMatch->referenceTime, colorMatch->reference->frameRate()),
                    refScale,
                    decodePreviewFrame,
                    core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                    lookupPreviewMatte,
                    patchPreviewFrame));

            std::shared_ptr<render::RenderFrameDescriptor> rightDesc;
            if (!cancelledMidFrame) {
                bool playheadInsideTarget = false;
                for (const core::TimeRange& r : colorMatch->targetRanges) {
                    if (req.targetTime >= r.start() && req.targetTime < r.end()) {
                        playheadInsideTarget = true;
                        break;
                    }
                }
                const core::RationalTime rightTime =
                    playheadInsideTarget ? req.targetTime : colorMatch->fallbackPreviewTime;

                shrinkFor(colorMatch->preview, 3U);
                rightDesc = std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(
                        *colorMatch->preview,
                        rightTime,
                        prevScale,
                        decodePreviewFrame,
                        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                        lookupPreviewMatte,
                        patchPreviewFrame));
            }

            if (cancelledMidFrame || stopToken.stop_requested() || !rightDesc) {
                continue;
            }

            const std::uint32_t paneH = std::max(leftDesc->targetHeight, rightDesc->targetHeight);
            const double leftAspect =
                static_cast<double>(leftDesc->targetWidth) / std::max(1U, leftDesc->targetHeight);
            const double rightAspect =
                static_cast<double>(rightDesc->targetWidth) / std::max(1U, rightDesc->targetHeight);
            const double widest = std::max(leftAspect, rightAspect);

            auto dual = std::make_shared<render::DualRenderFrameDescriptor>();
            dual->targetWidth =
                std::max<std::uint32_t>(4U, static_cast<std::uint32_t>(std::lround(paneH * widest)) * 2U + 4U);
            dual->targetHeight = std::max<std::uint32_t>(2U, paneH);
            dual->clearColor = core::ColorRGBA{0.024f, 0.028f, 0.038f, 1.0f};
            dual->leftFrame = std::move(leftDesc);
            dual->rightFrame = rightDesc;

            std::lock_guard<std::mutex> lock(latestFrameMutex_);
            latestFrameDesc_ = std::move(rightDesc);
            latestDualFrameDesc_ = std::move(dual);
        } else if (source != nullptr && sideBySide_.load(std::memory_order_acquire)) {
            const std::array<std::shared_ptr<const core::SequenceSnapshot>, 2> sides{source, snapshot};
            const std::size_t playing = ofSource ? 0 : 1;
            for (std::size_t i = 0; i < sides.size() && !cancelledMidFrame; ++i) {
                const core::SequenceSnapshot& shown = *sides[i];
                const core::RationalTime at =
                    i == playing ? req.targetTime
                                 : core::RationalTime::fromSamples(parkedSample_.load(std::memory_order_acquire),
                                                                   static_cast<std::int64_t>(clock_.sampleRate()));
                Half& half = halves[i];
                const auto paneEffects = i == playing ? effects : render::PreviewEffects::Full;
                if (i != playing && half.picture && half.of == sides[i] && half.at == at &&
                    half.serial == serial && half.effects == paneEffects) {
                    continue;
                }
                shrinkFor(sides[i]);
                auto picture = std::make_shared<render::RenderFrameDescriptor>(render::RenderGraphCompiler::compileWithHints(
                    shown,
                    i == 0 ? middleOfFrame(at, shown.frameRate()) : at,
                    shown.height() > 720 ? std::max(scale, render::PreviewScale::Half) : scale,
                    decodePreviewFrame,
                    core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
                    lookupPreviewMatte,
                    patchPreviewFrame, paneEffects));
                if (!cancelledMidFrame) {
                    half = {sides[i], at, serial, paneEffects, std::move(picture)};
                }
            }
            if (cancelledMidFrame || stopToken.stop_requested()) {
                continue;
            }
            // Both halves are as wide as the wider picture needs
            const std::uint32_t paneH = std::max(halves[0].picture->targetHeight, halves[1].picture->targetHeight);
            double widest = 0.0;
            for (const Half& half : halves) {
                widest = std::max(widest, static_cast<double>(half.picture->targetWidth) / std::max(1U, half.picture->targetHeight));
            }
            auto dual = std::make_shared<render::DualRenderFrameDescriptor>();
            dual->targetWidth = static_cast<std::uint32_t>(std::lround(paneH * widest)) * 2U + 4U;
            dual->targetHeight = std::max(2U, paneH);
            dual->clearColor = core::ColorRGBA{0.024f, 0.028f, 0.038f, 1.0f};
            dual->leftFrame = halves[0].picture;
            dual->rightFrame = halves[1].picture;
            std::lock_guard<std::mutex> lock(latestFrameMutex_);
            latestFrameDesc_ = halves[playing].picture;
            latestDualFrameDesc_ = std::move(dual);
        } else if (cameras.has_value() && !ofSource) {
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
                                                                  lookupPreviewMatte,
                                                                  patchPreviewFrame, effects));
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
            const auto& shown = ofSource ? source : snapshot;
            shrinkFor(shown);
            halves = {};
            std::shared_ptr<const render::RenderFrameDescriptor> desc =
                playingNow && !ofSource ? renderedFrame(*snapshot, req, scale) : nullptr;
            if (desc == nullptr) {
                desc = std::make_shared<render::RenderFrameDescriptor>(
                    render::RenderGraphCompiler::compileWithHints(
                        *shown,
                        ofSource ? middleOfFrame(req.targetTime, shown->frameRate()) : req.targetTime,
                        scale,
                        decodePreviewFrame,
                        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f}, // Opaque black: the canvas background of the sequence
                        lookupPreviewMatte,
                        patchPreviewFrame, effects));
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
