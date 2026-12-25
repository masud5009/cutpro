#include "controllers/vfx_controller.h"

#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/commands/video_fx_commands.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QColor>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] QString colorToUpperHex(const core::ColorRGBA& c) {
    const QColor qc = QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f),
                                       std::clamp(c.g, 0.0f, 1.0f),
                                       std::clamp(c.b, 0.0f, 1.0f));
    return qc.name(QColor::HexRgb).toUpper();
}

void stripChromaKeyFromDescriptor(render::RenderFrameDescriptor& desc);

void stripChromaKeyFromLayer(render::LayerRenderItem& item) {
    item.chromaKey.reset();
    if (item.transitionPass) {
        auto tpCopy = std::make_shared<render::TransitionSubPass>(*item.transitionPass);
        for (auto& outL : tpCopy->outgoingLayers) {
            stripChromaKeyFromLayer(outL);
        }
        for (auto& inL : tpCopy->incomingLayers) {
            stripChromaKeyFromLayer(inL);
        }
        item.transitionPass = std::move(tpCopy);
    }
    if (item.nestedSequencePass) {
        auto nestedCopy =
            std::make_shared<render::RenderFrameDescriptor>(*item.nestedSequencePass);
        stripChromaKeyFromDescriptor(*nestedCopy);
        item.nestedSequencePass = std::move(nestedCopy);
    }
}

void stripChromaKeyFromDescriptor(render::RenderFrameDescriptor& desc) {
    for (auto& layer : desc.layers) {
        stripChromaKeyFromLayer(layer);
    }
}

} // namespace

VfxController::VfxController(ProjectController& projectController,
                             MediaBinModel& mediaBinModel,
                             PlaybackController& playbackController,
                             TimelineController& timelineController,
                             QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      playbackController_(playbackController),
      timelineController_(timelineController),
      sourceResolver_(mediaBinModel.proxyDiskCache()) {
    connect(&playbackController_,
            &PlaybackController::playbackStateChanged,
            this,
            [this](bool playing) {
                sceneDetector_.setPlaybackActive(playing);
                videoStabilizer_.setPlaybackActive(playing);
                if ((isDetectingScenes_ || isStabilizing_) && isPausedForPlayback_ != playing) {
                    isPausedForPlayback_ = playing;
                    Q_EMIT vfxStateChanged();
                }
            });

    connect(&timelineController_, &TimelineController::selectionChanged, this, [this]() {
        if (eyedropperActive_ && findSelectedVisualClip().clip == nullptr) {
            eyedropperActive_ = false;
            Q_EMIT eyedropperChanged();
        }
        Q_EMIT vfxStateChanged();
    });

    connect(&playbackController_,
            &PlaybackController::playheadChanged,
            this,
            [this]() {
                if (!hasSelectedVisualClip()) {
                    Q_EMIT vfxStateChanged();
                }
            });

    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        Q_EMIT vfxStateChanged();
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        cancelSceneDetection();
        cancelStabilization();
        if (eyedropperActive_) {
            eyedropperActive_ = false;
            Q_EMIT eyedropperChanged();
        }
        lastDetectedCutCount_ = 0;
        vfxStatusText_.clear();
        Q_EMIT vfxStateChanged();
    });
}

VfxController::~VfxController() {
    shutdown();
}

void VfxController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    sceneDetector_.cancelAsync();
    videoStabilizer_.cancelAsync();
    sceneDetector_.waitForIdle();
    videoStabilizer_.waitForIdle();
    isDetectingScenes_ = false;
    isStabilizing_ = false;
    eyedropperCompositor_.reset();
    eyedropperTexPool_.reset();
    eyedropperRhi_.reset();
    eyedropperDecoderPool_.clear();
    eyedropperFrameCache_.clear();
}

VfxController::SelectedMediaClipContext VfxController::findSelectedVisualClip() const {
    const QString selId = timelineController_.selectedClipId();
    const core::Sequence* seq = projectController_.activeSequence();
    if (selId.isEmpty() || seq == nullptr) {
        return {};
    }
    const core::ClipId cid{selId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.type == core::TrackType::Audio) {
            continue;
        }
        for (const core::Clip& c : t.clips) {
            if (c.id == cid) {
                const core::MediaAsset* assetPtr = nullptr;
                if (const auto* ms = std::get_if<core::MediaClipSource>(&c.source)) {
                    const auto it = projectController_.project().assets.find(ms->assetId);
                    if (it != projectController_.project().assets.end()) {
                        assetPtr = &it->second;
                    }
                }
                return SelectedMediaClipContext{seq, &t, &c, assetPtr};
            }
        }
    }
    return {};
}

VfxController::SelectedMediaClipContext VfxController::findSelectedMediaClip() const {
    auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.asset == nullptr ||
        !ctx.asset->video.has_value() || ctx.asset->kind == core::MediaKind::Image ||
        ctx.clip->timeRemap.isFreezeFrame()) {
        return {};
    }
    return ctx;
}

bool VfxController::ensureEyedropperRhi() {
    if (eyedropperCompositor_) {
        return true;
    }
    auto rhiRes = render::RhiContext::createOffscreen();
    if (!rhiRes) {
        return false;
    }
    eyedropperRhi_ = std::move(rhiRes.value());
    eyedropperTexPool_ =
        std::make_unique<render::TexturePool>(eyedropperRhi_->rhi(), 48ULL * 1024ULL * 1024ULL);
    eyedropperCompositor_ =
        std::make_unique<render::Compositor>(*eyedropperRhi_, *eyedropperTexPool_);
    return true;
}

