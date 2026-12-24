#include "controllers/mask_controller.h"

#include <cutpro/core/commands/mask_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/clip_placement.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] core::MaskKeyframeChannel toMaskChannel(int code) noexcept {
    switch (std::clamp(code, 0, 3)) {
        case 1: return core::MaskKeyframeChannel::Feather;
        case 2: return core::MaskKeyframeChannel::Expansion;
        case 3: return core::MaskKeyframeChannel::Opacity;
        case 0:
        default: return core::MaskKeyframeChannel::Shape;
    }
}

[[nodiscard]] core::Vec2 computeClipBaseNormSize(const ProjectController& projCtrl,
                                                 const core::Sequence& seq,
                                                 const core::Clip& clip) {
    const std::uint32_t seqW = (seq.width > 0) ? seq.width : 1920U;
    const std::uint32_t seqH = (seq.height > 0) ? seq.height : 1080U;

    if (const auto* ts = std::get_if<core::TextClipSource>(&clip.source)) {
        return render::sharedTextRasterizer().measureNormalizedSize(*ts, seqW, seqH);
    }
    if (const auto* ss = std::get_if<core::StickerClipSource>(&clip.source)) {
        std::filesystem::path assetPath;
        if (!ss->stickerAssetId.empty()) {
            const auto it = projCtrl.project().assets.find(ss->stickerAssetId);
            if (it != projCtrl.project().assets.end()) {
                assetPath = it->second.filePath;
            }
        }
        return render::sharedStickerCache().measureNormalizedSize(*ss, assetPath, seqW, seqH);
    }
    if (const auto* ms = std::get_if<core::MediaClipSource>(&clip.source)) {
        const auto it = projCtrl.project().assets.find(ms->assetId);
        if (it != projCtrl.project().assets.end() && it->second.video.has_value()) {
            const auto& vi = *it->second.video;
            const bool swap = (std::abs(vi.rotationDegrees % 180) >= 45);
            const float srcW = static_cast<float>(swap ? vi.height : vi.width);
            const float srcH = static_cast<float>(swap ? vi.width : vi.height);
            if (srcW > 0.0f && srcH > 0.0f) {
                const float tw = static_cast<float>(seqW);
                const float th = static_cast<float>(seqH);
                const float factor = (seq.defaultScalingMode == core::CanvasFitMode::Fill)
                                         ? std::max(tw / srcW, th / srcH)
                                         : std::min(tw / srcW, th / srcH);
                return core::Vec2{(srcW * factor) / tw, (srcH * factor) / th};
            }
        }
    }
    if (const auto* ns = std::get_if<core::SequenceClipSource>(&clip.source)) {
        const auto sIt = projCtrl.project().sequences.find(ns->sequenceId);
        if (sIt != projCtrl.project().sequences.end() &&
            sIt->second.width > 0 && sIt->second.height > 0) {
            const float srcW = static_cast<float>(sIt->second.width);
            const float srcH = static_cast<float>(sIt->second.height);
            const float tw = static_cast<float>(seqW);
            const float th = static_cast<float>(seqH);
            const float factor = (seq.defaultScalingMode == core::CanvasFitMode::Fill)
                                     ? std::max(tw / srcW, th / srcH)
                                     : std::min(tw / srcW, th / srcH);
            return core::Vec2{(srcW * factor) / tw, (srcH * factor) / th};
        }
    }
    return core::Vec2{1.0f, 1.0f};
}

} // namespace

MaskController::MaskController(ProjectController& projectController,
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
                trackWorker_.setPlaybackActive(playing);
                if (isTracking_ && isPausedForPlayback_ != playing) {
                    isPausedForPlayback_ = playing;
                    Q_EMIT trackerStateChanged();
                }
            });

    connect(&timelineController_, &TimelineController::selectionChanged, this, [this]() {
        const QString curId = timelineController_.selectedClipId();
        if (curId != lastClipId_) {
            lastClipId_ = curId;
            selectedMaskIndex_ = 0;
            selectedVertexIndex_ = -1;
            if (overlayMode_ == PenBezierDrawMode) {
                overlayMode_ = MaskEditMode;
                Q_EMIT overlayModeChanged();
            }
            const auto ctx = findSelectedClip();
            if (ctx.clip == nullptr || ctx.clip->masks.empty()) {
                if (overlayMode_ == MaskEditMode) {
                    overlayMode_ = TransformGizmoMode;
                    Q_EMIT overlayModeChanged();
                }
            }
        }
        ++stateRevision_;
        Q_EMIT masksChanged();
        Q_EMIT trackerStateChanged();
    });

    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        const auto ctx = findSelectedClip();
        if (ctx.clip != nullptr && !ctx.clip->masks.empty()) {
            selectedMaskIndex_ = std::clamp(
                selectedMaskIndex_, 0, static_cast<int>(ctx.clip->masks.size()) - 1);
        } else {
            selectedMaskIndex_ = 0;
            selectedVertexIndex_ = -1;
        }
        ++stateRevision_;
        Q_EMIT masksChanged();
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        stopTracking();
        lastClipId_.clear();
        selectedMaskIndex_ = 0;
        selectedVertexIndex_ = -1;
        overlayMode_ = TransformGizmoMode;
        ++stateRevision_;
        Q_EMIT overlayModeChanged();
        Q_EMIT masksChanged();
        Q_EMIT trackerStateChanged();
    });

    connect(&playbackController_, &PlaybackController::playheadChanged, this, [this]() {
        if (canMaskSelectedClip()) {
            ++stateRevision_;
            Q_EMIT masksChanged();
        }
    });
}

MaskController::~MaskController() {
    shutdown();
}

void MaskController::shutdown() {
    trackWorker_.cancelAsync();
    trackWorker_.waitForIdle();
    isTracking_ = false;
}

MaskController::SelectedContext MaskController::findSelectedClip() const {
    const QString selId = timelineController_.selectedClipId();
    const core::Sequence* seq = projectController_.activeSequence();
    if (selId.isEmpty() || seq == nullptr) {
        return {};
    }
    const core::ClipId cid{selId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == cid) {
                return SelectedContext{seq, &t, &c};
            }
        }
    }
    return {};
}

const core::Mask* MaskController::findSelectedMaskPtr(const core::Clip& clip) const {
    if (clip.masks.empty()) {
        return nullptr;
    }
    const int idx = std::clamp(selectedMaskIndex_, 0, static_cast<int>(clip.masks.size()) - 1);
    return &clip.masks[static_cast<std::size_t>(idx)];
}

core::RationalTime MaskController::currentClipLocalTime(const core::Clip& clip) const {
    const core::RationalTime zero{0, clip.duration.rate()};
    const core::RationalTime raw = playbackController_.currentTime() - clip.timelineStart;
    if (raw <= zero) return zero;
    if (raw >= clip.duration) return clip.duration;
    return raw;
}