void VfxController::setEyedropperActive(bool active) {
    if (active && findSelectedVisualClip().clip == nullptr) {
        return;
    }
    if (eyedropperActive_ == active) {
        return;
    }
    eyedropperActive_ = active;
    Q_EMIT eyedropperChanged();
}

std::optional<core::ColorRGBA> VfxController::samplePreKeyCanvasColorUv(double u01, double v01) {
    if (!ensureEyedropperRhi()) {
        vfxStatusText_ = QStringLiteral("Eyedropper failed to initialize offscreen RHI.");
        return std::nullopt;
    }

    constexpr std::uint32_t kSampleW = 320;
    constexpr std::uint32_t kSampleH = 180;

    // Always compile from the live `SequenceSnapshot` at `currentTime()` so picking immediately
    // after seeking or adding a clip never reads a stale pre-edit frame!
    const auto snap = projectController_.snapshotPublisher().acquire();
    if (!snap) {
        vfxStatusText_ = QStringLiteral("No active sequence snapshot for eyedropper.");
        return std::nullopt;
    }

    const bool useProxies = playbackController_.proxiesEnabled();
    auto lookup = [&](const core::MediaAsset& asset,
                      const core::RationalTime& pts,
                      bool revHint) -> std::shared_ptr<const media::VideoFrame> {
        const auto resolved =
            sourceResolver_.resolve(asset, media::ResolveMode::Preview, useProxies);
        media::VideoDecoderOptions opts;
        opts.hwMode = media::HwAccelMode::Auto;
        opts.allowSoftwareFallback = true;
        auto res = eyedropperDecoderPool_.decodeCachedFrame(eyedropperFrameCache_,
                                                            asset.id,
                                                            resolved.path,
                                                            media::frameVariant(resolved),
                                                            pts,
                                                            revHint,
                                                            opts);
        return res ? res.value() : nullptr;
    };

    render::RenderFrameDescriptor sampleDesc =
        render::RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap,
            playbackController_.currentTime(),
            kSampleW,
            kSampleH,
            lookup,
            snap->background().solidColor);

    // Strip existing Chroma Key passes so re-picking on an already-keyed clip samples the true
    // underlying green/blue screen color instead of the background track!
    stripChromaKeyFromDescriptor(sampleDesc);

    auto rbRes = eyedropperCompositor_->renderToRgba8(sampleDesc);
    if (!rbRes || rbRes.value().width == 0 || rbRes.value().height == 0) {
        vfxStatusText_ = rbRes ? QStringLiteral("Eyedropper readback returned empty frame.")
                               : QString::fromStdString(rbRes.error().message);
        return std::nullopt;
    }

    const auto& frame = rbRes.value();
    const double cu = std::clamp(u01, 0.0, 1.0);
    const double cv = std::clamp(v01, 0.0, 1.0);
    const int cx = std::clamp(static_cast<int>( std::llround(cu * (frame.width - 1U)) ),
                              0,
                              static_cast<int>(frame.width) - 1);
    const int cy = std::clamp(static_cast<int>( std::llround(cv * (frame.height - 1U)) ),
                              0,
                              static_cast<int>(frame.height) - 1);

    // Average a compact 3x3 neighborhood to reject single-pixel camera sensor grain.
    double sumR = 0.0;
    double sumG = 0.0;
    double sumB = 0.0;
    int count = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        const int py = std::clamp(cy + dy, 0, static_cast<int>(frame.height) - 1);
        for (int dx = -1; dx <= 1; ++dx) {
            const int px = std::clamp(cx + dx, 0, static_cast<int>(frame.width) - 1);
            const auto pix = frame.pixelAt(static_cast<std::uint32_t>(px),
                                           static_cast<std::uint32_t>(py));
            sumR += static_cast<double>(pix[0]) / 255.0;
            sumG += static_cast<double>(pix[1]) / 255.0;
            sumB += static_cast<double>(pix[2]) / 255.0;
            ++count;
        }
    }
    if (count <= 0) {
        return std::nullopt;
    }
    return core::ColorRGBA{
        static_cast<float>(sumR / count),
        static_cast<float>(sumG / count),
        static_cast<float>(sumB / count),
        1.0f,
    };
}

QString VfxController::sampleViewportHexAtNormalizedUv(double u01, double v01) {
    const auto sampled = samplePreKeyCanvasColorUv(u01, v01);
    if (!sampled.has_value()) {
        return eyedropperHoverHex_;
    }
    const QString hex = colorToUpperHex(*sampled);
    if (eyedropperHoverHex_ != hex) {
        eyedropperHoverHex_ = hex;
        Q_EMIT eyedropperChanged();
    }
    return hex;
}

QString VfxController::sampleViewportHexAt(double vx,
                                           double vy,
                                           double viewportW,
                                           double viewportH,
                                           double marginPx) {
    const float seqAspect =
        std::max(0.2f, static_cast<float>(playbackController_.sequenceAspectRatio()));
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));
    const double u = (vx - canvasRect.x) / std::max(1.0, static_cast<double>(canvasRect.width));
    const double v = (vy - canvasRect.y) / std::max(1.0, static_cast<double>(canvasRect.height));
    return sampleViewportHexAtNormalizedUv(u, v);
}

bool VfxController::pickChromaKeyAtNormalizedUv(double u01, double v01) {
    const auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        std::holds_alternative<core::AdjustmentLayerSource>(ctx.clip->source)) {
        return false;
    }

    const auto sampled = samplePreKeyCanvasColorUv(u01, v01);
    if (!sampled.has_value()) {
        return false;
    }

    eyedropperHoverHex_ = colorToUpperHex(*sampled);
    eyedropperActive_ = false;
    Q_EMIT eyedropperChanged();

    core::Clip updated = *ctx.clip;
    core::ChromaKeySettings ck =
        core::VfxEffectCatalog::evaluateChromaKey(
            updated, core::RationalTime{0, core::kRate30})
            .value_or(core::ChromaKeySettings{});
    ck.enabled = true;
    ck.keyColor = *sampled;
    core::VfxEffectCatalog::setOrUpdateChromaKey(updated, ck);

    const core::ClipId targetClipId = updated.id;
    return projectController_.executeCommand(
        std::make_unique<core::ModifyClipPropertiesCommand>(
            projectController_.activeSequenceId(),
            targetClipId,
            std::move(updated),
            std::string{},
            "Pick Chroma Key Color"));
}

bool VfxController::pickChromaKeyFromViewport(double vx,
                                              double vy,
                                              double viewportW,
                                              double viewportH,
                                              double marginPx) {
    const float seqAspect =
        std::max(0.2f, static_cast<float>(playbackController_.sequenceAspectRatio()));
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));
    const double u = (vx - canvasRect.x) / std::max(1.0, static_cast<double>(canvasRect.width));
    const double v = (vy - canvasRect.y) / std::max(1.0, static_cast<double>(canvasRect.height));
    return pickChromaKeyAtNormalizedUv(u, v);
}

// ============================================================================
// Off-Thread Scene Detection (`SceneDetector` + `AutoSplitScenesCommand`)
// ============================================================================

bool VfxController::canDetectScenes() const {
    const auto ctx = findSelectedMediaClip();
    return ctx.clip != nullptr && ctx.track != nullptr && !ctx.track->locked && !isDetectingScenes_;
}

void VfxController::setSceneThreshold(double threshold) {
    const double clamped = std::clamp(threshold, 0.08, 0.85);
    if (std::abs(sceneThreshold_ - clamped) < 1e-4) {
        return;
    }
    sceneThreshold_ = clamped;
    Q_EMIT vfxStateChanged();
}

bool VfxController::detectAndSplitScenesOnSelectedClip() {
    if (isDetectingScenes_) {
        return false;
    }
    const auto ctx = findSelectedMediaClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.sequence == nullptr || ctx.asset == nullptr) {
        return false;
    }

    const core::SequenceId seqId = ctx.sequence->id;
    const core::ClipId clipId = ctx.clip->id;
    const core::Rational seqFps = ctx.sequence->frameRate;
    const core::TimeRange srcRange = core::computeRequiredMatteSourceSpan(*ctx.clip);
    const auto resolved = sourceResolver_.resolve(
        *ctx.asset, media::ResolveMode::Preview, playbackController_.proxiesEnabled());
    if (resolved.path.empty()) {
        return false;
    }

    ai::SceneDetectOptions opts;
    opts.threshold = static_cast<float>(sceneThreshold_);
    opts.minSceneDuration = core::RationalTime{8, core::Rational{30, 1}};
    opts.sourceRange = srcRange;

    isDetectingScenes_ = true;
    sceneDetectProgress_ = 0.0;
    isPausedForPlayback_ = playbackController_.isPlaying();
    vfxStatusText_ = QStringLiteral("Scanning clip luminance for scene cuts...");
    Q_EMIT vfxStateChanged();

    QPointer<VfxController> self(this);
    const bool started = sceneDetector_.startAsync(
        resolved.path,
        ctx.asset->duration,
        opts,
        [self](const ai::SceneDetectProgress& prog) {
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, prog]() {
                    if (!self || !self->isDetectingScenes_) return;
                    self->sceneDetectProgress_ = prog.progress01;
                    self->isPausedForPlayback_ = prog.pausedForPlayback;
                    self->vfxStatusText_ =
                        QStringLiteral("Scanning scenes (%1%) — %2 cut(s) found...")
                            .arg(static_cast<int>(std::llround(prog.progress01 * 100.0)))
                            .arg(prog.detectedCuts);
                    Q_EMIT self->vfxStateChanged();
                },
                Qt::QueuedConnection);
        },
        [self, seqId, clipId, seqFps](core::Result<ai::SceneDetectResult> res) {
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, seqId, clipId, seqFps, res = std::move(res)]() mutable {
                    if (!self) return;
                    self->isDetectingScenes_ = false;
                    self->isPausedForPlayback_ = false;
                    self->sceneDetectProgress_ = 1.0;

                    if (!res.hasValue()) {
                        self->vfxStatusText_ = QString::fromStdString(res.error().message);
                        Q_EMIT self->vfxStateChanged();
                        return;
                    }

                    const auto seqIt = self->projectController_.project().sequences.find(seqId);
                    const core::Clip* liveClip = nullptr;
                    if (seqIt != self->projectController_.project().sequences.end()) {
                        for (const core::Track& t : seqIt->second.tracks) {
                            for (const core::Clip& c : t.clips) {
                                if (c.id == clipId) {
                                    liveClip = &c;
                                    break;
                                }
                            }
                            if (liveClip != nullptr) break;
                        }
                    }

                    if (liveClip == nullptr) {
                        self->vfxStatusText_ = QStringLiteral("Target clip changed during scan.");
                        Q_EMIT self->vfxStateChanged();
                        return;
                    }

                    std::vector<core::RationalTime> timelineCuts;
                    for (const auto& cut : res.value().cuts) {
                        const core::RationalTime localCut =
                            liveClip->mapSourceTimeToClipTime(cut.sourcePts)
                                .rescaledTo(seqFps, core::RoundingMode::Nearest);
                        if (localCut.value() > 0 && localCut < liveClip->duration) {
                            timelineCuts.push_back(liveClip->timelineStart + localCut);
                        }
                    }

                    if (timelineCuts.empty()) {
                        self->lastDetectedCutCount_ = 0;
                        self->vfxStatusText_ = QStringLiteral("No scene cuts detected in clip.");
                        Q_EMIT self->vfxStateChanged();
                        return;
                    }

                    std::size_t appliedCuts = 0;
                    const bool splitLinked = self->timelineController_.linkedSelectionEnabled();
                    (void)self->projectController_.executeCommand(
                        std::make_unique<core::AutoSplitScenesCommand>(
                            seqId, clipId, std::move(timelineCuts), splitLinked, &appliedCuts));
                    self->lastDetectedCutCount_ = static_cast<int>(appliedCuts);
                    self->vfxStatusText_ =
                        QStringLiteral("Split clip into %1 scene(s) (%2 cut(s)).")
                            .arg(appliedCuts + 1U)
                            .arg(appliedCuts);
                    Q_EMIT self->vfxStateChanged();
                },
                Qt::QueuedConnection);
        });

    if (!started) {
        isDetectingScenes_ = false;
        vfxStatusText_ = QStringLiteral("Failed to launch scene detector.");
        Q_EMIT vfxStateChanged();
    }
    return started;
}