MaskController::ClipQuadBasis MaskController::computeClipQuadBasis(
    const SelectedContext& ctx,
    double viewportW,
    double viewportH,
    double marginPx) const {
    ClipQuadBasis out;
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.sequence == nullptr ||
        ctx.track->type == core::TrackType::Audio || viewportW < 8.0 || viewportH < 8.0) {
        return out;
    }

    const float seqAspect =
        (ctx.sequence->height > 0)
            ? (static_cast<float>(ctx.sequence->width) / static_cast<float>(ctx.sequence->height))
            : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    const core::RationalTime localTime = currentClipLocalTime(*ctx.clip);
    core::GizmoTransformInput xfIn;
    xfIn.position = ctx.clip->transform.evaluatePosition(localTime);
    xfIn.scale = ctx.clip->transform.evaluateScale(localTime);
    xfIn.rotationDegrees = ctx.clip->transform.rotationDegrees.evaluate(localTime);
    xfIn.anchor = ctx.clip->transform.anchor.evaluate(localTime);

    core::Vec2 baseNorm = computeClipBaseNormSize(projectController_, *ctx.sequence, *ctx.clip);
    if (const auto* media = std::get_if<core::MediaClipSource>(&ctx.clip->source);
        media != nullptr && ctx.clip->reframe.active()) {
        // Masks belong to the whole picture, which reaches out of the canvas here
        const auto asset = projectController_.project().assets.find(media->assetId);
        if (asset != projectController_.project().assets.end() && asset->second.video.has_value()) {
            const core::ClipPlacement placed = core::evaluatePlacement(
                *ctx.clip, localTime, core::uprightSize(*asset->second.video),
                {static_cast<float>(ctx.sequence->width), static_cast<float>(ctx.sequence->height)},
                ctx.sequence->defaultScalingMode);
            xfIn.position = placed.position;
            xfIn.scale = placed.scale;
            xfIn.rotationDegrees = placed.rotationDegrees;
            xfIn.anchor = placed.anchor;
            baseNorm = placed.base;
        }
    }
    const core::GizmoBoxGeometry geo =
        core::ViewportGizmoMapper::computeGizmoGeometry(xfIn, baseNorm, canvasRect, 24.0f);

    out.tl = geo.cornersViewportPx[0];
    out.axisU = core::Vec2{geo.cornersViewportPx[1].x - out.tl.x,
                           geo.cornersViewportPx[1].y - out.tl.y};
    out.axisV = core::Vec2{geo.cornersViewportPx[3].x - out.tl.x,
                           geo.cornersViewportPx[3].y - out.tl.y};
    out.lenUSq = std::max(1.0f, out.axisU.x * out.axisU.x + out.axisU.y * out.axisU.y);
    out.lenVSq = std::max(1.0f, out.axisV.x * out.axisV.x + out.axisV.y * out.axisV.y);
    out.locked = ctx.track->locked;
    out.valid = true;
    return out;
}

bool MaskController::commitMasksMutation(
    const std::string& mergeKey,
    const std::string& description,
    const std::function<bool(std::vector<core::Mask>&,
                             const core::Clip&,
                             const core::RationalTime&)>& mutator) {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio) {
        return false;
    }

    std::vector<core::Mask> updated = ctx.clip->masks;
    const core::RationalTime localT = currentClipLocalTime(*ctx.clip);
    if (!mutator(updated, *ctx.clip, localT) || updated == ctx.clip->masks) {
        return false;
    }

    const core::ClipId targetClipId = ctx.clip->id;
    return projectController_.executeCommand(std::make_unique<core::EditClipMasksCommand>(
        projectController_.activeSequenceId(),
        targetClipId,
        std::move(updated),
        mergeKey,
        description));
}

bool MaskController::canMaskSelectedClip() const {
    const auto ctx = findSelectedClip();
    return ctx.clip != nullptr && ctx.track != nullptr &&
           ctx.track->type != core::TrackType::Audio;
}

bool MaskController::canTrackSelectedClip() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr || ctx.track == nullptr ||
        ctx.track->type == core::TrackType::Audio) {
        return false;
    }
    const auto* mediaSrc = std::get_if<core::MediaClipSource>(&ctx.clip->source);
    if (mediaSrc == nullptr) {
        return false;
    }
    const auto aIt = projectController_.project().assets.find(mediaSrc->assetId);
    return aIt != projectController_.project().assets.end() &&
           aIt->second.video.has_value() && !aIt->second.filePath.empty();
}

int MaskController::maskCount() const {
    const auto ctx = findSelectedClip();
    return (ctx.clip != nullptr) ? static_cast<int>(ctx.clip->masks.size()) : 0;
}

int MaskController::selectedMaskIndex() const {
    const int n = maskCount();
    if (n <= 0) return -1;
    return std::clamp(selectedMaskIndex_, 0, n - 1);
}

void MaskController::selectMask(int index) {
    const int n = maskCount();
    const int clamped = (n > 0) ? std::clamp(index, 0, n - 1) : 0;
    if (selectedMaskIndex_ == clamped) {
        return;
    }
    selectedMaskIndex_ = clamped;
    selectedVertexIndex_ = -1;
    ++stateRevision_;
    Q_EMIT masksChanged();
}

bool MaskController::hasSelectedMask() const {
    return selectedMaskIndex() >= 0;
}

QVariantList MaskController::masks() const {
    QVariantList out;
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return out;
    }
    const core::RationalTime localT = currentClipLocalTime(*ctx.clip);
    const int selIdx = selectedMaskIndex();

    for (std::size_t i = 0; i < ctx.clip->masks.size(); ++i) {
        const core::Mask& m = ctx.clip->masks[i];
        QVariantMap item;
        item.insert(QStringLiteral("index"), static_cast<int>(i));
        item.insert(QStringLiteral("maskId"), QString::fromStdString(m.id.value()));
        item.insert(QStringLiteral("name"), QString::fromStdString(m.name));
        item.insert(QStringLiteral("shapeType"), static_cast<int>(m.shapeType));
        item.insert(QStringLiteral("combineMode"), static_cast<int>(m.combineMode));
        item.insert(QStringLiteral("enabled"), m.enabled);
        item.insert(QStringLiteral("inverted"), m.inverted);
        item.insert(QStringLiteral("feather"), static_cast<double>(m.feather.evaluate(localT)));
        item.insert(QStringLiteral("expansion"), static_cast<double>(m.expansion.evaluate(localT)));
        item.insert(QStringLiteral("opacity"), static_cast<double>(m.opacity.evaluate(localT)));
        item.insert(QStringLiteral("selected"), static_cast<int>(i) == selIdx);
        item.insert(QStringLiteral("hasKeyframes"),
                    !core::collectMaskKeyframeTimes(m).empty());
        if (m.shapeType == core::MaskShapeType::BezierPath) {
            const core::BezierPath bp = m.path.evaluate(localT);
            item.insert(QStringLiteral("closed"), bp.closed);
            item.insert(QStringLiteral("vertexCount"), static_cast<int>(bp.vertices.size()));
        } else {
            item.insert(QStringLiteral("closed"), true);
            item.insert(QStringLiteral("vertexCount"), 4);
        }
        out.push_back(std::move(item));
    }
    return out;
}

QString MaskController::maskName() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return {};
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) ? QString::fromStdString(m->name) : QString();
}

void MaskController::setMaskName(const QString& name) {
    const std::string trimmed = name.trimmed().toStdString();
    if (trimmed.empty()) return;
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    (void)commitMasksMutation({}, "Rename Mask", [idx, trimmed](auto& list, const auto&, const auto&) {
        list[static_cast<std::size_t>(idx)].name = trimmed;
        return true;
    });
}

bool MaskController::maskEnabled() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) ? m->enabled : false;
}

void MaskController::setMaskEnabled(bool enabled) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    (void)commitMasksMutation({}, "Toggle Mask", [idx, enabled](auto& list, const auto&, const auto&) {
        list[static_cast<std::size_t>(idx)].enabled = enabled;
        return true;
    });
}

bool MaskController::maskInverted() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) ? m->inverted : false;
}

void MaskController::setMaskInverted(bool inverted) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    (void)commitMasksMutation({}, "Invert Mask", [idx, inverted](auto& list, const auto&, const auto&) {
        list[static_cast<std::size_t>(idx)].inverted = inverted;
        return true;
    });
}

int MaskController::maskShapeType() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return 0;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) ? static_cast<int>(m->shapeType) : 0;
}

int MaskController::maskCombineMode() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return 0;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) ? static_cast<int>(m->combineMode) : 0;
}

void MaskController::setMaskCombineMode(int combineCode) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    const auto mode = static_cast<core::MaskCombineMode>(std::clamp(combineCode, 0, 2));
    (void)commitMasksMutation(
        {}, "Set Mask Combine Mode", [idx, mode](auto& list, const auto&, const auto&) {
            list[static_cast<std::size_t>(idx)].combineMode = mode;
            return true;
        });
}

double MaskController::maskFeather() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return 0.0;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr)
               ? static_cast<double>(m->feather.evaluate(currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void MaskController::setMaskFeather(double pxAt1080p) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    const float clamped = std::clamp(static_cast<float>(pxAt1080p), 0.0f, 300.0f);
    (void)commitMasksMutation("mask.feather." + std::to_string(dragEpoch_),
                              "Adjust Mask Feather",
                              [idx, clamped](auto& list, const auto&, const auto& localT) {
                                  core::setMaskFeatherAtTime(
                                      list[static_cast<std::size_t>(idx)], localT, clamped);
                                  return true;
                              });
}

double MaskController::maskExpansion() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return 0.0;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr)
               ? static_cast<double>(m->expansion.evaluate(currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void MaskController::setMaskExpansion(double pxAt1080p) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    const float clamped = std::clamp(static_cast<float>(pxAt1080p), -200.0f, 200.0f);
    (void)commitMasksMutation("mask.expansion." + std::to_string(dragEpoch_),
                              "Adjust Mask Expansion",
                              [idx, clamped](auto& list, const auto&, const auto& localT) {
                                  core::setMaskExpansionAtTime(
                                      list[static_cast<std::size_t>(idx)], localT, clamped);
                                  return true;
                              });
}

double MaskController::maskOpacity() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return 1.0;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr)
               ? static_cast<double>(m->opacity.evaluate(currentClipLocalTime(*ctx.clip)))
               : 1.0;
}

void MaskController::setMaskOpacity(double opacity01) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    const float clamped = std::clamp(static_cast<float>(opacity01), 0.0f, 1.0f);
    (void)commitMasksMutation("mask.opacity." + std::to_string(dragEpoch_),
                              "Adjust Mask Opacity",
                              [idx, clamped](auto& list, const auto&, const auto& localT) {
                                  core::setMaskOpacityAtTime(
                                      list[static_cast<std::size_t>(idx)], localT, clamped);
                                  return true;
                              });
}

bool MaskController::maskClosed() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return true;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    if (m == nullptr) return true;
    if (m->shapeType == core::MaskShapeType::BezierPath) {
        return m->path.evaluate(currentClipLocalTime(*ctx.clip)).closed;
    }
    return true;
}

void MaskController::setMaskClosed(bool closed) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return;
    (void)commitMasksMutation(
        {}, "Toggle Bezier Closed", [idx, closed](auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType != core::MaskShapeType::BezierPath) {
                return false;
            }
            core::BezierPath bp = m.path.evaluate(localT);
            core::setBezierPathClosed(bp, closed);
            core::setMaskPathAtTime(m, localT, bp);
            return true;
        });
}

void MaskController::setSelectedVertexIndex(int index) {
    if (selectedVertexIndex_ == index) return;
    selectedVertexIndex_ = index;
    ++stateRevision_;
    Q_EMIT masksChanged();
}

void MaskController::setOverlayMode(int mode) {
    const int clamped = std::clamp(mode, 0, 3);
    if (overlayMode_ == clamped) return;
    overlayMode_ = clamped;
    Q_EMIT overlayModeChanged();
}

QString MaskController::addRectMask() {
    QString createdId;
    int newIdx = 0;
    const bool ok = commitMasksMutation(
        {},
        "Add Rectangle Mask",
        [this, &createdId, &newIdx](auto& list, const auto&, const auto&) {
            const core::MaskId mid{"mask_" + std::to_string(nextMaskIdCounter_++)};
            createdId = QString::fromStdString(mid.value());
            const std::string name = "Rect Mask " + std::to_string(list.size() + 1U);
            list.push_back(
                core::makeDefaultRectMask(mid, name, core::RectF{0.20f, 0.20f, 0.60f, 0.60f}));
            newIdx = static_cast<int>(list.size() - 1U);
            return true;
        });
    if (!ok) return {};
    selectedMaskIndex_ = newIdx;
    selectedVertexIndex_ = -1;
    setOverlayMode(MaskEditMode);
    ++stateRevision_;
    Q_EMIT masksChanged();
    return createdId;
}

QString MaskController::addEllipseMask() {
    QString createdId;
    int newIdx = 0;
    const bool ok = commitMasksMutation(
        {},
        "Add Ellipse Mask",
        [this, &createdId, &newIdx](auto& list, const auto&, const auto&) {
            const core::MaskId mid{"mask_" + std::to_string(nextMaskIdCounter_++)};
            createdId = QString::fromStdString(mid.value());
            const std::string name = "Ellipse Mask " + std::to_string(list.size() + 1U);
            list.push_back(
                core::makeDefaultEllipseMask(mid, name, core::RectF{0.20f, 0.20f, 0.60f, 0.60f}));
            newIdx = static_cast<int>(list.size() - 1U);
            return true;
        });
    if (!ok) return {};
    selectedMaskIndex_ = newIdx;
    selectedVertexIndex_ = -1;
    setOverlayMode(MaskEditMode);
    ++stateRevision_;
    Q_EMIT masksChanged();
    return createdId;
}

QString MaskController::startPenBezierMask() {
    QString createdId;
    int newIdx = 0;
    const bool ok = commitMasksMutation(
        {},
        "Create Pen Bezier Mask",
        [this, &createdId, &newIdx](auto& list, const auto&, const auto&) {
            core::Mask m;
            m.id = core::MaskId{"mask_" + std::to_string(nextMaskIdCounter_++)};
            createdId = QString::fromStdString(m.id.value());
            m.name = "Pen Mask " + std::to_string(list.size() + 1U);
            m.shapeType = core::MaskShapeType::BezierPath;
            core::BezierPath openEmpty;
            openEmpty.closed = false;
            m.path.setStaticValue(openEmpty);
            list.push_back(std::move(m));
            newIdx = static_cast<int>(list.size() - 1U);
            return true;
        });
    if (!ok) return {};
    selectedMaskIndex_ = newIdx;
    selectedVertexIndex_ = -1;
    setOverlayMode(PenBezierDrawMode);
    ++stateRevision_;
    Q_EMIT masksChanged();
    return createdId;
}