bool VfxController::insertAndDetectScenesForAsset(const QString& assetId) {
    if (assetId.isEmpty() || isDetectingScenes_) {
        return false;
    }
    if (!timelineController_.addAssetToTimeline(assetId, QString(), -1.0)) {
        return false;
    }
    // Ensure a visual video clip referencing `assetId` is selected before scanning
    if (findSelectedMediaClip().clip == nullptr) {
        if (const core::Sequence* seq = projectController_.activeSequence()) {
            const core::AssetId targetAid{assetId.toStdString()};
            for (const core::Track& t : seq->tracks) {
                if (t.type == core::TrackType::Audio) continue;
                for (auto it = t.clips.rbegin(); it != t.clips.rend(); ++it) {
                    if (const auto* ms = std::get_if<core::MediaClipSource>(&it->source);
                        ms != nullptr && ms->assetId == targetAid) {
                        timelineController_.selectClip(QString::fromStdString(it->id.value()));
                        break;
                    }
                }
            }
        }
    }
    return detectAndSplitScenesOnSelectedClip();
}

void VfxController::cancelSceneDetection() {
    sceneDetector_.cancelAsync();
    sceneDetector_.waitForIdle();
    if (isDetectingScenes_) {
        isDetectingScenes_ = false;
        isPausedForPlayback_ = false;
        vfxStatusText_ = QStringLiteral("Scene detection cancelled.");
        Q_EMIT vfxStateChanged();
    }
}

// ============================================================================
// Off-Thread Video Stabilization (`VideoStabilizer` + `SetClipStabilizationCommand`)
// ============================================================================

bool VfxController::canStabilizeClip() const {
    const auto ctx = findSelectedMediaClip();
    return ctx.clip != nullptr && ctx.track != nullptr && !ctx.track->locked && !isStabilizing_;
}

bool VfxController::clipStabilized() const {
    const auto ctx = findSelectedMediaClip();
    return ctx.clip != nullptr && ctx.clip->stabilization.enabled &&
           ctx.clip->stabilization.hasTrajectory();
}

bool VfxController::clipHasStabilizationData() const {
    const auto ctx = findSelectedMediaClip();
    return ctx.clip != nullptr && ctx.clip->stabilization.hasTrajectory();
}

bool VfxController::commitStabilizationMutation(
    const std::string& mergeKey,
    const std::string& desc,
    const std::function<void(core::StabilizationSettings&)>& mutator) {
    const auto ctx = findSelectedMediaClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked) {
        return false;
    }
    core::StabilizationSettings copy = ctx.clip->stabilization;
    mutator(copy);
    if (copy == ctx.clip->stabilization) {
        return false;
    }
    return projectController_.executeCommand(std::make_unique<core::SetClipStabilizationCommand>(
        projectController_.activeSequenceId(), ctx.clip->id, std::move(copy), mergeKey, desc));
}

void VfxController::setClipStabilized(bool enabled) {
    const auto ctx = findSelectedMediaClip();
    if (ctx.clip == nullptr) {
        return;
    }
    if (enabled && !ctx.clip->stabilization.hasTrajectory()) {
        (void)analyzeAndStabilizeSelectedClip();
        return;
    }
    (void)commitStabilizationMutation(
        std::string{},
        enabled ? "Enable Video Stabilization" : "Disable Video Stabilization",
        [enabled](core::StabilizationSettings& st) { st.enabled = enabled; });
}

double VfxController::stabilizationSmoothness() const {
    const auto ctx = findSelectedMediaClip();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->stabilization.smoothness) : 0.50;
}

void VfxController::setStabilizationSmoothness(double smoothness01) {
    const float clamped = static_cast<float>(std::clamp(smoothness01, 0.0, 1.0));
    const std::string mergeKey = "stab.smooth." + std::to_string(stabDragEpoch_);
    (void)commitStabilizationMutation(
        mergeKey, "Adjust Stabilization Smoothness", [clamped](core::StabilizationSettings& st) {
            st.smoothness = clamped;
        });
}

double VfxController::stabilizationMaxCrop() const {
    const auto ctx = findSelectedMediaClip();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->stabilization.maxAutoCrop) : 0.20;
}

void VfxController::setStabilizationMaxCrop(double maxCrop) {
    const float clamped = static_cast<float>(std::clamp(maxCrop, 0.0, 0.35));
    const std::string mergeKey = "stab.crop." + std::to_string(stabDragEpoch_);
    (void)commitStabilizationMutation(
        mergeKey, "Adjust Stabilization Auto-Crop", [clamped](core::StabilizationSettings& st) {
            st.maxAutoCrop = clamped;
        });
}

bool VfxController::stabilizationEdgeMirror() const {
    const auto ctx = findSelectedMediaClip();
    return ctx.clip != nullptr && ctx.clip->stabilization.edgeMirrorPadding;
}

void VfxController::setStabilizationEdgeMirror(bool mirror) {
    (void)commitStabilizationMutation(
        std::string{}, "Toggle Stabilization Edge Mirror", [mirror](core::StabilizationSettings& st) {
            st.edgeMirrorPadding = mirror;
        });
}

bool VfxController::analyzeAndStabilizeSelectedClip() {
    if (isStabilizing_) {
        return false;
    }
    const auto ctx = findSelectedMediaClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.sequence == nullptr || ctx.asset == nullptr) {
        return false;
    }

    const core::SequenceId seqId = ctx.sequence->id;
    const core::ClipId clipId = ctx.clip->id;
    const auto resolved = sourceResolver_.resolve(
        *ctx.asset, media::ResolveMode::Preview, playbackController_.proxiesEnabled());
    if (resolved.path.empty()) {
        return false;
    }

    ai::StabilizeAnalyzeRequest req;
    req.mediaPath = resolved.path;
    req.sourceSpan = core::computeRequiredMatteSourceSpan(*ctx.clip);
    req.smoothness = ctx.clip->stabilization.smoothness;
    req.maxAutoCrop = ctx.clip->stabilization.maxAutoCrop;
    req.edgeMirrorPadding = ctx.clip->stabilization.edgeMirrorPadding;
    const auto [fileSizeSnap, mtimeSnap] = core::captureMediaFileSignature(ctx.asset->filePath);

    isStabilizing_ = true;
    stabilizeProgress_ = 0.0;
    isPausedForPlayback_ = playbackController_.isPlaying();
    vfxStatusText_ = QStringLiteral("Tracking 4-DOF camera shake...");
    Q_EMIT vfxStateChanged();

    QPointer<VfxController> self(this);
    const bool started = videoStabilizer_.startAsync(
        std::move(req),
        [self](const ai::StabilizeAnalyzeProgress& prog) {
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, prog]() {
                    if (!self || !self->isStabilizing_) return;
                    self->stabilizeProgress_ = prog.progress01;
                    self->isPausedForPlayback_ = prog.pausedForPlayback;
                    self->vfxStatusText_ =
                        QStringLiteral("Stabilizing camera (%1%) — %2 frames tracked...")
                            .arg(static_cast<int>(std::llround(prog.progress01 * 100.0)))
                            .arg(prog.processedFrames);
                    Q_EMIT self->vfxStateChanged();
                },
                Qt::QueuedConnection);
        },
        [self, seqId, clipId, fileSizeSnap, mtimeSnap](
            core::Result<core::StabilizationSettings> res) {
            if (!self) return;
            QMetaObject::invokeMethod(
                self,
                [self, seqId, clipId, fileSizeSnap, mtimeSnap, res = std::move(res)]() mutable {
                    if (!self) return;
                    self->isStabilizing_ = false;
                    self->isPausedForPlayback_ = false;
                    self->stabilizeProgress_ = 1.0;

                    if (!res.hasValue()) {
                        self->vfxStatusText_ = QString::fromStdString(res.error().message);
                        Q_EMIT self->vfxStateChanged();
                        return;
                    }

                    core::StabilizationSettings nextStab = std::move(res.value());
                    nextStab.sourceFileSizeSnapshot = fileSizeSnap;
                    nextStab.sourceLastWriteTicksSnapshot = mtimeSnap;

                    // Preserve any live Smoothness / Crop / EdgeMirror tweaks made while tracking!
                    const auto seqIt = self->projectController_.project().sequences.find(seqId);
                    if (seqIt != self->projectController_.project().sequences.end()) {
                        for (const core::Track& t : seqIt->second.tracks) {
                            for (const core::Clip& c : t.clips) {
                                if (c.id == clipId) {
                                    nextStab.smoothness = c.stabilization.smoothness;
                                    nextStab.maxAutoCrop = c.stabilization.maxAutoCrop;
                                    nextStab.edgeMirrorPadding = c.stabilization.edgeMirrorPadding;
                                }
                            }
                        }
                    }

                    const std::size_t sampleCount = nextStab.samples.size();
                    (void)self->projectController_.executeCommand(
                        std::make_unique<core::SetClipStabilizationCommand>(
                            seqId, clipId, std::move(nextStab), std::string{}, "Stabilize Clip"));
                    self->vfxStatusText_ =
                        QStringLiteral("Clip stabilized (%1 frames smoothed).")
                            .arg(sampleCount);
                    Q_EMIT self->vfxStateChanged();
                },
                Qt::QueuedConnection);
        });

    if (!started) {
        isStabilizing_ = false;
        vfxStatusText_ = QStringLiteral("Failed to start video stabilizer.");
        Q_EMIT vfxStateChanged();
    }
    return started;
}