QString MaskController::addPolygonBezierMask() {
    QString createdId;
    int newIdx = 0;
    const bool ok = commitMasksMutation(
        {},
        "Add Bezier Mask",
        [this, &createdId, &newIdx](auto& list, const auto&, const auto&) {
            const core::MaskId mid{"mask_" + std::to_string(nextMaskIdCounter_++)};
            createdId = QString::fromStdString(mid.value());
            const std::string name = "Bezier Mask " + std::to_string(list.size() + 1U);
            list.push_back(core::makeDefaultPolygonBezierMask(mid, name));
            newIdx = static_cast<int>(list.size() - 1U);
            return true;
        });
    if (!ok) return {};
    selectedMaskIndex_ = newIdx;
    selectedVertexIndex_ = 0;
    setOverlayMode(MaskEditMode);
    ++stateRevision_;
    Q_EMIT masksChanged();
    return createdId;
}

bool MaskController::deleteMask(int index) {
    const bool ok = commitMasksMutation(
        {},
        "Delete Mask",
        [index](auto& list, const auto&, const auto&) {
            if (index < 0 || static_cast<std::size_t>(index) >= list.size()) {
                return false;
            }
            list.erase(list.begin() + index);
            return true;
        });
    if (ok) {
        const int rem = maskCount();
        selectedMaskIndex_ = (rem > 0) ? std::clamp(selectedMaskIndex_, 0, rem - 1) : 0;
        selectedVertexIndex_ = -1;
        if (rem == 0 && (overlayMode_ == MaskEditMode || overlayMode_ == PenBezierDrawMode)) {
            setOverlayMode(TransformGizmoMode);
        }
        ++stateRevision_;
        Q_EMIT masksChanged();
    }
    return ok;
}

bool MaskController::deleteSelectedMask() {
    return deleteMask(selectedMaskIndex());
}

bool MaskController::duplicateMask(int index) {
    int newIdx = 0;
    const bool ok = commitMasksMutation(
        {},
        "Duplicate Mask",
        [this, index, &newIdx](auto& list, const auto&, const auto&) {
            if (index < 0 || static_cast<std::size_t>(index) >= list.size()) {
                return false;
            }
            core::Mask copy = list[static_cast<std::size_t>(index)];
            copy.id = core::MaskId{"mask_" + std::to_string(nextMaskIdCounter_++)};
            copy.name += " Copy";
            list.insert(list.begin() + index + 1, std::move(copy));
            newIdx = index + 1;
            return true;
        });
    if (ok) {
        selectedMaskIndex_ = newIdx;
        ++stateRevision_;
        Q_EMIT masksChanged();
    }
    return ok;
}

bool MaskController::duplicateSelectedMask() {
    return duplicateMask(selectedMaskIndex());
}

bool MaskController::moveMaskOrder(int fromIndex, int toIndex) {
    const bool ok = commitMasksMutation(
        {},
        "Reorder Masks",
        [fromIndex, toIndex](auto& list, const auto&, const auto&) {
            const int n = static_cast<int>(list.size());
            if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n ||
                fromIndex == toIndex) {
                return false;
            }
            core::Mask moved = std::move(list[static_cast<std::size_t>(fromIndex)]);
            list.erase(list.begin() + fromIndex);
            list.insert(list.begin() + toIndex, std::move(moved));
            return true;
        });
    if (ok) {
        selectedMaskIndex_ = toIndex;
        ++stateRevision_;
        Q_EMIT masksChanged();
    }
    return ok;
}

bool MaskController::isMaskChannelAnimated(int channelCode) const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) && core::isMaskChannelAnimated(*m, toMaskChannel(channelCode));
}

bool MaskController::isMaskChannelAtKeyframe(int channelCode) const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr || ctx.sequence == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    if (m == nullptr) return false;
    const core::Rational tolRate{ctx.sequence->frameRate.num * 2, ctx.sequence->frameRate.den};
    return core::isMaskChannelAtKeyframe(
        *m, toMaskChannel(channelCode), currentClipLocalTime(*ctx.clip), core::RationalTime{1, tolRate});
}

bool MaskController::hasPrevMaskKeyframe(int channelCode) const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) &&
           core::findPrevMaskKeyframeTime(
               *m, toMaskChannel(channelCode), currentClipLocalTime(*ctx.clip))
               .has_value();
}

bool MaskController::hasNextMaskKeyframe(int channelCode) const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    return (m != nullptr) &&
           core::findNextMaskKeyframeTime(
               *m, toMaskChannel(channelCode), currentClipLocalTime(*ctx.clip))
               .has_value();
}

bool MaskController::toggleMaskChannelKeyframe(int channelCode) {
    const int idx = selectedMaskIndex();
    const auto ctx = findSelectedClip();
    if (idx < 0 || ctx.sequence == nullptr) return false;
    const core::Rational tolRate{ctx.sequence->frameRate.num * 2, ctx.sequence->frameRate.den};
    const core::RationalTime tol{1, tolRate};
    const auto ch = toMaskChannel(channelCode);
    return commitMasksMutation(
        {},
        "Toggle Mask Keyframe",
        [idx, ch, tol](auto& list, const auto&, const auto& localT) {
            return core::toggleMaskChannelKeyframeAtTime(
                list[static_cast<std::size_t>(idx)], ch, localT, tol);
        });
}

bool MaskController::seekPrevMaskKeyframe(int channelCode) {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    if (m == nullptr) return false;
    const auto prev = core::findPrevMaskKeyframeTime(
        *m, toMaskChannel(channelCode), currentClipLocalTime(*ctx.clip));
    if (!prev.has_value()) return false;
    playbackController_.seekTime(ctx.clip->timelineStart + *prev);
    return true;
}

bool MaskController::seekNextMaskKeyframe(int channelCode) {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const auto* m = findSelectedMaskPtr(*ctx.clip);
    if (m == nullptr) return false;
    const auto next = core::findNextMaskKeyframeTime(
        *m, toMaskChannel(channelCode), currentClipLocalTime(*ctx.clip));
    if (!next.has_value()) return false;
    playbackController_.seekTime(ctx.clip->timelineStart + *next);
    return true;
}

void MaskController::beginViewportDrag() {
    ++dragEpoch_;
}

void MaskController::endViewportDrag() {
    ++dragEpoch_;
}

QVariantMap MaskController::computeViewportOverlay(double viewportW,
                                                   double viewportH,
                                                   double marginPx) const {
    QVariantMap out;
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    if (!basis.valid || overlayMode_ == TransformGizmoMode) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }

    out.insert(QStringLiteral("visible"), true);
    out.insert(QStringLiteral("locked"), basis.locked);
    out.insert(QStringLiteral("overlayMode"), overlayMode_);

    // Tracker ROI overlay (`overlayMode == TrackerRoiMode`)
    if (overlayMode_ == TrackerRoiMode) {
        const core::Vec2 rTL =
            basis.uvToViewport(core::Vec2{trackerRoiNorm_.x, trackerRoiNorm_.y});
        const core::Vec2 rTR = basis.uvToViewport(
            core::Vec2{trackerRoiNorm_.x + trackerRoiNorm_.width, trackerRoiNorm_.y});
        const core::Vec2 rBR = basis.uvToViewport(
            core::Vec2{trackerRoiNorm_.x + trackerRoiNorm_.width,
                       trackerRoiNorm_.y + trackerRoiNorm_.height});
        const core::Vec2 rBL = basis.uvToViewport(
            core::Vec2{trackerRoiNorm_.x, trackerRoiNorm_.y + trackerRoiNorm_.height});
        const core::Vec2 rCenter = basis.uvToViewport(
            core::Vec2{trackerRoiNorm_.x + 0.5f * trackerRoiNorm_.width,
                       trackerRoiNorm_.y + 0.5f * trackerRoiNorm_.height});

        out.insert(QStringLiteral("roiTlX"), static_cast<double>(rTL.x));
        out.insert(QStringLiteral("roiTlY"), static_cast<double>(rTL.y));
        out.insert(QStringLiteral("roiTrX"), static_cast<double>(rTR.x));
        out.insert(QStringLiteral("roiTrY"), static_cast<double>(rTR.y));
        out.insert(QStringLiteral("roiBrX"), static_cast<double>(rBR.x));
        out.insert(QStringLiteral("roiBrY"), static_cast<double>(rBR.y));
        out.insert(QStringLiteral("roiBlX"), static_cast<double>(rBL.x));
        out.insert(QStringLiteral("roiBlY"), static_cast<double>(rBL.y));
        out.insert(QStringLiteral("roiCenterX"), static_cast<double>(rCenter.x));
        out.insert(QStringLiteral("roiCenterY"), static_cast<double>(rCenter.y));
        out.insert(QStringLiteral("confidence"), lastConfidence_);
        return out;
    }

    const core::Mask* m = findSelectedMaskPtr(*ctx.clip);
    if (m == nullptr) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }

    const core::RationalTime localT = currentClipLocalTime(*ctx.clip);
    out.insert(QStringLiteral("shapeType"), static_cast<int>(m->shapeType));
    out.insert(QStringLiteral("inverted"), m->inverted);
    out.insert(QStringLiteral("penActive"), overlayMode_ == PenBezierDrawMode);

    if (m->shapeType == core::MaskShapeType::BezierPath) {
        const core::BezierPath bp = m->path.evaluate(localT);
        out.insert(QStringLiteral("closed"), bp.closed);

        QVariantList vList;
        vList.reserve(static_cast<qsizetype>(bp.vertices.size()));
        for (std::size_t i = 0; i < bp.vertices.size(); ++i) {
            const core::BezierVertex& v = bp.vertices[i];
            const core::Vec2 vpPos = basis.uvToViewport(v.position);
            const core::Vec2 vpIn = basis.uvToViewport(
                core::Vec2{v.position.x + v.inTangent.x, v.position.y + v.inTangent.y});
            const core::Vec2 vpOut = basis.uvToViewport(
                core::Vec2{v.position.x + v.outTangent.x, v.position.y + v.outTangent.y});

            QVariantMap vm;
            vm.insert(QStringLiteral("x"), static_cast<double>(vpPos.x));
            vm.insert(QStringLiteral("y"), static_cast<double>(vpPos.y));
            vm.insert(QStringLiteral("inX"), static_cast<double>(vpIn.x));
            vm.insert(QStringLiteral("inY"), static_cast<double>(vpIn.y));
            vm.insert(QStringLiteral("outX"), static_cast<double>(vpOut.x));
            vm.insert(QStringLiteral("outY"), static_cast<double>(vpOut.y));
            vm.insert(QStringLiteral("hasHandles"),
                      std::hypot(v.inTangent.x, v.inTangent.y) +
                              std::hypot(v.outTangent.x, v.outTangent.y) >
                          1e-4f);
            vm.insert(QStringLiteral("selected"), static_cast<int>(i) == selectedVertexIndex_);
            vList.push_back(std::move(vm));
        }
        out.insert(QStringLiteral("vertices"), std::move(vList));
    } else {
        const core::RectF r = m->rect.evaluate(localT);
        const core::Vec2 tl = basis.uvToViewport(core::Vec2{r.x, r.y});
        const core::Vec2 tr = basis.uvToViewport(core::Vec2{r.x + r.width, r.y});
        const core::Vec2 br = basis.uvToViewport(core::Vec2{r.x + r.width, r.y + r.height});
        const core::Vec2 bl = basis.uvToViewport(core::Vec2{r.x, r.y + r.height});

        out.insert(QStringLiteral("tlX"), static_cast<double>(tl.x));
        out.insert(QStringLiteral("tlY"), static_cast<double>(tl.y));
        out.insert(QStringLiteral("trX"), static_cast<double>(tr.x));
        out.insert(QStringLiteral("trY"), static_cast<double>(tr.y));
        out.insert(QStringLiteral("brX"), static_cast<double>(br.x));
        out.insert(QStringLiteral("brY"), static_cast<double>(br.y));
        out.insert(QStringLiteral("blX"), static_cast<double>(bl.x));
        out.insert(QStringLiteral("blY"), static_cast<double>(bl.y));
    }
    return out;
}

bool MaskController::penAddOrCloseVertex(double pressVx,
                                         double pressVy,
                                         double releaseVx,
                                         double releaseVy,
                                         double viewportW,
                                         double viewportH,
                                         double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    const int idx = selectedMaskIndex();
    if (!basis.valid || basis.locked || idx < 0) {
        return false;
    }

    const core::Mask* curMask = findSelectedMaskPtr(*ctx.clip);
    if (curMask == nullptr || curMask->shapeType != core::MaskShapeType::BezierPath) {
        return false;
    }

    const core::RationalTime localT = currentClipLocalTime(*ctx.clip);
    const core::BezierPath curPath = curMask->path.evaluate(localT);

    // Click near start vertex `[0]` when `>= 3` vertices -> close path & exit Pen draw mode!
    if (!curPath.closed && curPath.vertices.size() >= 3U) {
        const core::Vec2 v0Screen = basis.uvToViewport(curPath.vertices[0].position);
        if (std::hypot(pressVx - v0Screen.x, pressVy - v0Screen.y) <= 12.0) {
            return finishPenPath(true);
        }
    }

    const core::Vec2 posUv = basis.viewportToUv(pressVx, pressVy);
    const core::Vec2 relUv = basis.viewportToUv(releaseVx, releaseVy);
    core::Vec2 outOff{relUv.x - posUv.x, relUv.y - posUv.y};
    if (std::hypot(releaseVx - pressVx, releaseVy - pressVy) < 4.0) {
        outOff = core::Vec2{0.0f, 0.0f};
    }

    int newVertIdx = 0;
    const bool ok = commitMasksMutation(
        {},
        "Add Bezier Mask Point",
        [idx, posUv, outOff, &newVertIdx](auto& list, const auto&, const auto& t) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            core::BezierPath bp = m.path.evaluate(t);
            core::appendBezierVertex(bp, posUv, outOff);
            newVertIdx = static_cast<int>(bp.vertices.size() - 1U);
            core::setMaskPathAtTime(m, t, bp);
            return true;
        });
    if (ok) {
        selectedVertexIndex_ = newVertIdx;
        ++stateRevision_;
        Q_EMIT masksChanged();
    }
    return ok;
}