void VfxController::cancelStabilization() {
    videoStabilizer_.cancelAsync();
    videoStabilizer_.waitForIdle();
    if (isStabilizing_) {
        isStabilizing_ = false;
        isPausedForPlayback_ = false;
        vfxStatusText_ = QStringLiteral("Video stabilization cancelled.");
        Q_EMIT vfxStateChanged();
    }
}

bool VfxController::clearStabilizationOnSelectedClip() {
    return commitStabilizationMutation(
        std::string{}, "Remove Video Stabilization", [](core::StabilizationSettings& st) {
            st = core::StabilizationSettings{};
        });
}

void VfxController::beginStabilizationDrag() {
    ++stabDragEpoch_;
}

void VfxController::endStabilizationDrag() {
    ++stabDragEpoch_;
}

// ============================================================================
// Procedural GPU Video FX Catalog & Stack (`cutpro.video_fx`)
// ============================================================================

VfxController::SelectedMediaClipContext VfxController::findPlayheadVisualClipFallback() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }
    const core::RationalTime playhead =
        playbackController_.currentTime().rescaledTo(seq->frameRate);
    // Search top-to-bottom across unlocked visual tracks (`tracks` are ordered bottom-to-top)
    for (auto it = seq->tracks.rbegin(); it != seq->tracks.rend(); ++it) {
        const core::Track& t = *it;
        if (t.type == core::TrackType::Audio || t.locked || !t.visible || t.muted) {
            continue;
        }
        for (const core::Clip& c : t.clips) {
            if (c.enabled && c.timelineRange().contains(playhead)) {
                return SelectedMediaClipContext{seq, &t, &c, nullptr};
            }
        }
    }
    return {};
}

QVariantList VfxController::videoFxCategories() const {
    return {
        QStringLiteral("All"),
        QStringLiteral("Trending"),
        QStringLiteral("Glitch"),
        QStringLiteral("Blur"),
        QStringLiteral("Glow"),
        QStringLiteral("Motion"),
        QStringLiteral("Distort"),
        QStringLiteral("Retro"),
        QStringLiteral("Particles"),
        QStringLiteral("Cinematic"),
    };
}

void VfxController::setVideoFxCategoryFilter(const QString& category) {
    const QString clean = category.trimmed().isEmpty() ? QStringLiteral("All") : category.trimmed();
    if (videoFxCategoryFilter_ == clean) {
        return;
    }
    videoFxCategoryFilter_ = clean;
    Q_EMIT videoFxCatalogFilterChanged();
}

void VfxController::setVideoFxSearchQuery(const QString& query) {
    if (videoFxSearchQuery_ == query) {
        return;
    }
    videoFxSearchQuery_ = query;
    Q_EMIT videoFxCatalogFilterChanged();
}

QVariantList VfxController::queryVideoFx(const QString& category, const QString& query) const {
    const auto matches = core::VideoFxCatalog::filterEffects(category.toStdString(),
                                                             query.toStdString());
    QVariantList out;
    out.reserve(static_cast<qsizetype>(matches.size()));
    for (const core::VideoFxSpec* spec : matches) {
        if (spec == nullptr) {
            continue;
        }
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(spec->id));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec->displayName));
        m.insert(QStringLiteral("category"),
                 QString::fromStdString(core::VideoFxCatalog::categoryName(spec->category)));
        m.insert(QStringLiteral("isTrending"), spec->isTrending);
        m.insert(QStringLiteral("defaultIntensity"), static_cast<double>(spec->defaultIntensity));
        m.insert(QStringLiteral("defaultSpeed"), static_cast<double>(spec->defaultSpeed));
        m.insert(QStringLiteral("paramALabel"), QString::fromStdString(spec->paramALabel));
        m.insert(QStringLiteral("defaultParamA"), static_cast<double>(spec->defaultParamA));
        m.insert(QStringLiteral("paramBLabel"), QString::fromStdString(spec->paramBLabel));
        m.insert(QStringLiteral("defaultParamB"), static_cast<double>(spec->defaultParamB));
        m.insert(QStringLiteral("gradientStart"), QString::fromStdString(spec->gradientStartHex));
        m.insert(QStringLiteral("gradientEnd"), QString::fromStdString(spec->gradientEndHex));
        m.insert(QStringLiteral("accentHex"), colorToUpperHex(spec->accentColor));
        out.push_back(std::move(m));
    }
    return out;
}

QVariantList VfxController::filteredVideoFx() const {
    return queryVideoFx(videoFxCategoryFilter_, videoFxSearchQuery_);
}

bool VfxController::hasSelectedVisualClip() const {
    const auto ctx = findSelectedVisualClip();
    return ctx.clip != nullptr && ctx.track != nullptr && !ctx.track->locked;
}

bool VfxController::canApplyVideoFx() const {
    if (hasSelectedVisualClip()) {
        return true;
    }
    return findPlayheadVisualClipFallback().clip != nullptr;
}