bool MaskController::finishPenPath(bool closePath) {
    const int idx = selectedMaskIndex();
    if (idx < 0) return false;
    const bool ok = commitMasksMutation(
        {},
        closePath ? "Close Bezier Mask" : "Finish Open Bezier Mask",
        [idx, closePath](auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType != core::MaskShapeType::BezierPath) return false;
            core::BezierPath bp = m.path.evaluate(localT);
            if (closePath && bp.vertices.size() >= 3U) {
                core::setBezierPathClosed(bp, true);
                core::setMaskPathAtTime(m, localT, bp);
                return true;
            }
            return false;
        });
    if (overlayMode_ == PenBezierDrawMode) {
        setOverlayMode(MaskEditMode);
    }
    ++stateRevision_;
    Q_EMIT masksChanged();
    return ok || true;
}

bool MaskController::dragMaskShapeTranslate(double prevVx,
                                            double prevVy,
                                            double curVx,
                                            double curVy,
                                            double viewportW,
                                            double viewportH,
                                            double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    const int idx = selectedMaskIndex();
    if (!basis.valid || basis.locked || idx < 0) return false;

    const core::Vec2 p0 = basis.viewportToUv(prevVx, prevVy);
    const core::Vec2 p1 = basis.viewportToUv(curVx, curVy);
    const core::Vec2 delta{p1.x - p0.x, p1.y - p0.y};

    return commitMasksMutation(
        "mask.move." + std::to_string(dragEpoch_),
        "Move Mask",
        [idx, delta](auto& list, const auto&, const auto& localT) {
            core::translateMaskAtTime(list[static_cast<std::size_t>(idx)], localT, delta);
            return true;
        });
}

bool MaskController::dragMaskRectCorner(int cornerIndex,
                                        double curVx,
                                        double curVy,
                                        double viewportW,
                                        double viewportH,
                                        double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    const int idx = selectedMaskIndex();
    if (!basis.valid || basis.locked || idx < 0) return false;

    const core::Vec2 pt = basis.viewportToUv(curVx, curVy);
    return commitMasksMutation(
        "mask.rect.corner." + std::to_string(dragEpoch_),
        "Resize Mask",
        [idx, cornerIndex, pt](auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType == core::MaskShapeType::BezierPath) return false;
            const core::RectF cur = m.rect.evaluate(localT);
            float x0 = cur.x;
            float y0 = cur.y;
            float x1 = cur.x + cur.width;
            float y1 = cur.y + cur.height;

            switch (cornerIndex) {
                case 0: // TL
                    x0 = std::min(pt.x, x1 - 0.02f);
                    y0 = std::min(pt.y, y1 - 0.02f);
                    break;
                case 1: // TR
                    x1 = std::max(pt.x, x0 + 0.02f);
                    y0 = std::min(pt.y, y1 - 0.02f);
                    break;
                case 2: // BR
                    x1 = std::max(pt.x, x0 + 0.02f);
                    y1 = std::max(pt.y, y0 + 0.02f);
                    break;
                case 3: // BL
                default:
                    x0 = std::min(pt.x, x1 - 0.02f);
                    y1 = std::max(pt.y, y0 + 0.02f);
                    break;
            }
            core::setMaskRectAtTime(m, localT, core::RectF{x0, y0, x1 - x0, y1 - y0});
            return true;
        });
}

bool MaskController::dragMaskBezierVertex(int vertexIndex,
                                          double curVx,
                                          double curVy,
                                          double viewportW,
                                          double viewportH,
                                          double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    const int idx = selectedMaskIndex();
    if (!basis.valid || basis.locked || idx < 0 || vertexIndex < 0) return false;

    selectedVertexIndex_ = vertexIndex;
    const core::Vec2 pt = basis.viewportToUv(curVx, curVy);
    return commitMasksMutation(
        "mask.bez.vtx." + std::to_string(dragEpoch_),
        "Move Bezier Vertex",
        [idx, vertexIndex, pt](auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType != core::MaskShapeType::BezierPath) return false;
            core::BezierPath bp = m.path.evaluate(localT);
            if (!core::moveBezierVertex(bp, static_cast<std::size_t>(vertexIndex), pt)) {
                return false;
            }
            core::setMaskPathAtTime(m, localT, bp);
            return true;
        });
}

bool MaskController::dragMaskBezierHandle(int vertexIndex,
                                          bool isOutHandle,
                                          double curVx,
                                          double curVy,
                                          bool breakSmooth,
                                          double viewportW,
                                          double viewportH,
                                          double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    const int idx = selectedMaskIndex();
    if (!basis.valid || basis.locked || idx < 0 || vertexIndex < 0) return false;

    selectedVertexIndex_ = vertexIndex;
    const core::Vec2 handleUv = basis.viewportToUv(curVx, curVy);
    return commitMasksMutation(
        "mask.bez.hdl." + std::to_string(dragEpoch_),
        "Adjust Bezier Tangent Handle",
        [idx, vertexIndex, isOutHandle, handleUv, breakSmooth](
            auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType != core::MaskShapeType::BezierPath) return false;
            core::BezierPath bp = m.path.evaluate(localT);
            const auto uIdx = static_cast<std::size_t>(vertexIndex);
            if (uIdx >= bp.vertices.size()) return false;
            const core::Vec2 offset{
                handleUv.x - bp.vertices[uIdx].position.x,
                handleUv.y - bp.vertices[uIdx].position.y,
            };
            if (!core::setBezierVertexHandle(bp, uIdx, isOutHandle, offset, !breakSmooth)) {
                return false;
            }
            core::setMaskPathAtTime(m, localT, bp);
            return true;
        });
}

bool MaskController::toggleMaskBezierVertexSmooth(int vertexIndex) {
    const int idx = selectedMaskIndex();
    if (idx < 0 || vertexIndex < 0) return false;
    selectedVertexIndex_ = vertexIndex;
    return commitMasksMutation(
        {},
        "Toggle Smooth/Corner Bezier Vertex",
        [idx, vertexIndex](auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType != core::MaskShapeType::BezierPath) return false;
            core::BezierPath bp = m.path.evaluate(localT);
            if (!core::toggleBezierVertexSmoothCorner(bp, static_cast<std::size_t>(vertexIndex))) {
                return false;
            }
            core::setMaskPathAtTime(m, localT, bp);
            return true;
        });
}

void MaskController::setTrackerRoiNorm(double x, double y, double width, double height) {
    const float w = std::clamp(static_cast<float>(width), 0.03f, 0.95f);
    const float h = std::clamp(static_cast<float>(height), 0.03f, 0.95f);
    const float cx = std::clamp(static_cast<float>(x), 0.0f, 1.0f - w);
    const float cy = std::clamp(static_cast<float>(y), 0.0f, 1.0f - h);
    trackerRoiNorm_ = core::RectF{cx, cy, w, h};
    ++stateRevision_;
    Q_EMIT masksChanged();
    Q_EMIT trackerStateChanged();
}

void MaskController::snapTrackerRoiToSelectedMask() {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return;
    const core::Mask* m = findSelectedMaskPtr(*ctx.clip);
    if (m == nullptr) return;
    const core::RationalTime localT = currentClipLocalTime(*ctx.clip);
    core::RectF bounds =
        (m->shapeType == core::MaskShapeType::BezierPath)
            ? core::computeBezierPathBounds(m->path.evaluate(localT))
            : m->rect.evaluate(localT);
    setTrackerRoiNorm(bounds.x, bounds.y, std::max(0.05f, bounds.width), std::max(0.05f, bounds.height));
}

bool MaskController::dragTrackerRoiTranslate(double prevVx,
                                             double prevVy,
                                             double curVx,
                                             double curVy,
                                             double viewportW,
                                             double viewportH,
                                             double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    if (!basis.valid) return false;
    const core::Vec2 p0 = basis.viewportToUv(prevVx, prevVy);
    const core::Vec2 p1 = basis.viewportToUv(curVx, curVy);
    setTrackerRoiNorm(trackerRoiNorm_.x + (p1.x - p0.x),
                      trackerRoiNorm_.y + (p1.y - p0.y),
                      trackerRoiNorm_.width,
                      trackerRoiNorm_.height);
    return true;
}

bool MaskController::dragTrackerRoiCorner(int cornerIndex,
                                          double curVx,
                                          double curVy,
                                          double viewportW,
                                          double viewportH,
                                          double marginPx) {
    const auto ctx = findSelectedClip();
    const ClipQuadBasis basis = computeClipQuadBasis(ctx, viewportW, viewportH, marginPx);
    if (!basis.valid) return false;
    const core::Vec2 pt = basis.viewportToUv(curVx, curVy);
    float x0 = trackerRoiNorm_.x;
    float y0 = trackerRoiNorm_.y;
    float x1 = trackerRoiNorm_.x + trackerRoiNorm_.width;
    float y1 = trackerRoiNorm_.y + trackerRoiNorm_.height;
    switch (cornerIndex) {
        case 0: x0 = std::min(pt.x, x1 - 0.04f); y0 = std::min(pt.y, y1 - 0.04f); break;
        case 1: x1 = std::max(pt.x, x0 + 0.04f); y0 = std::min(pt.y, y1 - 0.04f); break;
        case 2: x1 = std::max(pt.x, x0 + 0.04f); y1 = std::max(pt.y, y0 + 0.04f); break;
        case 3:
        default: x0 = std::min(pt.x, x1 - 0.04f); y1 = std::max(pt.y, y0 + 0.04f); break;
    }
    setTrackerRoiNorm(x0, y0, x1 - x0, y1 - y0);
    return true;
}

void MaskController::setTrackerTargetMode(int mode) {
    const int clamped = std::clamp(mode, 0, 1);
    if (trackerTargetMode_ == clamped) return;
    trackerTargetMode_ = clamped;
    if (trackerTargetMode_ == 1 && attachedClipId_.isEmpty()) {
        const QVariantList opts = attachableClips();
        if (!opts.isEmpty()) {
            attachedClipId_ = opts.first().toMap().value(QStringLiteral("clipId")).toString();
        }
    }
    Q_EMIT trackerStateChanged();
}

QVariantList MaskController::attachableClips() const {
    QVariantList out;
    const auto ctx = findSelectedClip();
    if (ctx.sequence == nullptr || ctx.clip == nullptr) {
        return out;
    }
    for (const core::Track& t : ctx.sequence->tracks) {
        if (t.type == core::TrackType::Audio || t.locked) {
            continue;
        }
        for (const core::Clip& c : t.clips) {
            if (c.id == ctx.clip->id) {
                continue;
            }
            if (!c.timelineRange().overlaps(ctx.clip->timelineRange())) {
                continue;
            }
            QVariantMap m;
            m.insert(QStringLiteral("clipId"), QString::fromStdString(c.id.value()));
            m.insert(QStringLiteral("name"), QString::fromStdString(c.name));
            out.push_back(std::move(m));
        }
    }
    return out;
}

void MaskController::setAttachedClipId(const QString& clipId) {
    const QString trimmed = clipId.trimmed();
    if (attachedClipId_ == trimmed) return;
    attachedClipId_ = trimmed;
    Q_EMIT trackerStateChanged();
}

void MaskController::setTrackerMotionMode(int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    if (trackerMotionMode_ == clamped) return;
    trackerMotionMode_ = clamped;
    Q_EMIT trackerStateChanged();
}

bool MaskController::startTrackForward() {
    return launchTrackingSession(ai::TrackDirection::Forward, /*maxFrames=*/0);
}

bool MaskController::startTrackBackward() {
    return launchTrackingSession(ai::TrackDirection::Backward, /*maxFrames=*/0);
}

bool MaskController::stepTrackForward() {
    return launchTrackingSession(ai::TrackDirection::Forward, /*maxFrames=*/1);
}

bool MaskController::stepTrackBackward() {
    return launchTrackingSession(ai::TrackDirection::Backward, /*maxFrames=*/1);
}

void MaskController::stopTracking() {
    if (trackWorker_.isRunning()) {
        trackWorker_.cancelAsync();
    }
}

bool MaskController::resetTrack() {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) return false;
    const int idx = selectedMaskIndex();
    if (idx < 0) return false;

    return commitMasksMutation(
        {},
        "Reset Tracked Mask Keyframes",
        [idx](auto& list, const auto&, const auto& localT) {
            core::Mask& m = list[static_cast<std::size_t>(idx)];
            if (m.shapeType == core::MaskShapeType::BezierPath) {
                const core::BezierPath cur = m.path.evaluate(localT);
                m.path.clearKeyframes();
                m.path.setStaticValue(cur);
            } else {
                const core::RectF cur = m.rect.evaluate(localT);
                m.rect.clearKeyframes();
                m.rect.setStaticValue(cur);
            }
            m.trackerBinding.reset();
            return true;
        });
}