QVariantList VfxController::activeClipVideoFxStack() const {
    const auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr || ctx.sequence == nullptr) {
        return {};
    }
    const core::RationalTime playhead =
        playbackController_.currentTime().rescaledTo(ctx.sequence->frameRate);
    const core::RationalTime rawLocal = playhead - ctx.clip->timelineStart;
    const core::RationalTime zeroLocal{0, ctx.clip->duration.rate()};
    const core::RationalTime evalTime =
        (rawLocal < zeroLocal) ? zeroLocal
                               : ((rawLocal > ctx.clip->duration) ? ctx.clip->duration : rawLocal);

    const auto items = core::VideoFxCatalog::listClipVideoFx(*ctx.clip, evalTime);
    QVariantList out;
    out.reserve(static_cast<qsizetype>(items.size()));
    const int total = static_cast<int>(items.size());

    for (int i = 0; i < total; ++i) {
        const core::VideoFxInstanceSettings& st = items[static_cast<std::size_t>(i)];
        const core::VideoFxSpec* spec = core::VideoFxCatalog::findEffect(st.fxId);
        QVariantMap m;
        m.insert(QStringLiteral("instanceId"), QString::fromStdString(st.instanceId.value()));
        m.insert(QStringLiteral("fxId"), QString::fromStdString(st.fxId));
        m.insert(QStringLiteral("name"),
                 spec != nullptr ? QString::fromStdString(spec->displayName)
                                 : QString::fromStdString(st.fxId));
        m.insert(QStringLiteral("category"),
                 spec != nullptr
                     ? QString::fromStdString(core::VideoFxCatalog::categoryName(spec->category))
                     : QStringLiteral("FX"));
        m.insert(QStringLiteral("enabled"), st.enabled);
        m.insert(QStringLiteral("intensity"), static_cast<double>(st.intensity));
        m.insert(QStringLiteral("defaultIntensity"),
                 static_cast<double>(spec != nullptr ? spec->defaultIntensity : 0.65f));
        m.insert(QStringLiteral("speed"), static_cast<double>(st.speed));
        m.insert(QStringLiteral("defaultSpeed"),
                 static_cast<double>(spec != nullptr ? spec->defaultSpeed : 1.0f));
        m.insert(QStringLiteral("paramALabel"),
                 spec != nullptr ? QString::fromStdString(spec->paramALabel)
                                 : QStringLiteral("Param A"));
        m.insert(QStringLiteral("paramA"), static_cast<double>(st.paramA));
        m.insert(QStringLiteral("defaultParamA"),
                 static_cast<double>(spec != nullptr ? spec->defaultParamA : 0.50f));
        m.insert(QStringLiteral("paramBLabel"),
                 spec != nullptr ? QString::fromStdString(spec->paramBLabel)
                                 : QStringLiteral("Param B"));
        m.insert(QStringLiteral("paramB"), static_cast<double>(st.paramB));
        m.insert(QStringLiteral("defaultParamB"),
                 static_cast<double>(spec != nullptr ? spec->defaultParamB : 0.50f));
        m.insert(QStringLiteral("stackIndex"), i);
        m.insert(QStringLiteral("canMoveUp"), i > 0);
        m.insert(QStringLiteral("canMoveDown"), i + 1 < total);
        out.push_back(std::move(m));
    }
    return out;
}

int VfxController::activeClipVideoFxCount() const {
    const auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr) {
        return 0;
    }
    return static_cast<int>(core::VideoFxCatalog::listClipVideoFx(*ctx.clip).size());
}

QString VfxController::addVideoFx(const QString& fxId) {
    if (fxId.trimmed().isEmpty()) {
        return {};
    }
    auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked) {
        ctx = findPlayheadVisualClipFallback();
        if (ctx.clip != nullptr) {
            timelineController_.selectClip(QString::fromStdString(ctx.clip->id.value()));
        }
    }
    if (ctx.sequence == nullptr || ctx.clip == nullptr || ctx.track == nullptr ||
        ctx.track->locked) {
        return {};
    }

    const core::SequenceId seqId = ctx.sequence->id;
    const core::ClipId clipId = ctx.clip->id;
    core::EffectId createdId;
    const bool ok = projectController_.executeCommand(
        std::make_unique<core::AddVideoFxCommand>(
            seqId, clipId, fxId.trimmed().toStdString(), &createdId));
    if (!ok || createdId.empty()) {
        return {};
    }
    return QString::fromStdString(createdId.value());
}

bool VfxController::removeVideoFx(const QString& instanceId) {
    const auto ctx = findSelectedVisualClip();
    if (ctx.sequence == nullptr || ctx.clip == nullptr || ctx.track == nullptr ||
        ctx.track->locked || instanceId.trimmed().isEmpty()) {
        return false;
    }
    const core::SequenceId seqId = ctx.sequence->id;
    const core::ClipId clipId = ctx.clip->id;
    return projectController_.executeCommand(std::make_unique<core::RemoveVideoFxCommand>(
        seqId, clipId, core::EffectId{instanceId.trimmed().toStdString()}));
}

bool VfxController::commitVideoFxFieldMutation(
    const QString& instanceId,
    const std::string& fieldTag,
    const std::string& desc,
    bool coalescedDrag,
    const std::function<void(core::VideoFxInstanceSettings&, const core::VideoFxSpec*)>& mutator) {
    const auto ctx = findSelectedVisualClip();
    if (ctx.sequence == nullptr || ctx.clip == nullptr || ctx.track == nullptr ||
        ctx.track->locked || instanceId.trimmed().isEmpty()) {
        return false;
    }
    const core::EffectId targetId{instanceId.trimmed().toStdString()};
    const core::RationalTime playhead =
        playbackController_.currentTime().rescaledTo(ctx.sequence->frameRate);
    const core::RationalTime rawLocal = playhead - ctx.clip->timelineStart;
    const core::RationalTime zeroLocal{0, ctx.clip->duration.rate()};
    const core::RationalTime evalTime =
        (rawLocal < zeroLocal) ? zeroLocal
                               : ((rawLocal > ctx.clip->duration) ? ctx.clip->duration : rawLocal);

    const auto list = core::VideoFxCatalog::listClipVideoFx(*ctx.clip, evalTime);
    auto it = std::find_if(list.begin(), list.end(), [&targetId](const auto& item) {
        return item.instanceId == targetId;
    });
    if (it == list.end()) {
        return false;
    }

    core::VideoFxInstanceSettings updated = *it;
    const core::VideoFxSpec* spec = core::VideoFxCatalog::findEffect(updated.fxId);
    mutator(updated, spec);
    if (updated == *it) {
        return true;
    }

    const core::SequenceId seqId = ctx.sequence->id;
    const core::ClipId clipId = ctx.clip->id;
    const std::string mergeKey =
        coalescedDrag
            ? ("vfx_param:" + clipId.value() + ":" + targetId.value() + ":" + fieldTag + ":" +
               std::to_string(videoFxDragEpoch_))
            : std::string{};

    return projectController_.executeCommand(std::make_unique<core::UpdateVideoFxCommand>(
        seqId, clipId, std::move(updated), mergeKey, desc));
}