bool MaskController::launchTrackingSession(ai::TrackDirection direction, std::size_t maxFrames) {
    if (isTracking_ || trackWorker_.isRunning()) {
        return false;
    }
    const auto ctx = findSelectedClip();
    if (!canTrackSelectedClip() || ctx.clip == nullptr || ctx.sequence == nullptr ||
        (ctx.track != nullptr && ctx.track->locked)) {
        trackerStatusText_ = QStringLiteral("Select an unlocked video clip to run Motion Tracker");
        Q_EMIT trackerStateChanged();
        return false;
    }

    const int targetMode = trackerTargetMode_;
    const int maskIdx = selectedMaskIndex();
    const QString targetAttachId = attachedClipId_;
    if (targetMode == 0 && maskIdx < 0) {
        trackerStatusText_ = QStringLiteral("Add or select a Mask first, or switch target to Attach Clip");
        Q_EMIT trackerStateChanged();
        return false;
    }
    if (targetMode == 1 && targetAttachId.isEmpty()) {
        trackerStatusText_ = QStringLiteral("Select an overlapping Text/Sticker/Overlay clip to attach");
        Q_EMIT trackerStateChanged();
        return false;
    }

    playbackController_.pause();

    const auto& mediaSrc = std::get<core::MediaClipSource>(ctx.clip->source);
    const core::MediaAsset& asset = projectController_.project().assets.at(mediaSrc.assetId);
    const auto resolved = sourceResolver_.resolve(
        asset, media::ResolveMode::Preview, playbackController_.proxiesEnabled());

    ai::MotionTrackJobRequest req;
    req.mediaPath = resolved.path;
    req.sourceClip = *ctx.clip;
    req.sequenceFrameRate = ctx.sequence->frameRate;
    req.startClipLocalTime = currentClipLocalTime(*ctx.clip);
    req.initialRoiNorm = trackerRoiNorm_;
    req.direction = direction;
    req.maxFrames = maxFrames;
    req.trackerConfig.mode =
        static_cast<core::TrackerBindingMode>(std::clamp(trackerMotionMode_, 0, 2));

    const core::SequenceId jobSeqId = ctx.sequence->id;
    const core::ClipId jobSourceClipId = ctx.clip->id;
    const auto bindMode = req.trackerConfig.mode;

    isTracking_ = true;
    isPausedForPlayback_ = false;
    trackingProgress_ = 0.0;
    trackerStatusText_ = QStringLiteral("Tracking motion on NV12 Y-luma...");
    Q_EMIT trackerStateChanged();

    QPointer<MaskController> weakSelf(this);

    const bool launched = trackWorker_.startAsync(
        std::move(req),
        [weakSelf](const ai::MotionTrackProgress& prog) {
            if (!weakSelf) return;
            QMetaObject::invokeMethod(
                weakSelf,
                [weakSelf, prog]() {
                    if (!weakSelf) return;
                    weakSelf->trackingProgress_ = prog.progress01;
                    weakSelf->lastConfidence_ = static_cast<double>(prog.latestConfidence);
                    weakSelf->isPausedForPlayback_ = prog.pausedForPlayback;
                    weakSelf->trackerStatusText_ =
                        prog.pausedForPlayback
                            ? QStringLiteral("Paused during live playback...")
                            : QStringLiteral("Tracked %1 / %2 frames  •  Conf %3%")
                                  .arg(prog.completedFrames)
                                  .arg(prog.totalFrames)
                                  .arg(std::llround(prog.latestConfidence * 100.0));
                    Q_EMIT weakSelf->trackerStateChanged();
                },
                Qt::QueuedConnection);
        },
        [weakSelf, jobSeqId, jobSourceClipId, targetMode, maskIdx, targetAttachId, bindMode](
            core::Result<ai::MotionTrackJobResult> result) {
            if (!weakSelf) return;
            QMetaObject::invokeMethod(
                weakSelf,
                [weakSelf,
                 jobSeqId,
                 jobSourceClipId,
                 targetMode,
                 maskIdx,
                 targetAttachId,
                 bindMode,
                 res = std::move(result)]() mutable {
                    if (!weakSelf) return;
                    weakSelf->isTracking_ = false;
                    weakSelf->isPausedForPlayback_ = false;

                    if (!res.hasValue()) {
                        weakSelf->trackerStatusText_ =
                            (res.error().code == core::ErrorCode::Cancelled)
                                ? QStringLiteral("Motion tracking stopped")
                                : (QStringLiteral("Track error: ") +
                                   QString::fromStdString(res.error().message));
                        Q_EMIT weakSelf->trackerStateChanged();
                        return;
                    }

                    const ai::MotionTrackJobResult& trk = res.value();
                    weakSelf->trackingProgress_ = 1.0;
                    weakSelf->lastConfidence_ = static_cast<double>(trk.meanConfidence);

                    const auto& proj = weakSelf->projectController_.project();
                    const auto seqIt = proj.sequences.find(jobSeqId);
                    if (seqIt == proj.sequences.end()) {
                        Q_EMIT weakSelf->trackerStateChanged();
                        return;
                    }

                    const core::Clip* srcClipPtr = nullptr;
                    const core::Clip* attachClipPtr = nullptr;
                    const core::ClipId attachCid{targetAttachId.toStdString()};
                    for (const core::Track& t : seqIt->second.tracks) {
                        for (const core::Clip& c : t.clips) {
                            if (c.id == jobSourceClipId) srcClipPtr = &c;
                            if (!attachCid.empty() && c.id == attachCid) attachClipPtr = &c;
                        }
                    }

                    if (srcClipPtr != nullptr && !trk.samples.empty()) {
                        std::vector<core::Mask> updatedMasks = srcClipPtr->masks;
                        std::optional<core::ClipId> optAttachId;
                        std::optional<core::Transform2D> optAttachXf;

                        if (targetMode == 0 && maskIdx >= 0 &&
                            static_cast<std::size_t>(maskIdx) < updatedMasks.size()) {
                            core::bakeTrackedKeyframesIntoMask(
                                updatedMasks[static_cast<std::size_t>(maskIdx)],
                                trk.referenceLocalTime,
                                trk.referencePivotNorm,
                                trk.initialRoiNorm,
                                trk.samples,
                                bindMode,
                                trk.frameAspectWOverH);
                        } else if (targetMode == 1 && attachClipPtr != nullptr) {
                            core::Clip tempAttached = *attachClipPtr;
                            core::bakeTrackedKeyframesIntoClipTransform(tempAttached,
                                                                        *srcClipPtr,
                                                                        trk.referenceLocalTime,
                                                                        trk.samples,
                                                                        bindMode);
                            optAttachId = attachClipPtr->id;
                            optAttachXf = std::move(tempAttached.transform);
                        }

                        (void)weakSelf->projectController_.executeCommand(
                            std::make_unique<core::EditClipMasksCommand>(
                                jobSeqId,
                                jobSourceClipId,
                                std::move(updatedMasks),
                                std::string{},
                                (targetMode == 0) ? "Motion Track Mask"
                                                  : "Motion Track Attached Clip",
                                core::EffectId{},
                                optAttachId,
                                std::move(optAttachXf)));

                        // Advance playhead & ROI to final tracked sample!
                        const core::SimilarityDelta2D& endSample =
                            (trk.samples.front().clipLocalTime == trk.referenceLocalTime)
                                ? trk.samples.back()
                                : trk.samples.front();
                        weakSelf->trackerRoiNorm_.x = std::clamp(
                            trk.initialRoiNorm.x + endSample.translationNorm.x,
                            0.0f,
                            1.0f - trk.initialRoiNorm.width);
                        weakSelf->trackerRoiNorm_.y = std::clamp(
                            trk.initialRoiNorm.y + endSample.translationNorm.y,
                            0.0f,
                            1.0f - trk.initialRoiNorm.height);
                        weakSelf->playbackController_.seekTime(srcClipPtr->timelineStart +
                                                               endSample.clipLocalTime);
                    }

                    weakSelf->trackerStatusText_ =
                        (trk.occludedFrameCount > 0)
                            ? QStringLiteral("Tracked %1 frames (%2 low-conf occluded)  •  Avg %3%")
                                  .arg(trk.samples.size())
                                  .arg(trk.occludedFrameCount)
                                  .arg(std::llround(trk.meanConfidence * 100.0))
                            : QStringLiteral("Tracked %1 frames  •  Avg Conf %2%")
                                  .arg(trk.samples.size())
                                  .arg(std::llround(trk.meanConfidence * 100.0));
                    ++weakSelf->stateRevision_;
                    Q_EMIT weakSelf->masksChanged();
                    Q_EMIT weakSelf->trackerStateChanged();
                },
                Qt::QueuedConnection);
        });

    if (!launched) {
        isTracking_ = false;
        Q_EMIT trackerStateChanged();
    }
    return launched;
}

} // namespace cutpro::app