bool VfxController::setVideoFxEnabled(const QString& instanceId, bool enabled) {
    return commitVideoFxFieldMutation(
        instanceId,
        "enabled",
        enabled ? "Enable Video FX" : "Bypass Video FX",
        /*coalescedDrag=*/false,
        [enabled](core::VideoFxInstanceSettings& st, const core::VideoFxSpec*) {
            st.enabled = enabled;
        });
}

bool VfxController::setVideoFxIntensity(const QString& instanceId, double intensity01) {
    const float clamped = static_cast<float>(std::clamp(intensity01, 0.0, 1.0));
    return commitVideoFxFieldMutation(
        instanceId,
        "intensity",
        "Adjust FX Intensity",
        /*coalescedDrag=*/true,
        [clamped](core::VideoFxInstanceSettings& st, const core::VideoFxSpec*) {
            st.intensity = clamped;
        });
}

bool VfxController::setVideoFxSpeed(const QString& instanceId, double speed) {
    const float clamped = static_cast<float>(std::clamp(speed, 0.0, 3.0));
    return commitVideoFxFieldMutation(
        instanceId,
        "speed",
        "Adjust FX Speed",
        /*coalescedDrag=*/true,
        [clamped](core::VideoFxInstanceSettings& st, const core::VideoFxSpec*) {
            st.speed = clamped;
        });
}

bool VfxController::setVideoFxParamA(const QString& instanceId, double paramA01) {
    const float clamped = static_cast<float>(std::clamp(paramA01, 0.0, 1.0));
    return commitVideoFxFieldMutation(
        instanceId,
        "paramA",
        "Adjust FX Parameter A",
        /*coalescedDrag=*/true,
        [clamped](core::VideoFxInstanceSettings& st, const core::VideoFxSpec*) {
            st.paramA = clamped;
        });
}

bool VfxController::setVideoFxParamB(const QString& instanceId, double paramB01) {
    const float clamped = static_cast<float>(std::clamp(paramB01, 0.0, 1.0));
    return commitVideoFxFieldMutation(
        instanceId,
        "paramB",
        "Adjust FX Parameter B",
        /*coalescedDrag=*/true,
        [clamped](core::VideoFxInstanceSettings& st, const core::VideoFxSpec*) {
            st.paramB = clamped;
        });
}

bool VfxController::resetVideoFx(const QString& instanceId) {
    return commitVideoFxFieldMutation(
        instanceId,
        "reset",
        "Reset Video FX",
        /*coalescedDrag=*/false,
        [](core::VideoFxInstanceSettings& st, const core::VideoFxSpec* spec) {
            if (spec != nullptr) {
                st.enabled = true;
                st.intensity = spec->defaultIntensity;
                st.speed = spec->defaultSpeed;
                st.paramA = spec->defaultParamA;
                st.paramB = spec->defaultParamB;
                st.tintColor = spec->accentColor;
            }
        });
}

bool VfxController::moveVideoFx(const QString& instanceId, int targetIndex) {
    const auto ctx = findSelectedVisualClip();
    if (ctx.sequence == nullptr || ctx.clip == nullptr || ctx.track == nullptr ||
        ctx.track->locked || instanceId.trimmed().isEmpty() || targetIndex < 0) {
        return false;
    }
    const core::SequenceId seqId = ctx.sequence->id;
    const core::ClipId clipId = ctx.clip->id;
    return projectController_.executeCommand(std::make_unique<core::ReorderVideoFxCommand>(
        seqId,
        clipId,
        core::EffectId{instanceId.trimmed().toStdString()},
        static_cast<std::size_t>(targetIndex)));
}

bool VfxController::moveVideoFxUp(const QString& instanceId) {
    const auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const core::EffectId targetId{instanceId.trimmed().toStdString()};
    const auto items = core::VideoFxCatalog::listClipVideoFx(*ctx.clip);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].instanceId == targetId) {
            if (i == 0U) {
                return false;
            }
            return moveVideoFx(instanceId, static_cast<int>(i - 1U));
        }
    }
    return false;
}

bool VfxController::moveVideoFxDown(const QString& instanceId) {
    const auto ctx = findSelectedVisualClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const core::EffectId targetId{instanceId.trimmed().toStdString()};
    const auto items = core::VideoFxCatalog::listClipVideoFx(*ctx.clip);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].instanceId == targetId) {
            if (i + 1U >= items.size()) {
                return false;
            }
            return moveVideoFx(instanceId, static_cast<int>(i + 1U));
        }
    }
    return false;
}

void VfxController::beginVideoFxDrag() {
    ++videoFxDragEpoch_;
}

void VfxController::endVideoFxDrag() {
    ++videoFxDragEpoch_;
}

} // namespace cutpro::app
