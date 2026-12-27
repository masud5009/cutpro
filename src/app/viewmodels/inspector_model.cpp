#include "viewmodels/inspector_model.h"

#include <cutpro/core/commands/clip_animation_commands.h>
#include <cutpro/core/commands/color_grade_commands.h>
#include <cutpro/core/commands/keyframe_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/math/blend_math.h>
#include <cutpro/core/math/clip_animation_evaluator.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/keyframe_ops.h>
#include <cutpro/core/model/speed_ramp_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/media/analysis/auto_color_analyzer.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/render/passes/cube_lut_cache.h>
#include <cutpro/render/passes/font_registry.h>
#include <cutpro/render/passes/luma_matte_cache.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <QColor>
#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] QString colorToHexRgb(const core::ColorRGBA& c) {
    const QColor qc = QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f),
                                       std::clamp(c.g, 0.0f, 1.0f),
                                       std::clamp(c.b, 0.0f, 1.0f));
    return qc.name(QColor::HexRgb).toUpper();
}

[[nodiscard]] core::ColorRGBA parseHexColorKeepAlpha(const QString& hex, float existingAlpha) {
    const QColor qc(hex.trimmed());
    if (!qc.isValid()) {
        return core::ColorRGBA{1.0f, 1.0f, 1.0f, existingAlpha};
    }
    return core::ColorRGBA{
        static_cast<float>(qc.redF()),
        static_cast<float>(qc.greenF()),
        static_cast<float>(qc.blueF()),
        existingAlpha,
    };
}

// True when an edit can change how wide the text block is.
[[nodiscard]] bool textLayoutDiffers(const core::TextClipSource& a, const core::TextClipSource& b) {
    const core::CaptionStyle& x = a.style;
    const core::CaptionStyle& y = b.style;
    return a.text != b.text || x.fontFamily != y.fontFamily || x.fontSize != y.fontSize ||
           x.bold != y.bold || x.italic != y.italic || x.letterSpacing != y.letterSpacing ||
           x.secondaryLine != y.secondaryLine;
}

// Follow-up for every edit of a text clip: the word data of a caption cue follows its text and style,
// and left- or right-aligned text keeps its aligned edge in place while its width changes.
void finishTextEdit(const core::Clip& before, core::Clip& after, const core::Sequence* seq) {
    const auto* was = std::get_if<core::TextClipSource>(&before.source);
    auto* now = std::get_if<core::TextClipSource>(&after.source);
    if (was == nullptr || now == nullptr || *was == *now) {
        return;
    }
    if (now->captionData.has_value()) {
        if (was->text != now->text) {
            now->captionData->fullText = now->text;
            now->captionData->words =
                core::wordsForEditedText(now->captionData->words, now->text, after.duration);
        }
        if (was->style != now->style) {
            now->captionData->style = now->style;
        }
    }

    const core::TextAlignment align = now->style.alignment;
    const core::Transform2D& t = after.transform;
    if (seq == nullptr || align == core::TextAlignment::Center || was->style.alignment != align ||
        !textLayoutDiffers(*was, *now) || t.position.isAnimated() || t.positionX.isAnimated() ||
        t.scale.isAnimated() || t.scaleX.isAnimated() || t.rotationDegrees.isAnimated() ||
        t.rotationDegrees.staticValue() != 0.0f || t.flipHorizontal) {
        return;
    }
    auto& raster = render::sharedTextRasterizer();
    const float scale = t.scale.staticValue().x;
    const float oldWidth = raster.measureNormalizedSize(*was, seq->width, seq->height).x * scale;
    const float newWidth = raster.measureNormalizedSize(*now, seq->width, seq->height).x * scale;
    core::Vec2 pos = t.position.staticValue();
    pos.x = core::textCenterFromAlignedEdge(
        align, core::textAlignedEdgeFromCenter(align, pos.x, oldWidth), newWidth);
    after.transform.position.setStaticValue(pos);
}

// One field of `textDesign`. `slider` edits of the same field merge into one undo step.
struct TextDesignField {
    const char* key;
    bool slider;
    QVariant (*get)(const core::CaptionStyle&);
    // False when the value is not acceptable.
    bool (*set)(core::CaptionStyle&, const QVariant&, const core::Rational& frameRate);
};

[[nodiscard]] bool setNumber(float& target, const QVariant& v, double lo, double hi) {
    bool ok = false;
    const double value = v.toDouble(&ok);
    if (!ok || !std::isfinite(value)) {
        return false;
    }
    target = static_cast<float>(std::clamp(value, lo, hi));
    return true;
}

[[nodiscard]] bool setColor(core::ColorRGBA& target, const QVariant& v) {
    const QString hex = v.toString().trimmed();
    if (!QColor::isValidColorName(hex)) {
        return false;
    }
    target = parseHexColorKeepAlpha(hex, target.a);
    return true;
}

[[nodiscard]] bool setFlag(bool& target, const QVariant& v) {
    target = v.toBool();
    return true;
}

template <typename E>
[[nodiscard]] bool setChoice(E& target, const QVariant& v, E last) {
    bool ok = false;
    const int value = v.toInt(&ok);
    if (!ok || value < 0 || value > static_cast<int>(last)) {
        return false;
    }
    target = static_cast<E>(value);
    return true;
}

#define CP_FIELD(key, slider, getExpr, setExpr)                                                    \
    TextDesignField{key,                                                                           \
                    slider,                                                                        \
                    [](const core::CaptionStyle& s) { return QVariant(getExpr); },                 \
                    [](core::CaptionStyle& s, const QVariant& v, const core::Rational& fps) {      \
                        static_cast<void>(fps);                                                    \
                        return setExpr;                                                            \
                    }}
#define CP_FLAG(key, member) CP_FIELD(key, false, s.member, setFlag(s.member, v))
#define CP_COLOR(key, member) CP_FIELD(key, false, colorToHexRgb(s.member), setColor(s.member, v))
#define CP_NUMBER(key, member, lo, hi)                                                             \
    CP_FIELD(key, true, static_cast<double>(s.member), setNumber(s.member, v, lo, hi))
#define CP_CHOICE(key, member, last)                                                               \
    CP_FIELD(key, false, static_cast<int>(s.member), setChoice(s.member, v, last))

[[nodiscard]] bool setUnitSeconds(core::CaptionStyle& s, const QVariant& v, const core::Rational& fps) {
    float seconds = 0.0f;
    if (!setNumber(seconds, v, 0.1, 20.0)) {
        return false;
    }
    s.unitAnimation.duration = core::RationalTime{
        std::max<std::int64_t>(1, std::llround(static_cast<double>(seconds) * fps.toDouble())), fps};
    return true;
}

const TextDesignField kTextDesignFields[] = {
    CP_FLAG("outlineOn", outline.enabled),
    CP_COLOR("outlineColor", outline.color),
    CP_NUMBER("outlineWidth", outline.width, 0.5, core::TextOutlineStyle::kMaxWidth),
    CP_FLAG("gradientOn", gradient.enabled),
    CP_COLOR("gradientColor", gradient.endColor),
    CP_NUMBER("gradientAngle", gradient.angleDegrees, 0.0, 360.0),
    CP_FLAG("extrudeOn", extrusion.enabled),
    CP_COLOR("extrudeColor", extrusion.color),
    CP_NUMBER("extrudeDepth", extrusion.depth, 0.0, core::TextExtrusionStyle::kMaxDepth),
    CP_NUMBER("extrudeAngle", extrusion.angleDegrees, 0.0, 360.0),
    CP_NUMBER("extrudeBevel", extrusion.bevel, 0.0, 1.0),
    CP_FLAG("secondOn", secondaryLine.enabled),
    CP_COLOR("secondColor", secondaryLine.color),
    CP_NUMBER("secondSize",
              secondaryLine.sizeScale,
              core::TextSecondaryLineStyle::kMinSizeScale,
              core::TextSecondaryLineStyle::kMaxSizeScale),
    CP_FLAG("secondBold", secondaryLine.bold),
    CP_NUMBER("secondSpacing", secondaryLine.letterSpacing, -10.0, 40.0),
    CP_CHOICE("accentType", accent.type, core::TextAccentType::Frame),
    CP_COLOR("accentColor", accent.color),
    CP_NUMBER("accentThickness", accent.thickness, 1.0, core::TextAccentStyle::kMaxThickness),
    CP_NUMBER("accentGap", accent.gap, 0.0, core::TextAccentStyle::kMaxGap),
    CP_CHOICE("unitType", unitAnimation.type, core::TextUnitAnimationType::Highlight),
    CP_CHOICE("unitUnit", unitAnimation.unit, core::TextAnimationUnit::Line),
    CP_FIELD("unitSeconds", true, s.unitAnimation.duration.toSecondsDouble(), setUnitSeconds(s, v, fps)),
    CP_NUMBER("unitIntensity", unitAnimation.intensity, 0.0, 1.0),
    CP_FLAG("unitOut", unitAnimation.animateOut),
    CP_FLAG("unitCursor", unitAnimation.showCursor),
    CP_COLOR("highlightColor", highlightColor),
    CP_FLAG("highlightPill", wordHighlightPillEnabled),
    CP_COLOR("pillColor", wordHighlightPillColor),
};

#undef CP_CHOICE
#undef CP_NUMBER
#undef CP_COLOR
#undef CP_FLAG
#undef CP_FIELD

} // namespace

InspectorModel::InspectorModel(ProjectController& projectController,
                               TimelineController& timelineController,
                               std::function<core::RationalTime()> playheadTimeProvider,
                               std::function<void(const core::RationalTime&)> seekCallback,
                               std::function<void(const core::RationalTime&, double)> previewCallback,
                               QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController),
      playheadProvider_(std::move(playheadTimeProvider)),
      seekCallback_(std::move(seekCallback)),
      previewCallback_(std::move(previewCallback)) {
    connect(&timelineController_, &TimelineController::selectionChanged, this, [this]() {
        cgLutErrorText_.clear();
        transitionMatteError_.clear();
        ++stateRevision_;
        Q_EMIT clipChanged();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        ++stateRevision_;
        Q_EMIT clipChanged();
    });
    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        ++stateRevision_;
        Q_EMIT clipChanged();
    });
}

core::RationalTime InspectorModel::currentClipLocalTime(const core::Clip& clip) const {
    const core::RationalTime zero{0, clip.duration.rate()};
    if (!playheadProvider_) {
        return zero;
    }
    const core::RationalTime raw = playheadProvider_() - clip.timelineStart;
    if (raw <= zero) {
        return zero;
    }
    if (raw >= clip.duration) {
        return clip.duration;
    }
    return raw;
}

void InspectorModel::notifyPlayheadMoved() {
    if (hasSelection()) {
        ++stateRevision_;
        Q_EMIT clipChanged();
    }
}

InspectorModel::SelectedClipContext InspectorModel::findSelected() const {
    const QString selId = timelineController_.selectedClipId();
    return selId.isEmpty() ? SelectedClipContext{} : findClip(core::ClipId{selId.toStdString()});
}

InspectorModel::SelectedClipContext InspectorModel::findClip(const core::ClipId& clipId) const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == clipId) {
                return SelectedClipContext{&t, &c};
            }
        }
    }
    return {};
}

bool InspectorModel::commitClipMutation(const std::string& mergeKey,
                                        const std::string& desc,
                                        const std::function<void(core::Clip&)>& mutator) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }

    core::Clip copy = *ctx.clip;
    mutator(copy);
    if (copy == *ctx.clip) {
        return false;
    }
    finishTextEdit(*ctx.clip, copy, projectController_.activeSequence());

    const core::ClipId targetClipId = copy.id;
    return projectController_.executeCommand(
        std::make_unique<core::ModifyClipPropertiesCommand>(
            projectController_.activeSequenceId(),
            targetClipId,
            std::move(copy),
            mergeKey,
            desc));
}

InspectorModel::SelectedTransitionContext InspectorModel::findSelectedTransition() const {
    const QString selTrId = timelineController_.selectedTransitionId();
    const core::Sequence* seq = projectController_.activeSequence();
    if (selTrId.isEmpty() || seq == nullptr) {
        return {};
    }
    const core::TransitionId tid{selTrId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Transition& tr : t.transitions) {
            if (tr.id == tid) {
                return SelectedTransitionContext{&t, &tr};
            }
        }
    }
    return {};
}

bool InspectorModel::commitTransitionMutation(
    const std::string& mergeKey,
    const std::function<void(core::Transition&)>& mutator) {
    const auto ctx = findSelectedTransition();
    if (ctx.transition == nullptr || ctx.track == nullptr || ctx.track->locked) {
        return false;
    }

    core::Transition copy = *ctx.transition;
    mutator(copy);
    if (copy == *ctx.transition) {
        return false;
    }
    const std::string scopedKey =
        mergeKey.empty() ? std::string()
                         : mergeKey + ":" + copy.id.value() + "#" +
                               std::to_string(transitionDragEpoch_);

    return projectController_.executeCommand(std::make_unique<core::SetTransitionCommand>(
        projectController_.activeSequenceId(),
        ctx.track->id,
        std::move(copy),
        scopedKey));
}

bool InspectorModel::hasSelection() const {
    return findSelected().clip != nullptr;
}

QString InspectorModel::clipName() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? QString::fromStdString(ctx.clip->name) : QString();
}

QString InspectorModel::clipTimingText() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return {};
    }
    return QStringLiteral("Start %1s  •  Dur %2s")
        .arg(ctx.clip->timelineStart.toSecondsDouble(), 0, 'f', 2)
        .arg(ctx.clip->duration.toSecondsDouble(), 0, 'f', 2);
}

bool InspectorModel::hasVideoControls() const {
    const auto ctx = findSelected();
    return ctx.track != nullptr && ctx.track->type != core::TrackType::Audio;
}

bool InspectorModel::isVisualClip() const {
    return hasVideoControls() && hasSelection();
}

bool InspectorModel::isAdjustmentClip() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr &&
           std::holds_alternative<core::AdjustmentLayerSource>(ctx.clip->source);
}

bool InspectorModel::isNestedClip() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr &&
           std::holds_alternative<core::SequenceClipSource>(ctx.clip->source);
}

QString InspectorModel::nestedSequenceId() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ns = std::get_if<core::SequenceClipSource>(&ctx.clip->source)) {
            return QString::fromStdString(ns->sequenceId.value());
        }
    }
    return {};
}

QVariantList InspectorModel::blendModes() const {
    QVariantList out;
    for (const core::BlendModeSpec& spec : core::allBlendModes()) {
        QVariantMap m;
        m.insert(QStringLiteral("mode"), static_cast<int>(spec.mode));
        m.insert(QStringLiteral("id"),
                 QString::fromUtf8(spec.id.data(), static_cast<qsizetype>(spec.id.size())));
        const QString name = QString::fromUtf8(
            spec.displayName.data(), static_cast<qsizetype>(spec.displayName.size()));
        const QString cat = QString::fromUtf8(
            spec.category.data(), static_cast<qsizetype>(spec.category.size()));
        m.insert(QStringLiteral("name"), name);
        m.insert(QStringLiteral("category"), cat);
        m.insert(QStringLiteral("label"),
                 (spec.mode == core::BlendMode::Normal)
                     ? name
                     : (cat + QStringLiteral("  •  ") + name));
        out.push_back(std::move(m));
    }
    return out;
}

int InspectorModel::blendMode() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<int>(ctx.clip->blendMode)
                                 : static_cast<int>(core::BlendMode::Normal);
}

void InspectorModel::setBlendMode(int modeCode) {
    const int clamped = std::clamp(modeCode, 0, 25);
    const auto mode = static_cast<core::BlendMode>(clamped);
    const auto* spec = core::findBlendModeSpec(mode);
    const std::string desc =
        (spec != nullptr) ? ("Set Blend Mode: " + std::string(spec->displayName))
                          : std::string("Set Blend Mode");
    (void)commitClipMutation("", desc, [mode](core::Clip& c) { c.blendMode = mode; });
}

QString InspectorModel::blendModeName() const {
    const auto* spec =
        core::findBlendModeSpec(static_cast<core::BlendMode>(std::clamp(blendMode(), 0, 25)));
    if (spec == nullptr) {
        return QStringLiteral("Normal");
    }
    return QString::fromUtf8(
        spec->displayName.data(), static_cast<qsizetype>(spec->displayName.size()));
}

bool InspectorModel::openSelectedNestedSequence() {
    const QString selId = timelineController_.selectedClipId();
    if (selId.isEmpty()) {
        return false;
    }
    return timelineController_.openNestedClipSequence(selId);
}

bool InspectorModel::isTextClip() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && std::holds_alternative<core::TextClipSource>(ctx.clip->source);
}

bool InspectorModel::isStickerClip() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && std::holds_alternative<core::StickerClipSource>(ctx.clip->source);
}

bool InspectorModel::hasAudioControls() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return false;
    }
    return std::holds_alternative<core::MediaClipSource>(ctx.clip->source) ||
           std::holds_alternative<core::SequenceClipSource>(ctx.clip->source);
}

double InspectorModel::posX() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::PositionX, currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setPosX(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -2.5, 2.5));
    commitClipMutation("clip.posX", "Adjust Position X", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::PositionX, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::posY() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::PositionY, currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setPosY(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -2.5, 2.5));
    commitClipMutation("clip.posY", "Adjust Position Y", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::PositionY, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::scale() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::ScaleX, currentClipLocalTime(*ctx.clip)))
               : 1.0;
}

void InspectorModel::setScale(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.05, 8.0));
    commitClipMutation("clip.scale", "Adjust Scale", [this, clamped](core::Clip& c) {
        const core::RationalTime local = currentClipLocalTime(c);
        core::setChannelValueAtTime(c, core::KeyframeChannelId::ScaleX, local, clamped);
        core::setChannelValueAtTime(c, core::KeyframeChannelId::ScaleY, local, clamped);
    });
}

double InspectorModel::rotationDegrees() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip,
                     core::KeyframeChannelId::RotationDegrees,
                     currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setRotationDegrees(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -3600.0, 3600.0));
    commitClipMutation("clip.rotation", "Adjust Rotation", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::RotationDegrees, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::rotateXDegrees() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip,
                     core::KeyframeChannelId::RotateXDegrees,
                     currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setRotateXDegrees(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -85.0, 85.0));
    commitClipMutation("clip.rotateX." + std::to_string(animDragEpoch_),
                       "Adjust 3D Tilt X",
                       [this, clamped](core::Clip& c) {
                           core::setChannelValueAtTime(
                               c,
                               core::KeyframeChannelId::RotateXDegrees,
                               currentClipLocalTime(c),
                               clamped);
                       });
}

double InspectorModel::rotateYDegrees() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip,
                     core::KeyframeChannelId::RotateYDegrees,
                     currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setRotateYDegrees(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -85.0, 85.0));
    commitClipMutation("clip.rotateY." + std::to_string(animDragEpoch_),
                       "Adjust 3D Tilt Y",
                       [this, clamped](core::Clip& c) {
                           core::setChannelValueAtTime(
                               c,
                               core::KeyframeChannelId::RotateYDegrees,
                               currentClipLocalTime(c),
                               clamped);
                       });
}

double InspectorModel::perspectiveStrength() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.perspectiveStrength)
                                 : 1.0;
}

void InspectorModel::setPerspectiveStrength(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 2.5));
    commitClipMutation("clip.perspective." + std::to_string(animDragEpoch_),
                       "Adjust 3D Perspective",
                       [clamped](core::Clip& c) { c.transform.perspectiveStrength = clamped; });
}

double InspectorModel::zDepthOffset() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip,
                     core::KeyframeChannelId::ZDepthOffset,
                     currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setZDepthOffset(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -1.5, 0.85));
    commitClipMutation("clip.zDepth." + std::to_string(animDragEpoch_),
                       "Adjust 3D Z Depth",
                       [this, clamped](core::Clip& c) {
                           core::setChannelValueAtTime(
                               c,
                               core::KeyframeChannelId::ZDepthOffset,
                               currentClipLocalTime(c),
                               clamped);
                       });
}

bool InspectorModel::has3DPerspective() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return false;
    }
    return ctx.clip->transform.has3DPerspective(currentClipLocalTime(*ctx.clip)) ||
           ctx.clip->transform.rotateXDegrees.isAnimated() ||
           ctx.clip->transform.rotateYDegrees.isAnimated() ||
           ctx.clip->transform.zDepthOffset.isAnimated() ||
           std::abs(ctx.clip->transform.perspectiveStrength - 1.0f) > 1e-4f;
}

bool InspectorModel::reset3DTransform() {
    return commitClipMutation({}, "Reset 3D Transform", [](core::Clip& c) {
        c.transform.rotateXDegrees = core::AnimatableProperty<float>{0.0f};
        c.transform.rotateYDegrees = core::AnimatableProperty<float>{0.0f};
        c.transform.perspectiveStrength = 1.0f;
        c.transform.zDepthOffset = core::AnimatableProperty<float>{0.0f};
    });
}

bool InspectorModel::applyQuick3DPreset(const QString& presetId) {
    const QString norm = presetId.trimmed().toLower();
    if (norm == QStringLiteral("zoom_3d_in")) {
        const bool changed =
            commitClipAnimationMutation({}, "Apply 3D Zoom In", [](core::ClipAnimationSettings& a) {
                a.comboAnimation.type = core::ClipComboAnimationType::Zoom3DIn;
                if (a.comboAnimation.intensity <= 0.01f) {
                    a.comboAnimation.intensity = 1.0f;
                }
            });
        previewSelectedAnimation(AnimationPreviewSlot::Combo);
        return changed;
    }
    if (norm == QStringLiteral("zoom_3d_out")) {
        const bool changed =
            commitClipAnimationMutation({}, "Apply 3D Zoom Out", [](core::ClipAnimationSettings& a) {
                a.comboAnimation.type = core::ClipComboAnimationType::Zoom3DOut;
                if (a.comboAnimation.intensity <= 0.01f) {
                    a.comboAnimation.intensity = 1.0f;
                }
            });
        previewSelectedAnimation(AnimationPreviewSlot::Combo);
        return changed;
    }
    if (norm == QStringLiteral("flip_3d")) {
        const bool changed = commitClipAnimationMutation(
            {}, "Apply 3D Flip Entrance", [](core::ClipAnimationSettings& a) {
                a.inAnimation.type = core::ClipInOutAnimationType::Flip3D;
                if (a.inAnimation.duration.toSecondsDouble() <= 0.05) {
                    a.inAnimation.duration = core::RationalTime{600, core::Rational{1000, 1}};
                }
                if (a.inAnimation.intensity <= 0.01f) {
                    a.inAnimation.intensity = 1.0f;
                }
            });
        previewSelectedAnimation(AnimationPreviewSlot::In);
        return changed;
    }
    if (norm == QStringLiteral("spin_3d")) {
        const bool changed =
            commitClipAnimationMutation({}, "Apply 3D Spin Loop", [](core::ClipAnimationSettings& a) {
                a.comboAnimation.type = core::ClipComboAnimationType::Spin3D;
                if (a.comboAnimation.intensity <= 0.01f) {
                    a.comboAnimation.intensity = 1.0f;
                }
            });
        previewSelectedAnimation(AnimationPreviewSlot::Combo);
        return changed;
    }
    return false;
}

bool InspectorModel::flipHorizontal() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) && ctx.clip->transform.flipHorizontal;
}

void InspectorModel::setFlipHorizontal(bool enabled) {
    commitClipMutation(
        "",
        enabled ? "Enable Horizontal Flip" : "Disable Horizontal Flip",
        [enabled](core::Clip& c) { c.transform.flipHorizontal = enabled; });
}

void InspectorModel::toggleFlipHorizontal() {
    setFlipHorizontal(!flipHorizontal());
}

bool InspectorModel::flipVertical() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) && ctx.clip->transform.flipVertical;
}

void InspectorModel::setFlipVertical(bool enabled) {
    commitClipMutation(
        "",
        enabled ? "Enable Vertical Flip" : "Disable Vertical Flip",
        [enabled](core::Clip& c) { c.transform.flipVertical = enabled; });
}

void InspectorModel::toggleFlipVertical() {
    setFlipVertical(!flipVertical());
}

double InspectorModel::opacity() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::Opacity, currentClipLocalTime(*ctx.clip)))
               : 1.0;
}

void InspectorModel::setOpacity(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 1.0));
    commitClipMutation("clip.opacity", "Adjust Opacity", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::Opacity, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::cropLeft() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::CropLeft, currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setCropLeft(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropLeft", "Adjust Crop Left", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::CropLeft, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::cropRight() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::CropRight, currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setCropRight(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropRight", "Adjust Crop Right", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::CropRight, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::cropTop() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::CropTop, currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setCropTop(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropTop", "Adjust Crop Top", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::CropTop, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::cropBottom() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip,
                     core::KeyframeChannelId::CropBottom,
                     currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setCropBottom(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropBottom", "Adjust Crop Bottom", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::CropBottom, currentClipLocalTime(c), clamped);
    });
}

// ---- Rich Text (`TextClipSource`) ----

QString InspectorModel::textContent() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return {};
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return QString::fromUtf8(ts->text.data(), static_cast<qsizetype>(ts->text.size()));
    }
    return {};
}

void InspectorModel::setTextContent(const QString& text) {
    const QByteArray u8 = text.toUtf8();
    const std::string stdText(u8.constData(), static_cast<std::size_t>(u8.size()));
    const QByteArray shortNameU8 = text.simplified().left(24).toUtf8();
    const std::string shortName(
        shortNameU8.constData(), static_cast<std::size_t>(shortNameU8.size()));

    commitClipMutation("text.content", "Edit Title Text", [&](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->text = stdText;
            if (!shortName.empty()) {
                c.name = shortName;
            }
        }
    });
}

QVariantMap InspectorModel::textDesign() const {
    const auto ctx = findSelected();
    const auto* ts =
        ctx.clip != nullptr ? std::get_if<core::TextClipSource>(&ctx.clip->source) : nullptr;
    const core::CaptionStyle style = ts != nullptr ? ts->style : core::CaptionStyle{};
    QVariantMap map;
    for (const TextDesignField& field : kTextDesignFields) {
        map.insert(QString::fromLatin1(field.key), field.get(style));
    }
    return map;
}

bool InspectorModel::setTextDesign(const QString& key, const QVariant& value) {
    const auto* field = std::find_if(std::begin(kTextDesignFields),
                                     std::end(kTextDesignFields),
                                     [&key](const auto& f) { return key == QLatin1String(f.key); });
    if (field == std::end(kTextDesignFields)) {
        return false;
    }
    bool previewUnit = false;
    if (key == QLatin1String("unitType")) {
        bool ok = false;
        const int requested = value.toInt(&ok);
        previewUnit = ok && requested > 0 &&
                      requested <= static_cast<int>(core::TextUnitAnimationType::Highlight);
    }
    const bool changed =
        commitClipMutation(field->slider ? "text.design." + std::string(field->key) : std::string(),
                           "Edit Text Design",
                           [field, &value](core::Clip& c) {
                               auto* ts = std::get_if<core::TextClipSource>(&c.source);
                               if (ts == nullptr) return;
                               core::CaptionStyle style = ts->style;
                               if (field->set(style, value, c.duration.rate())) {
                                   ts->style = std::move(style);
                               }
                           });
    if (previewUnit) {
        previewSelectedAnimation(AnimationPreviewSlot::TextUnit);
    }
    return changed;
}

bool InspectorModel::isCaptionCue() const {
    const auto ctx = findSelected();
    return ctx.track != nullptr && ctx.track->type == core::TrackType::Caption;
}

bool InspectorModel::textFontMissing() const {
    const auto ctx = findSelected();
    const auto* ts =
        ctx.clip != nullptr ? std::get_if<core::TextClipSource>(&ctx.clip->source) : nullptr;
    return ts != nullptr && !render::FontRegistry::isFamilyAvailable(ts->style.fontFamily);
}

bool InspectorModel::applyTextPreset(const core::TextPreset& preset) {
    return commitClipMutation("", "Apply " + preset.name, [&preset](core::Clip& c) {
        static_cast<void>(core::applyTextPresetToClip(preset, c)); // Other clip types stay unchanged
    });
}

core::Result<core::TextPreset> InspectorModel::textPresetFromSelection(const QString& name) const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || !std::holds_alternative<core::TextClipSource>(ctx.clip->source)) {
        return core::Err(core::ErrorCode::InvalidArgument, "Select a text clip to save it as a preset");
    }
    const core::RationalTime zero{0, ctx.clip->duration.rate()};
    const float width =
        computeSelectedBaseNormSize(*ctx.clip).x * ctx.clip->transform.evaluateScale(zero).x;
    return core::makeTextPresetFromClip(*ctx.clip, name.toStdString(), width);
}

QString InspectorModel::fontFamily() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return QStringLiteral("Segoe UI");
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return QString::fromUtf8(ts->style.fontFamily.data(),
                                 static_cast<qsizetype>(ts->style.fontFamily.size()));
    }
    return QStringLiteral("Segoe UI");
}

void InspectorModel::setFontFamily(const QString& family) {
    const QByteArray u8 = family.trimmed().toUtf8();
    if (u8.isEmpty()) return;
    const std::string stdFam(u8.constData(), static_cast<std::size_t>(u8.size()));
    commitClipMutation("", "Change Font Family", [&](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.fontFamily = stdFam;
        }
    });
}

double InspectorModel::fontSize() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 56.0;
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return static_cast<double>(ts->style.fontSize);
    }
    return 56.0;
}

void InspectorModel::setFontSize(double sizePx) {
    const auto clamped = static_cast<float>(std::clamp(sizePx, 10.0, 260.0));
    commitClipMutation("text.fontSize", "Adjust Font Size", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.fontSize = clamped;
        }
    });
}

bool InspectorModel::bold() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return false;
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return ts->style.bold;
    }
    return false;
}

void InspectorModel::setBold(bool enabled) {
    commitClipMutation("", "Toggle Bold", [enabled](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.bold = enabled;
        }
    });
}

bool InspectorModel::italic() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return false;
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return ts->style.italic;
    }
    return false;
}

void InspectorModel::setItalic(bool enabled) {
    commitClipMutation("", "Toggle Italic", [enabled](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.italic = enabled;
        }
    });
}

int InspectorModel::textAlignment() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 1;
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return static_cast<int>(ts->style.alignment);
    }
    return 1;
}

void InspectorModel::setTextAlignment(int alignCode) {
    const auto al = static_cast<core::TextAlignment>(std::clamp(alignCode, 0, 2));
    commitClipMutation("", "Change Text Alignment", [al](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.alignment = al;
        }
    });
}

double InspectorModel::letterSpacing() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 0.0;
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return static_cast<double>(ts->style.letterSpacing);
    }
    return 0.0;
}

void InspectorModel::setLetterSpacing(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, -10.0, 40.0));
    commitClipMutation("text.letterSpacing", "Adjust Letter Spacing", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.letterSpacing = clamped;
        }
    });
}

double InspectorModel::lineHeight() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 1.2;
    if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
        return static_cast<double>(ts->style.lineHeight);
    }
    return 1.2;
}

void InspectorModel::setLineHeight(double mult) {
    const auto clamped = static_cast<float>(std::clamp(mult, 0.8, 2.8));
    commitClipMutation("text.lineHeight", "Adjust Line Height", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.lineHeight = clamped;
        }
    });
}

QString InspectorModel::textFillColor() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return colorToHexRgb(ts->style.fillColor);
        }
    }
    return QStringLiteral("#FFFFFF");
}

void InspectorModel::setTextFillColor(const QString& hexColor) {
    commitClipMutation("text.fillColor", "Change Text Color", [hexColor](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.fillColor = parseHexColorKeepAlpha(hexColor, ts->style.fillColor.a);
        }
    });
}

bool InspectorModel::strokeEnabled() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return ts->style.strokeEnabled;
        }
    }
    return false;
}

void InspectorModel::setStrokeEnabled(bool enabled) {
    commitClipMutation("", "Toggle Text Stroke", [enabled](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.strokeEnabled = enabled;
        }
    });
}

QString InspectorModel::strokeColor() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return colorToHexRgb(ts->style.strokeColor);
        }
    }
    return QStringLiteral("#000000");
}

void InspectorModel::setStrokeColor(const QString& hexColor) {
    commitClipMutation("text.strokeColor", "Change Stroke Color", [hexColor](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.strokeColor = parseHexColorKeepAlpha(hexColor, ts->style.strokeColor.a);
        }
    });
}

double InspectorModel::strokeWidth() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.strokeWidth);
        }
    }
    return 2.5;
}

void InspectorModel::setStrokeWidth(double widthPx) {
    const auto clamped = static_cast<float>(std::clamp(widthPx, 0.0, 24.0));
    commitClipMutation("text.strokeWidth", "Adjust Stroke Width", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.strokeWidth = clamped;
        }
    });
}

bool InspectorModel::shadowEnabled() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return ts->style.shadow.enabled;
        }
    }
    return false;
}

void InspectorModel::setShadowEnabled(bool enabled) {
    commitClipMutation("", "Toggle Drop Shadow", [enabled](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.shadow.enabled = enabled;
        }
    });
}

QString InspectorModel::shadowColor() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return colorToHexRgb(ts->style.shadow.color);
        }
    }
    return QStringLiteral("#000000");
}

void InspectorModel::setShadowColor(const QString& hexColor) {
    commitClipMutation("text.shadowColor", "Change Shadow Color", [hexColor](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.shadow.color = parseHexColorKeepAlpha(hexColor, ts->style.shadow.color.a);
        }
    });
}

double InspectorModel::shadowOffsetX() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.shadow.offsetX);
        }
    }
    return 3.0;
}

void InspectorModel::setShadowOffsetX(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, -32.0, 32.0));
    commitClipMutation("text.shadowOffX", "Adjust Shadow Offset X", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.shadow.offsetX = clamped;
        }
    });
}

double InspectorModel::shadowOffsetY() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.shadow.offsetY);
        }
    }
    return 3.0;
}

void InspectorModel::setShadowOffsetY(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, -32.0, 32.0));
    commitClipMutation("text.shadowOffY", "Adjust Shadow Offset Y", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.shadow.offsetY = clamped;
        }
    });
}

double InspectorModel::shadowBlur() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.shadow.blurRadius);
        }
    }
    return 6.0;
}

void InspectorModel::setShadowBlur(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, 0.0, 32.0));
    commitClipMutation("text.shadowBlur", "Adjust Shadow Blur", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.shadow.blurRadius = clamped;
        }
    });
}

bool InspectorModel::boxEnabled() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return ts->style.backgroundBox.enabled;
        }
    }
    return false;
}

void InspectorModel::setBoxEnabled(bool enabled) {
    commitClipMutation("", "Toggle Background Box", [enabled](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.backgroundBox.enabled = enabled;
        }
    });
}

QString InspectorModel::boxColor() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return colorToHexRgb(ts->style.backgroundBox.color);
        }
    }
    return QStringLiteral("#000000");
}

void InspectorModel::setBoxColor(const QString& hexColor) {
    commitClipMutation("text.boxColor", "Change Box Color", [hexColor](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.backgroundBox.color =
                parseHexColorKeepAlpha(hexColor, ts->style.backgroundBox.color.a);
        }
    });
}

double InspectorModel::boxOpacity() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.backgroundBox.color.a);
        }
    }
    return 0.65;
}

void InspectorModel::setBoxOpacity(double alpha01) {
    const auto clamped = static_cast<float>(std::clamp(alpha01, 0.0, 1.0));
    commitClipMutation("text.boxOpacity", "Adjust Box Opacity", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.backgroundBox.color.a = clamped;
        }
    });
}

double InspectorModel::boxPaddingX() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.backgroundBox.paddingX);
        }
    }
    return 20.0;
}

void InspectorModel::setBoxPaddingX(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, 0.0, 80.0));
    commitClipMutation("text.boxPadX", "Adjust Box Padding X", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.backgroundBox.paddingX = clamped;
        }
    });
}

double InspectorModel::boxPaddingY() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.backgroundBox.paddingY);
        }
    }
    return 12.0;
}

void InspectorModel::setBoxPaddingY(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, 0.0, 60.0));
    commitClipMutation("text.boxPadY", "Adjust Box Padding Y", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.backgroundBox.paddingY = clamped;
        }
    });
}

double InspectorModel::boxCornerRadius() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<double>(ts->style.backgroundBox.cornerRadius);
        }
    }
    return 12.0;
}

void InspectorModel::setBoxCornerRadius(double px) {
    const auto clamped = static_cast<float>(std::clamp(px, 0.0, 60.0));
    commitClipMutation("text.boxRadius", "Adjust Box Corner Radius", [clamped](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->style.backgroundBox.cornerRadius = clamped;
        }
    });
}

core::ClipAnimationSettings InspectorModel::effectiveClipAnimation(
    const core::Clip& clip) const noexcept {
    if (clip.animation.inAnimation.type != core::ClipInOutAnimationType::None ||
        clip.animation.outAnimation.type != core::ClipInOutAnimationType::None ||
        clip.animation.comboAnimation.type != core::ClipComboAnimationType::None) {
        return clip.animation;
    }
    if (const auto* ts = std::get_if<core::TextClipSource>(&clip.source)) {
        if (ts->inAnimation.type != core::TextInOutAnimationType::None ||
            ts->outAnimation.type != core::TextInOutAnimationType::None ||
            ts->loopAnimation.type != core::TextLoopAnimationType::None) {
            core::ClipAnimationSettings legacy = clip.animation;
            legacy.inAnimation.type = static_cast<core::ClipInOutAnimationType>(
                static_cast<std::uint8_t>(ts->inAnimation.type));
            legacy.inAnimation.duration = ts->inAnimation.duration;
            legacy.outAnimation.type = static_cast<core::ClipInOutAnimationType>(
                static_cast<std::uint8_t>(ts->outAnimation.type));
            legacy.outAnimation.duration = ts->outAnimation.duration;
            legacy.comboAnimation.type = static_cast<core::ClipComboAnimationType>(
                static_cast<std::uint8_t>(ts->loopAnimation.type));
            legacy.comboAnimation.cycleDuration = ts->loopAnimation.cycleDuration;
            return legacy;
        }
    }
    return clip.animation;
}

std::optional<InspectorModel::AnimationPreviewRange> InspectorModel::animationPreviewRange(
    const core::Clip& clip, AnimationPreviewSlot slot) const {
    constexpr double kMinPreviewSeconds = 0.05;
    constexpr double kMaxWholeClipPreviewSeconds = 4.0;
    const double clipSeconds = std::max(0.0, clip.duration.toSecondsDouble());
    const auto fitDuration = [clipSeconds](double desired) {
        double seconds = std::max(kMinPreviewSeconds, desired);
        if (clipSeconds > 0.0) {
            seconds = std::min(seconds, std::max(clipSeconds, kMinPreviewSeconds));
        }
        return std::clamp(seconds, kMinPreviewSeconds, 30.0);
    };

    if (slot == AnimationPreviewSlot::TextUnit) {
        const auto* ts = std::get_if<core::TextClipSource>(&clip.source);
        if (ts == nullptr || ts->style.unitAnimation.type == core::TextUnitAnimationType::None) {
            return std::nullopt;
        }
        const core::TextUnitAnimation& unit = ts->style.unitAnimation;
        double seconds = 0.0;
        if (unit.type == core::TextUnitAnimationType::Wave) {
            seconds = std::max(0.2, unit.duration.toSecondsDouble());
        } else if (unit.type == core::TextUnitAnimationType::Highlight) {
            seconds = std::max(kMinPreviewSeconds, unit.duration.toSecondsDouble());
        } else {
            double reveal = std::max(kMinPreviewSeconds, unit.duration.toSecondsDouble());
            const double exit = unit.animateOut ? reveal : 0.0;
            if (clipSeconds > 0.0 && reveal + exit > clipSeconds) {
                reveal *= clipSeconds / (reveal + exit);
            }
            seconds = reveal;
        }
        return AnimationPreviewRange{clip.timelineStart, fitDuration(seconds)};
    }

    const core::ClipAnimationSettings settings = effectiveClipAnimation(clip);
    if (slot == AnimationPreviewSlot::Combo) {
        const core::ClipComboAnimationType type = settings.comboAnimation.type;
        if (type == core::ClipComboAnimationType::None) {
            return std::nullopt;
        }
        const bool wholeClip = type == core::ClipComboAnimationType::KenBurnsSlow ||
                               type == core::ClipComboAnimationType::Zoom3DIn ||
                               type == core::ClipComboAnimationType::Zoom3DOut;
        double seconds =
            wholeClip ? clipSeconds
                      : std::max(0.1, settings.comboAnimation.cycleDuration.toSecondsDouble());
        if (wholeClip) {
            seconds = std::min(seconds, kMaxWholeClipPreviewSeconds);
        }
        return AnimationPreviewRange{clip.timelineStart, fitDuration(seconds)};
    }

    const bool isIn = slot == AnimationPreviewSlot::In;
    const core::ClipInOutAnimation& slotAnim =
        isIn ? settings.inAnimation : settings.outAnimation;
    if (slotAnim.type == core::ClipInOutAnimationType::None) {
        return std::nullopt;
    }
    double inSeconds = (settings.inAnimation.type != core::ClipInOutAnimationType::None &&
                        settings.inAnimation.intensity > 0.0f)
                           ? std::max(0.0, settings.inAnimation.duration.toSecondsDouble())
                           : 0.0;
    double outSeconds = (settings.outAnimation.type != core::ClipInOutAnimationType::None &&
                         settings.outAnimation.intensity > 0.0f)
                            ? std::max(0.0, settings.outAnimation.duration.toSecondsDouble())
                            : 0.0;
    if (clipSeconds > 0.0 && inSeconds + outSeconds > clipSeconds) {
        const double scale = clipSeconds / (inSeconds + outSeconds);
        inSeconds *= scale;
        outSeconds *= scale;
    }
    double seconds = isIn ? inSeconds : outSeconds;
    if (seconds <= 1e-5) {
        seconds = std::max(0.0, slotAnim.duration.toSecondsDouble());
    }
    seconds = fitDuration(seconds);
    if (isIn) {
        return AnimationPreviewRange{clip.timelineStart, seconds};
    }
    const auto offsetUs = static_cast<std::int64_t>(std::llround(seconds * 1000000.0));
    const core::RationalTime clipEnd = clip.timelineStart + clip.duration;
    core::RationalTime start =
        clipEnd - core::RationalTime{offsetUs, core::Rational{1000000, 1}};
    if (start < clip.timelineStart) {
        start = clip.timelineStart;
    }
    return AnimationPreviewRange{start, seconds};
}

void InspectorModel::previewSelectedAnimation(AnimationPreviewSlot slot) {
    if (!previewCallback_) {
        return;
    }
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio) {
        return;
    }
    const auto range = animationPreviewRange(*ctx.clip, slot);
    if (!range.has_value()) {
        return;
    }
    previewCallback_(range->start, range->durationSeconds);
}

bool InspectorModel::commitClipAnimationMutation(
    const std::string& mergeKey,
    const std::string& desc,
    const std::function<void(core::ClipAnimationSettings&)>& mutator) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio) {
        return false;
    }

    const core::ClipAnimationSettings before = effectiveClipAnimation(*ctx.clip);
    core::ClipAnimationSettings updated = before;
    mutator(updated);
    if (updated == before && updated == ctx.clip->animation) {
        return false;
    }

    return projectController_.executeCommand(std::make_unique<core::SetClipAnimationCommand>(
        projectController_.activeSequenceId(),
        ctx.clip->id,
        std::move(updated),
        mergeKey,
        desc));
}

QVariantList InspectorModel::inOutAnimationPresets() const {
    const bool allowTextOnly = isTextClip();
    QVariantList out;
    for (const auto& spec : core::ClipAnimationEvaluator::inOutPresets()) {
        if (spec.textOnly && !allowTextOnly) {
            continue;
        }
        QVariantMap m;
        m.insert(QStringLiteral("code"), static_cast<int>(spec.type));
        m.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec.displayName));
        m.insert(QStringLiteral("category"), QString::fromStdString(spec.category));
        m.insert(QStringLiteral("forIn"), spec.recommendedForIn);
        m.insert(QStringLiteral("forOut"), spec.recommendedForOut);
        out.push_back(std::move(m));
    }
    return out;
}

QVariantList InspectorModel::comboAnimationPresets() const {
    QVariantList out;
    for (const auto& spec : core::ClipAnimationEvaluator::comboPresets()) {
        QVariantMap m;
        m.insert(QStringLiteral("code"), static_cast<int>(spec.type));
        m.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec.displayName));
        m.insert(QStringLiteral("category"), QString::fromStdString(spec.category));
        out.push_back(std::move(m));
    }
    return out;
}

bool InspectorModel::hasActiveClipAnimation() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return false;
    }
    return !effectiveClipAnimation(*ctx.clip).isIdentity();
}

int InspectorModel::inAnimationType() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return static_cast<int>(effectiveClipAnimation(*ctx.clip).inAnimation.type);
    }
    return 0;
}

void InspectorModel::setInAnimationType(int typeCode) {
    const auto tp = static_cast<core::ClipInOutAnimationType>(std::clamp(typeCode, 0, 18));
    (void)commitClipAnimationMutation({}, "Set Entry Animation", [tp](core::ClipAnimationSettings& a) {
        a.inAnimation.type = tp;
    });
    if (tp != core::ClipInOutAnimationType::None) {
        previewSelectedAnimation(AnimationPreviewSlot::In);
    }
}

double InspectorModel::inAnimationDuration() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return effectiveClipAnimation(*ctx.clip).inAnimation.duration.toSecondsDouble();
    }
    return 0.5;
}

void InspectorModel::setInAnimationDuration(double sec) {
    const auto ticks =
        static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.05, 5.0) * 1000.0));
    (void)commitClipAnimationMutation(
        "anim.inDur." + std::to_string(animDragEpoch_),
        "Adjust Entry Animation Duration",
        [ticks](core::ClipAnimationSettings& a) {
            a.inAnimation.duration = core::RationalTime{ticks, core::Rational{1000, 1}};
        });
}

double InspectorModel::inAnimationIntensity() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return static_cast<double>(effectiveClipAnimation(*ctx.clip).inAnimation.intensity);
    }
    return 1.0;
}

void InspectorModel::setInAnimationIntensity(double intensity01) {
    const float clamped = std::clamp(static_cast<float>(intensity01), 0.0f, 1.0f);
    (void)commitClipAnimationMutation(
        "anim.inInt." + std::to_string(animDragEpoch_),
        "Adjust Entry Animation Intensity",
        [clamped](core::ClipAnimationSettings& a) { a.inAnimation.intensity = clamped; });
}

int InspectorModel::outAnimationType() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return static_cast<int>(effectiveClipAnimation(*ctx.clip).outAnimation.type);
    }
    return 0;
}

void InspectorModel::setOutAnimationType(int typeCode) {
    const auto tp = static_cast<core::ClipInOutAnimationType>(std::clamp(typeCode, 0, 18));
    (void)commitClipAnimationMutation({}, "Set Exit Animation", [tp](core::ClipAnimationSettings& a) {
        a.outAnimation.type = tp;
    });
    if (tp != core::ClipInOutAnimationType::None) {
        previewSelectedAnimation(AnimationPreviewSlot::Out);
    }
}

double InspectorModel::outAnimationDuration() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return effectiveClipAnimation(*ctx.clip).outAnimation.duration.toSecondsDouble();
    }
    return 0.5;
}

void InspectorModel::setOutAnimationDuration(double sec) {
    const auto ticks =
        static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.05, 5.0) * 1000.0));
    (void)commitClipAnimationMutation(
        "anim.outDur." + std::to_string(animDragEpoch_),
        "Adjust Exit Animation Duration",
        [ticks](core::ClipAnimationSettings& a) {
            a.outAnimation.duration = core::RationalTime{ticks, core::Rational{1000, 1}};
        });
}

double InspectorModel::outAnimationIntensity() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return static_cast<double>(effectiveClipAnimation(*ctx.clip).outAnimation.intensity);
    }
    return 1.0;
}

void InspectorModel::setOutAnimationIntensity(double intensity01) {
    const float clamped = std::clamp(static_cast<float>(intensity01), 0.0f, 1.0f);
    (void)commitClipAnimationMutation(
        "anim.outInt." + std::to_string(animDragEpoch_),
        "Adjust Exit Animation Intensity",
        [clamped](core::ClipAnimationSettings& a) { a.outAnimation.intensity = clamped; });
}

int InspectorModel::loopAnimationType() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return static_cast<int>(effectiveClipAnimation(*ctx.clip).comboAnimation.type);
    }
    return 0;
}

void InspectorModel::setLoopAnimationType(int typeCode) {
    const auto tp = static_cast<core::ClipComboAnimationType>(std::clamp(typeCode, 0, 13));
    (void)commitClipAnimationMutation(
        {}, "Set Combo / Camera Animation", [tp](core::ClipAnimationSettings& a) {
            a.comboAnimation.type = tp;
        });
    if (tp != core::ClipComboAnimationType::None) {
        previewSelectedAnimation(AnimationPreviewSlot::Combo);
    }
}

double InspectorModel::loopAnimationDuration() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return effectiveClipAnimation(*ctx.clip).comboAnimation.cycleDuration.toSecondsDouble();
    }
    return 1.5;
}

void InspectorModel::setLoopAnimationDuration(double sec) {
    const auto ticks =
        static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.15, 8.0) * 1000.0));
    (void)commitClipAnimationMutation(
        "anim.loopDur." + std::to_string(animDragEpoch_),
        "Adjust Combo Cycle Duration",
        [ticks](core::ClipAnimationSettings& a) {
            a.comboAnimation.cycleDuration = core::RationalTime{ticks, core::Rational{1000, 1}};
        });
}

double InspectorModel::loopAnimationIntensity() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        return static_cast<double>(effectiveClipAnimation(*ctx.clip).comboAnimation.intensity);
    }
    return 1.0;
}

void InspectorModel::setLoopAnimationIntensity(double intensity01) {
    const float clamped = std::clamp(static_cast<float>(intensity01), 0.0f, 1.0f);
    (void)commitClipAnimationMutation(
        "anim.loopInt." + std::to_string(animDragEpoch_),
        "Adjust Combo Animation Intensity",
        [clamped](core::ClipAnimationSettings& a) { a.comboAnimation.intensity = clamped; });
}

void InspectorModel::beginAnimDrag() {
    ++animDragEpoch_;
}

void InspectorModel::endAnimDrag() {
    ++animDragEpoch_;
}

bool InspectorModel::resetClipAnimations() {
    return commitClipAnimationMutation({}, "Reset Clip Animations", [](core::ClipAnimationSettings& a) {
        a = core::ClipAnimationSettings{};
    });
}

// ---- Custom Curved Spatial Motion Path (`PositionX` + `PositionY`) ----

void InspectorModel::setShowMotionPath(bool show) {
    if (showMotionPath_ == show) {
        return;
    }
    showMotionPath_ = show;
    Q_EMIT motionPathChanged();
}

int InspectorModel::motionPathWaypointCount() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->type == core::TrackType::Audio) {
        return 0;
    }
    return static_cast<int>(core::collectMotionPathWaypoints(*ctx.clip).size());
}

bool InspectorModel::hasMotionPath() const {
    return motionPathWaypointCount() >= 2;
}

bool InspectorModel::addMotionPathWaypointAtPlayhead() {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio) {
        return false;
    }
    const core::RationalTime local = currentClipLocalTime(*ctx.clip);
    const core::Vec2 curPos = ctx.clip->transform.evaluatePosition(local);

    core::Clip updated = *ctx.clip;
    (void)core::upsertChannelKeyframe(
        updated,
        core::KeyframeChannelId::PositionX,
        core::Keyframe<float>{
            local, curPos.x, core::InterpolationMode::Bezier, core::TangentMode::Smooth});
    (void)core::upsertChannelKeyframe(
        updated,
        core::KeyframeChannelId::PositionY,
        core::Keyframe<float>{
            local, curPos.y, core::InterpolationMode::Bezier, core::TangentMode::Smooth});

    if (updated == *ctx.clip) {
        return false;
    }
    if (core::collectMotionPathWaypoints(updated).size() >= 2U) {
        setShowMotionPath(true);
    }
    const core::ClipId targetClipId = updated.id;
    return projectController_.executeCommand(std::make_unique<core::EditClipKeyframesCommand>(
        projectController_.activeSequenceId(),
        targetClipId,
        std::move(updated),
        "",
        "Add Motion Path Point"));
}

QVariantMap InspectorModel::computeViewportMotionPath(double viewportW,
                                                      double viewportH,
                                                      double marginPx) const {
    QVariantMap out;
    const auto ctx = findSelected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (!showMotionPath_ || ctx.clip == nullptr || ctx.track == nullptr ||
        ctx.track->type == core::TrackType::Audio || seq == nullptr ||
        viewportW < 8.0 || viewportH < 8.0) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }

    const auto waypoints = core::collectMotionPathWaypoints(*ctx.clip);
    if (waypoints.size() < 2U) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }

    const float seqAspect =
        (seq->height > 0) ? (static_cast<float>(seq->width) / static_cast<float>(seq->height))
                          : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    const core::RationalTime localTime = currentClipLocalTime(*ctx.clip);
    const core::Vec2 anchorNorm = ctx.clip->transform.anchor.evaluate(localTime);
    const core::Vec2 baseNorm = computeSelectedBaseNormSize(*ctx.clip);

    const auto sampledNorm = core::sampleMotionPathCurve(*ctx.clip, 20U);
    QVariantList curvePts;
    curvePts.reserve(static_cast<qsizetype>(sampledNorm.size()));
    for (const core::Vec2& normPt : sampledNorm) {
        const core::Vec2 vpx = core::ViewportGizmoMapper::positionOffsetToAnchorViewport(
            normPt, anchorNorm, baseNorm, canvasRect);
        QVariantMap pt;
        pt.insert(QStringLiteral("x"), static_cast<double>(vpx.x));
        pt.insert(QStringLiteral("y"), static_cast<double>(vpx.y));
        curvePts.push_back(std::move(pt));
    }

    const double localSec = localTime.toSecondsDouble();
    QVariantList wpList;
    wpList.reserve(static_cast<qsizetype>(waypoints.size()));
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
        const core::Vec2 vpx = core::ViewportGizmoMapper::positionOffsetToAnchorViewport(
            waypoints[i].position, anchorNorm, baseNorm, canvasRect);
        QVariantMap wp;
        wp.insert(QStringLiteral("index"), static_cast<int>(i));
        wp.insert(QStringLiteral("x"), static_cast<double>(vpx.x));
        wp.insert(QStringLiteral("y"), static_cast<double>(vpx.y));
        wp.insert(QStringLiteral("timeSec"), waypoints[i].localTime.toSecondsDouble());
        wp.insert(QStringLiteral("atPlayhead"),
                  std::abs(waypoints[i].localTime.toSecondsDouble() - localSec) <= 0.025);
        wpList.push_back(std::move(wp));
    }

    const core::Vec2 curPos = ctx.clip->transform.evaluatePosition(localTime);
    const core::Vec2 curVpx = core::ViewportGizmoMapper::positionOffsetToAnchorViewport(
        curPos, anchorNorm, baseNorm, canvasRect);

    out.insert(QStringLiteral("visible"), true);
    out.insert(QStringLiteral("locked"), ctx.track->locked);
    out.insert(QStringLiteral("curvePoints"), std::move(curvePts));
    out.insert(QStringLiteral("waypoints"), std::move(wpList));
    out.insert(QStringLiteral("playheadX"), static_cast<double>(curVpx.x));
    out.insert(QStringLiteral("playheadY"), static_cast<double>(curVpx.y));
    return out;
}

int InspectorModel::hitTestMotionPathWaypoint(double vx,
                                              double vy,
                                              double viewportW,
                                              double viewportH,
                                              double marginPx) const {
    const auto ctx = findSelected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (!showMotionPath_ || ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio || seq == nullptr ||
        viewportW < 8.0 || viewportH < 8.0) {
        return -1;
    }

    const auto waypoints = core::collectMotionPathWaypoints(*ctx.clip);
    if (waypoints.size() < 2U) {
        return -1;
    }

    const float seqAspect =
        (seq->height > 0) ? (static_cast<float>(seq->width) / static_cast<float>(seq->height))
                          : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    const core::RationalTime localTime = currentClipLocalTime(*ctx.clip);
    const core::Vec2 anchorNorm = ctx.clip->transform.anchor.evaluate(localTime);
    const core::Vec2 baseNorm = computeSelectedBaseNormSize(*ctx.clip);

    constexpr float kHitRadiusSq = 10.0f * 10.0f;
    int bestIndex = -1;
    float bestDistSq = kHitRadiusSq;
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
        const core::Vec2 vpx = core::ViewportGizmoMapper::positionOffsetToAnchorViewport(
            waypoints[i].position, anchorNorm, baseNorm, canvasRect);
        const float dx = static_cast<float>(vx) - vpx.x;
        const float dy = static_cast<float>(vy) - vpx.y;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= bestDistSq) {
            bestDistSq = d2;
            bestIndex = static_cast<int>(i);
        }
    }
    return bestIndex;
}

bool InspectorModel::dragMotionPathWaypoint(int waypointIndex,
                                            double vx,
                                            double vy,
                                            double viewportW,
                                            double viewportH,
                                            double marginPx) {
    const auto ctx = findSelected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio || seq == nullptr ||
        waypointIndex < 0 || viewportW < 8.0 || viewportH < 8.0) {
        return false;
    }

    const float seqAspect =
        (seq->height > 0) ? (static_cast<float>(seq->width) / static_cast<float>(seq->height))
                          : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    const core::RationalTime localTime = currentClipLocalTime(*ctx.clip);
    const core::Vec2 anchorNorm = ctx.clip->transform.anchor.evaluate(localTime);
    const core::Vec2 baseNorm = computeSelectedBaseNormSize(*ctx.clip);
    core::Vec2 solvedPos = core::ViewportGizmoMapper::anchorViewportToPositionOffset(
        core::Vec2{static_cast<float>(vx), static_cast<float>(vy)},
        anchorNorm,
        baseNorm,
        canvasRect);
    solvedPos.x = std::clamp(solvedPos.x, -2.5f, 2.5f);
    solvedPos.y = std::clamp(solvedPos.y, -2.5f, 2.5f);

    return projectController_.executeCommand(std::make_unique<core::MoveMotionPathWaypointCommand>(
        projectController_.activeSequenceId(),
        ctx.clip->id,
        static_cast<std::size_t>(waypointIndex),
        solvedPos,
        "gizmo.mpath." + std::to_string(gizmoInteractionEpoch_)));
}

// ---- Sticker (`StickerClipSource`) ----

bool InspectorModel::stickerLoop() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ss = std::get_if<core::StickerClipSource>(&ctx.clip->source)) {
            return ss->loopAnimation;
        }
    }
    return true;
}

void InspectorModel::setStickerLoop(bool loop) {
    commitClipMutation("", "Toggle Sticker Loop", [loop](core::Clip& c) {
        if (auto* ss = std::get_if<core::StickerClipSource>(&c.source)) {
            ss->loopAnimation = loop;
        }
    });
}

double InspectorModel::stickerPlaybackRate() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ss = std::get_if<core::StickerClipSource>(&ctx.clip->source)) {
            return ss->playbackRate;
        }
    }
    return 1.0;
}

void InspectorModel::setStickerPlaybackRate(double rate) {
    const double clamped = std::clamp(rate, 0.1, 8.0);
    commitClipMutation("sticker.rate", "Adjust Sticker Speed", [clamped](core::Clip& c) {
        if (auto* ss = std::get_if<core::StickerClipSource>(&c.source)) {
            ss->playbackRate = clamped;
        }
    });
}

// ---- Speed, Reverse & Freeze Frame (`TimeRemap`) ----

bool InspectorModel::hasSpeedControls() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame()) {
        return false;
    }
    if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&ctx.clip->source)) {
        const auto aIt = projectController_.project().assets.find(mediaSrc->assetId);
        if (aIt != projectController_.project().assets.end() &&
            aIt->second.kind == core::MediaKind::Image) {
            return false;
        }
        return true;
    }
    return std::holds_alternative<core::SequenceClipSource>(ctx.clip->source);
}

bool InspectorModel::isFreezeClip() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && ctx.clip->timeRemap.isFreezeFrame();
}

int InspectorModel::speedMode() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame()) {
        return 0;
    }
    return (ctx.clip->timeRemap.mode == core::TimeRemapMode::SpeedRampCurve) ? 1 : 0;
}

void InspectorModel::setSpeedMode(int modeCode) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame() ||
        (ctx.track != nullptr && ctx.track->locked)) {
        return;
    }
    if (modeCode == 1) {
        if (ctx.clip->timeRemap.mode == core::TimeRemapMode::SpeedRampCurve &&
            ctx.clip->timeRemap.speedCurve.isAnimated()) {
            return;
        }
        core::TimeRemap desired = ctx.clip->timeRemap;
        desired.mode = core::TimeRemapMode::SpeedRampCurve;
        if (!desired.speedCurve.isAnimated()) {
            const double baseSpd = std::clamp(desired.rate,
                                              core::TimeRemap::kMinRampSpeed,
                                              core::TimeRemap::kMaxRampSpeed);
            desired.speedCurve = core::SpeedRampPresetCatalog::buildFlatEditableCurve(baseSpd);
        }
        selectedRampNodeIndex_ = 1;
        const core::ClipId targetClipId = ctx.clip->id;
        core::SetTimeRemapOptions opts;
        opts.affectLinkedClips = true;
        opts.propagateSyncLock = true;
        (void)projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
            projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
    } else {
        if (ctx.clip->timeRemap.mode == core::TimeRemapMode::Constant) {
            return;
        }
        (void)resetSpeedRampToConstant(
            std::clamp(ctx.clip->timeRemap.rate,
                       core::TimeRemap::kMinConstantRate,
                       core::TimeRemap::kMaxConstantRate));
    }
}

bool InspectorModel::isSpeedRamp() const {
    return speedMode() == 1;
}

double InspectorModel::clipSpeed() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return 1.0;
    }
    if (ctx.clip->timeRemap.isFreezeFrame()) {
        return 0.0;
    }
    return std::clamp(ctx.clip->timeRemap.rate,
                      core::TimeRemap::kMinConstantRate,
                      core::TimeRemap::kMaxConstantRate);
}

void InspectorModel::setClipSpeed(double rate) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame()) {
        return;
    }
    const double clamped = std::clamp(
        rate, core::TimeRemap::kMinConstantRate, core::TimeRemap::kMaxConstantRate);
    if (ctx.clip->timeRemap.mode == core::TimeRemapMode::Constant &&
        std::abs(ctx.clip->timeRemap.rate - clamped) < 1e-4) {
        return;
    }
    (void)timelineController_.setClipSpeed(
        QString::fromStdString(ctx.clip->id.value()), clamped, /*coalesce=*/true);
}

double InspectorModel::instantaneousSpeed() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return 1.0;
    }
    return ctx.clip->timeRemap.evaluateInstantaneousSpeed(
        currentClipLocalTime(*ctx.clip), ctx.clip->duration);
}

double InspectorModel::playheadClipNormalizedU() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return 0.0;
    }
    const double durSec = std::max(1e-6, ctx.clip->duration.toSecondsDouble());
    return std::clamp(currentClipLocalTime(*ctx.clip).toSecondsDouble() / durSec, 0.0, 1.0);
}

bool InspectorModel::applySpeedPreset(double rate) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame()) {
        return false;
    }
    const double clamped = std::clamp(
        rate, core::TimeRemap::kMinConstantRate, core::TimeRemap::kMaxConstantRate);
    return timelineController_.setClipSpeed(
        QString::fromStdString(ctx.clip->id.value()), clamped, /*coalesce=*/false);
}

bool InspectorModel::applySpeedRampPreset(const QString& presetId) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame() ||
        (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }
    const auto curveRes =
        core::SpeedRampPresetCatalog::buildSpeedCurve(presetId.trimmed().toUtf8().toStdString());
    if (!curveRes.hasValue()) {
        return false;
    }

    core::TimeRemap desired = ctx.clip->timeRemap;
    desired.mode = core::TimeRemapMode::SpeedRampCurve;
    desired.speedCurve = curveRes.value();
    selectedRampNodeIndex_ =
        (desired.speedCurve.keyframeCount() >= 2) ? 1 : 0;

    const core::ClipId targetClipId = ctx.clip->id;
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
}

bool InspectorModel::resetSpeedRampToConstant(double rate) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame() ||
        (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }
    core::TimeRemap desired = ctx.clip->timeRemap;
    desired.mode = core::TimeRemapMode::Constant;
    desired.rate = std::clamp(
        rate, core::TimeRemap::kMinConstantRate, core::TimeRemap::kMaxConstantRate);
    desired.speedCurve = core::AnimatableProperty<double>{1.0};

    const core::ClipId targetClipId = ctx.clip->id;
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
}

void InspectorModel::beginSpeedRampDrag() {
    ++speedRampDragEpoch_;
}

void InspectorModel::endSpeedRampDrag() {
    ++speedRampDragEpoch_;
}

void InspectorModel::selectSpeedRampNode(int index) {
    if (selectedRampNodeIndex_ == index) {
        return;
    }
    selectedRampNodeIndex_ = index;
    ++stateRevision_;
    Q_EMIT clipChanged();
}

bool InspectorModel::updateSpeedRampNode(int index,
                                         double normalizedU,
                                         double speedMultiplier,
                                         bool coalesce) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame() ||
        (ctx.track != nullptr && ctx.track->locked) || index < 0) {
        return false;
    }

    core::TimeRemap desired = ctx.clip->timeRemap;
    desired.mode = core::TimeRemapMode::SpeedRampCurve;
    if (!desired.speedCurve.isAnimated()) {
        desired.speedCurve = core::SpeedRampPresetCatalog::buildFlatEditableCurve(desired.rate);
    }

    std::vector<core::Keyframe<double>> kfs = desired.speedCurve.keyframes();
    const auto uIdx = static_cast<std::size_t>(index);
    if (uIdx >= kfs.size()) {
        return false;
    }

    const core::Rational uRate = core::TimeRemap::normalizedCurveRate();
    double clampedU = std::clamp(normalizedU, 0.0, 1.0);
    if (uIdx == 0U) {
        clampedU = 0.0;
    } else if (uIdx + 1U == kfs.size()) {
        clampedU = 1.0;
    } else {
        const double minU = kfs[uIdx - 1U].time.toSecondsDouble() + 0.02;
        const double maxU = kfs[uIdx + 1U].time.toSecondsDouble() - 0.02;
        clampedU = std::clamp(clampedU, minU, std::max(minU, maxU));
    }

    kfs[uIdx].time =
        core::RationalTime{static_cast<std::int64_t>(std::llround(clampedU * 1000000.0)), uRate};
    kfs[uIdx].value = std::clamp(
        speedMultiplier, core::TimeRemap::kMinRampSpeed, core::TimeRemap::kMaxRampSpeed);
    desired.speedCurve.setKeyframes(std::move(kfs));
    desired.speedCurve.recomputeSmoothTangents();

    if (desired == ctx.clip->timeRemap) {
        return false;
    }

    selectedRampNodeIndex_ = index;
    const core::ClipId targetClipId = ctx.clip->id;
    const std::string mergeKey =
        coalesce ? ("speedramp.node." + std::to_string(speedRampDragEpoch_)) : std::string{};
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts, mergeKey));
}

bool InspectorModel::addSpeedRampNode(double normalizedU, double speedMultiplier) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame() ||
        (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }

    core::TimeRemap desired = ctx.clip->timeRemap;
    desired.mode = core::TimeRemapMode::SpeedRampCurve;
    if (!desired.speedCurve.isAnimated()) {
        desired.speedCurve = core::SpeedRampPresetCatalog::buildFlatEditableCurve(desired.rate);
    }

    const double clampedU = std::clamp(normalizedU, 0.02, 0.98);
    const double clampedSpd = std::clamp(
        speedMultiplier, core::TimeRemap::kMinRampSpeed, core::TimeRemap::kMaxRampSpeed);
    const core::Rational uRate = core::TimeRemap::normalizedCurveRate();
    const auto inserted = desired.speedCurve.upsertKeyframe(core::Keyframe<double>{
        core::RationalTime{static_cast<std::int64_t>(std::llround(clampedU * 1000000.0)), uRate},
        clampedSpd,
        core::InterpolationMode::Bezier,
        core::TangentMode::Smooth,
    });
    desired.speedCurve.recomputeSmoothTangents();
    selectedRampNodeIndex_ = static_cast<int>(inserted);

    const core::ClipId targetClipId = ctx.clip->id;
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
}

bool InspectorModel::removeSpeedRampNode(int index) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || !ctx.clip->timeRemap.isSpeedRamp() ||
        (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }

    core::TimeRemap desired = ctx.clip->timeRemap;
    std::vector<core::Keyframe<double>> kfs = desired.speedCurve.keyframes();
    // Keep boundary endpoints `0` (`u=0`) and `size-1` (`u=1`) intact
    if (index <= 0 || static_cast<std::size_t>(index + 1) >= kfs.size() || kfs.size() <= 2U) {
        return false;
    }

    kfs.erase(kfs.begin() + index);
    desired.speedCurve.setKeyframes(std::move(kfs));
    desired.speedCurve.recomputeSmoothTangents();
    selectedRampNodeIndex_ = std::clamp(
        selectedRampNodeIndex_, 0, static_cast<int>(desired.speedCurve.keyframeCount()) - 1);

    const core::ClipId targetClipId = ctx.clip->id;
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
}

bool InspectorModel::setSpeedRampNodeSmooth(int index, bool smoothBezier) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || !ctx.clip->timeRemap.isSpeedRamp() ||
        (ctx.track != nullptr && ctx.track->locked) || index < 0) {
        return false;
    }
    core::TimeRemap desired = ctx.clip->timeRemap;
    const auto uIdx = static_cast<std::size_t>(index);
    if (uIdx >= desired.speedCurve.keyframeCount()) {
        return false;
    }
    if (smoothBezier) {
        desired.speedCurve.setKeyframeTangentMode(uIdx, core::TangentMode::Smooth);
    } else {
        desired.speedCurve.setKeyframeInterpolation(uIdx, core::InterpolationMode::Linear);
    }
    if (desired == ctx.clip->timeRemap) {
        return false;
    }

    const core::ClipId targetClipId = ctx.clip->id;
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
}

void InspectorModel::seekClipNormalizedU(double u01) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || !seekCallback_) {
        return;
    }
    const double u = std::clamp(u01, 0.0, 1.0);
    const double localSec = u * std::max(0.0, ctx.clip->duration.toSecondsDouble());
    const auto us = static_cast<std::int64_t>(std::llround(localSec * 1000000.0));
    seekCallback_(ctx.clip->timelineStart + core::RationalTime{us, core::Rational{1000000, 1}});
}

bool InspectorModel::preservePitch() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->timeRemap.preservePitch : true;
}

void InspectorModel::setPreservePitch(bool enabled) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame() ||
        (ctx.track != nullptr && ctx.track->locked)) {
        return;
    }
    if (ctx.clip->timeRemap.preservePitch == enabled) {
        return;
    }
    core::TimeRemap desired = ctx.clip->timeRemap;
    desired.preservePitch = enabled;
    const core::ClipId targetClipId = ctx.clip->id;
    core::SetTimeRemapOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    (void)projectController_.executeCommand(std::make_unique<core::SetTimeRemapRampCommand>(
        projectController_.activeSequenceId(), targetClipId, std::move(desired), opts));
}

bool InspectorModel::clipReversed() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && !ctx.clip->timeRemap.isFreezeFrame() &&
           ctx.clip->timeRemap.reverse;
}

void InspectorModel::setClipReversed(bool reversed) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame()) {
        return;
    }
    if (ctx.clip->timeRemap.reverse == reversed) {
        return;
    }
    (void)timelineController_.setClipReverse(
        QString::fromStdString(ctx.clip->id.value()), reversed);
}

int InspectorModel::frameBlendMode() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return 0;
    }
    return static_cast<int>(ctx.clip->timeRemap.frameBlend);
}

void InspectorModel::setFrameBlendMode(int modeCode) {
    const auto mode = static_cast<core::FrameBlendMode>(std::clamp(modeCode, 0, 2));
    commitClipMutation("", "Set Slow-Motion Frame Sampling", [mode](core::Clip& c) {
        c.timeRemap.frameBlend = mode;
    });
}

double InspectorModel::sourceSpanSeconds() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->timeRemap.isFreezeFrame()) {
        return 0.0;
    }
    return ctx.clip->timeRemap.effectiveSourceSpan(ctx.clip->duration).toSecondsDouble();
}

double InspectorModel::clipDurationSeconds() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->duration.toSecondsDouble() : 0.0;
}

QString InspectorModel::speedDurationSummaryText() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return {};
    }
    if (ctx.clip->timeRemap.isFreezeFrame()) {
        const double frozenSec = ctx.clip->timeRemap.frozenSourceTime.has_value()
                                     ? ctx.clip->timeRemap.frozenSourceTime->toSecondsDouble()
                                     : ctx.clip->sourceIn.toSecondsDouble();
        return QStringLiteral("Held Source Frame: %1s  •  Hold Duration: %2s")
            .arg(frozenSec, 0, 'f', 2)
            .arg(ctx.clip->duration.toSecondsDouble(), 0, 'f', 2);
    }
    QString summary = QStringLiteral("Source Span: %1s  →  Synced Timeline: %2s")
                          .arg(sourceSpanSeconds(), 0, 'f', 2)
                          .arg(clipDurationSeconds(), 0, 'f', 2);
    if (!ctx.clip->timeRemap.isSpeedRamp() && ctx.clip->timeRemap.rate > 8.0) {
        summary += QStringLiteral("  (Audio muted > 8x)");
    } else if (ctx.clip->timeRemap.isSpeedRamp()) {
        summary += QStringLiteral("  (Avg %1x)")
                       .arg(ctx.clip->timeRemap.averageNormalizedSpeed(), 0, 'f', 2);
    }
    return summary;
}

QVariantList InspectorModel::speedRampPresets() const {
    QVariantList out;
    for (const auto& spec : core::SpeedRampPresetCatalog::allPresets()) {
        QVariantMap item;
        item.insert(QStringLiteral("id"),
                    QString::fromUtf8(spec.id.data(), static_cast<qsizetype>(spec.id.size())));
        item.insert(QStringLiteral("name"),
                    QString::fromUtf8(spec.displayName.data(),
                                      static_cast<qsizetype>(spec.displayName.size())));
        item.insert(QStringLiteral("description"),
                    QString::fromUtf8(spec.description.data(),
                                      static_cast<qsizetype>(spec.description.size())));
        out.push_back(std::move(item));
    }
    return out;
}

QVariantList InspectorModel::speedRampNodes() const {
    QVariantList out;
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || !ctx.clip->timeRemap.isSpeedRamp()) {
        return out;
    }
    const auto& kfs = ctx.clip->timeRemap.speedCurve.keyframes();
    const double durSec = std::max(0.0, ctx.clip->duration.toSecondsDouble());
    out.reserve(static_cast<qsizetype>(kfs.size()));
    for (std::size_t i = 0; i < kfs.size(); ++i) {
        const double u = std::clamp(kfs[i].time.toSecondsDouble(), 0.0, 1.0);
        QVariantMap node;
        node.insert(QStringLiteral("index"), static_cast<int>(i));
        node.insert(QStringLiteral("u"), u);
        node.insert(QStringLiteral("timeSec"), u * durSec);
        node.insert(QStringLiteral("speed"), kfs[i].value);
        node.insert(QStringLiteral("interpolation"), static_cast<int>(kfs[i].interpolation));
        node.insert(QStringLiteral("tangentMode"), static_cast<int>(kfs[i].tangentMode));
        node.insert(QStringLiteral("selected"), static_cast<int>(i) == selectedRampNodeIndex_);
        node.insert(QStringLiteral("isBoundary"), i == 0U || (i + 1U == kfs.size()));
        out.push_back(std::move(node));
    }
    return out;
}

QVariantList InspectorModel::speedRampSamples() const {
    QVariantList out;
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || !ctx.clip->timeRemap.isSpeedRamp()) {
        return out;
    }
    constexpr int kSteps = 96;
    out.reserve(kSteps + 1);
    for (int i = 0; i <= kSteps; ++i) {
        const double u = static_cast<double>(i) / static_cast<double>(kSteps);
        QVariantMap pt;
        pt.insert(QStringLiteral("u"), u);
        pt.insert(QStringLiteral("speed"), ctx.clip->timeRemap.evaluateNormalizedSpeed(u));
        out.push_back(std::move(pt));
    }
    return out;
}

// ---- 1-Click Visual Filter (`cutpro.filter`) ----

bool InspectorModel::hasActiveFilter() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return false;
    return core::FilterPresetCatalog::evaluateClipFilter(
               *ctx.clip, core::RationalTime{0, core::kRate30})
        .has_value();
}

QString InspectorModel::activeFilterId() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return {};
    if (const auto opt = core::FilterPresetCatalog::evaluateClipFilter(
            *ctx.clip, core::RationalTime{0, core::kRate30});
        opt.has_value()) {
        return QString::fromStdString(opt->presetId);
    }
    return {};
}

void InspectorModel::setActiveFilterId(const QString& presetId) {
    const QString trimmed = presetId.trimmed();
    if (trimmed.isEmpty()) {
        clearFilter();
        return;
    }
    applyFilterPreset(trimmed, hasActiveFilter() ? filterIntensity() : 1.0);
}

QString InspectorModel::activeFilterName() const {
    const auto id = activeFilterId();
    if (id.isEmpty()) return QStringLiteral("None");
    if (const auto* spec = core::FilterPresetCatalog::findPreset(id.toStdString())) {
        return QString::fromStdString(spec->displayName);
    }
    return id;
}

bool InspectorModel::filterEnabled() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return false;
    if (const auto opt = core::FilterPresetCatalog::evaluateClipFilter(
            *ctx.clip, core::RationalTime{0, core::kRate30});
        opt.has_value()) {
        return opt->enabled;
    }
    return false;
}

void InspectorModel::setFilterEnabled(bool enabled) {
    const auto id = activeFilterId();
    if (id.isEmpty()) return;
    const float curInt = static_cast<float>(filterIntensity());
    const std::string stdId = id.toStdString();
    commitClipMutation("", "Toggle Clip Filter", [stdId, curInt, enabled](core::Clip& c) {
        core::FilterPresetCatalog::setOrUpdateClipFilter(c, stdId, curInt, enabled);
    });
}

double InspectorModel::filterIntensity() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 1.0;
    if (const auto opt = core::FilterPresetCatalog::evaluateClipFilter(
            *ctx.clip, core::RationalTime{0, core::kRate30});
        opt.has_value()) {
        return static_cast<double>(opt->intensity);
    }
    return 1.0;
}

void InspectorModel::setFilterIntensity(double intensity01) {
    const auto id = activeFilterId();
    if (id.isEmpty()) return;
    const auto clamped = static_cast<float>(std::clamp(intensity01, 0.0, 1.0));
    const bool en = filterEnabled();
    const std::string stdId = id.toStdString();
    commitClipMutation("clip.filterIntensity",
                       "Adjust Filter Intensity",
                       [stdId, clamped, en](core::Clip& c) {
                           core::FilterPresetCatalog::setOrUpdateClipFilter(c, stdId, clamped, en);
                       });
}

bool InspectorModel::applyFilterPreset(const QString& presetId, double intensity) {
    const std::string stdId = presetId.trimmed().toUtf8().toStdString();
    if (core::FilterPresetCatalog::findPreset(stdId) == nullptr) {
        return false;
    }
    const auto clamped = static_cast<float>(std::clamp(intensity, 0.0, 1.0));
    return commitClipMutation(
        "", "Apply Filter Preset", [stdId, clamped](core::Clip& c) {
            core::FilterPresetCatalog::setOrUpdateClipFilter(c, stdId, clamped, true);
        });
}

bool InspectorModel::clearFilter() {
    return commitClipMutation("", "Remove Clip Filter", [](core::Clip& c) {
        core::FilterPresetCatalog::removeClipFilter(c);
    });
}

// ---- Pro VFX: Chroma Key (`cutpro.chroma_key`) & Motion Blur (`cutpro.motion_blur`) ----

bool InspectorModel::canApplyChromaKey() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && ctx.track != nullptr &&
           ctx.track->type != core::TrackType::Audio &&
           !std::holds_alternative<core::AdjustmentLayerSource>(ctx.clip->source);
}

bool InspectorModel::chromaKeyEnabled() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return false;
    const auto opt =
        core::VfxEffectCatalog::evaluateChromaKey(*ctx.clip, currentClipLocalTime(*ctx.clip));
    return opt.has_value() && opt->enabled;
}

void InspectorModel::setChromaKeyEnabled(bool enabled) {
    commitClipMutation("", "Toggle Chroma Key", [enabled](core::Clip& c) {
        auto ck = core::VfxEffectCatalog::evaluateChromaKey(
                      c, core::RationalTime{0, core::kRate30})
                      .value_or(core::ChromaKeySettings{});
        ck.enabled = enabled;
        core::VfxEffectCatalog::setOrUpdateChromaKey(c, ck);
    });
}

QString InspectorModel::chromaKeyColor() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return QStringLiteral("#00D91A");
    const auto ck =
        core::VfxEffectCatalog::evaluateChromaKey(*ctx.clip, currentClipLocalTime(*ctx.clip))
            .value_or(core::ChromaKeySettings{});
    return colorToHexRgb(ck.keyColor);
}

void InspectorModel::setChromaKeyColor(const QString& hexColor) {
    const core::ColorRGBA parsed = parseHexColorKeepAlpha(hexColor, 1.0f);
    commitClipMutation("vfx.ck.color", "Set Chroma Key Color", [parsed](core::Clip& c) {
        auto ck = core::VfxEffectCatalog::evaluateChromaKey(
                      c, core::RationalTime{0, core::kRate30})
                      .value_or(core::ChromaKeySettings{});
        ck.keyColor = parsed;
        core::VfxEffectCatalog::setOrUpdateChromaKey(c, ck);
    });
}

double InspectorModel::chromaKeySimilarity() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 0.28;
    return static_cast<double>(
        core::VfxEffectCatalog::evaluateChromaKey(*ctx.clip, currentClipLocalTime(*ctx.clip))
            .value_or(core::ChromaKeySettings{})
            .similarity);
}

void InspectorModel::setChromaKeySimilarity(double v) {
    const float clamped = static_cast<float>(std::clamp(v, 0.0, 1.0));
    commitClipMutation("vfx.ck.similarity",
                       "Adjust Chroma Key Similarity",
                       [clamped](core::Clip& c) {
                           auto ck = core::VfxEffectCatalog::evaluateChromaKey(
                                         c, core::RationalTime{0, core::kRate30})
                                         .value_or(core::ChromaKeySettings{});
                           ck.similarity = clamped;
                           core::VfxEffectCatalog::setOrUpdateChromaKey(c, ck);
                       });
}

double InspectorModel::chromaKeySmoothness() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 0.10;
    return static_cast<double>(
        core::VfxEffectCatalog::evaluateChromaKey(*ctx.clip, currentClipLocalTime(*ctx.clip))
            .value_or(core::ChromaKeySettings{})
            .smoothness);
}

void InspectorModel::setChromaKeySmoothness(double v) {
    const float clamped = static_cast<float>(std::clamp(v, 0.0, 1.0));
    commitClipMutation("vfx.ck.smoothness",
                       "Adjust Chroma Key Smoothness",
                       [clamped](core::Clip& c) {
                           auto ck = core::VfxEffectCatalog::evaluateChromaKey(
                                         c, core::RationalTime{0, core::kRate30})
                                         .value_or(core::ChromaKeySettings{});
                           ck.smoothness = clamped;
                           core::VfxEffectCatalog::setOrUpdateChromaKey(c, ck);
                       });
}

double InspectorModel::chromaKeySpill() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 0.65;
    return static_cast<double>(
        core::VfxEffectCatalog::evaluateChromaKey(*ctx.clip, currentClipLocalTime(*ctx.clip))
            .value_or(core::ChromaKeySettings{})
            .spillSuppression);
}

void InspectorModel::setChromaKeySpill(double v) {
    const float clamped = static_cast<float>(std::clamp(v, 0.0, 1.0));
    commitClipMutation("vfx.ck.spill",
                       "Adjust Chroma Key Spill Suppression",
                       [clamped](core::Clip& c) {
                           auto ck = core::VfxEffectCatalog::evaluateChromaKey(
                                         c, core::RationalTime{0, core::kRate30})
                                         .value_or(core::ChromaKeySettings{});
                           ck.spillSuppression = clamped;
                           core::VfxEffectCatalog::setOrUpdateChromaKey(c, ck);
                       });
}

double InspectorModel::chromaKeyFeather() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 0.08;
    return static_cast<double>(
        core::VfxEffectCatalog::evaluateChromaKey(*ctx.clip, currentClipLocalTime(*ctx.clip))
            .value_or(core::ChromaKeySettings{})
            .feather);
}

void InspectorModel::setChromaKeyFeather(double v) {
    const float clamped = static_cast<float>(std::clamp(v, 0.0, 1.0));
    commitClipMutation("vfx.ck.feather",
                       "Adjust Chroma Key Edge Feather",
                       [clamped](core::Clip& c) {
                           auto ck = core::VfxEffectCatalog::evaluateChromaKey(
                                         c, core::RationalTime{0, core::kRate30})
                                         .value_or(core::ChromaKeySettings{});
                           ck.feather = clamped;
                           core::VfxEffectCatalog::setOrUpdateChromaKey(c, ck);
                       });
}

bool InspectorModel::resetChromaKey() {
    return commitClipMutation("", "Reset Chroma Key", [](core::Clip& c) {
        core::VfxEffectCatalog::removeChromaKey(c);
    });
}

bool InspectorModel::motionBlurEnabled() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return false;
    const auto opt =
        core::VfxEffectCatalog::evaluateMotionBlur(*ctx.clip, currentClipLocalTime(*ctx.clip));
    return opt.has_value() && opt->enabled;
}

void InspectorModel::setMotionBlurEnabled(bool enabled) {
    commitClipMutation("", "Toggle Motion Blur", [enabled](core::Clip& c) {
        auto mb = core::VfxEffectCatalog::evaluateMotionBlur(
                      c, core::RationalTime{0, core::kRate30})
                      .value_or(core::MotionBlurSettings{});
        mb.enabled = enabled;
        core::VfxEffectCatalog::setOrUpdateMotionBlur(c, mb);
    });
}

double InspectorModel::motionBlurShutterAngle() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 180.0;
    return static_cast<double>(
        core::VfxEffectCatalog::evaluateMotionBlur(*ctx.clip, currentClipLocalTime(*ctx.clip))
            .value_or(core::MotionBlurSettings{})
            .shutterAngleDegrees);
}

void InspectorModel::setMotionBlurShutterAngle(double degrees) {
    const float clamped = static_cast<float>(std::clamp(degrees, 0.0, 360.0));
    commitClipMutation("vfx.mb.shutter",
                       "Adjust Motion Blur Shutter Angle",
                       [clamped](core::Clip& c) {
                           auto mb = core::VfxEffectCatalog::evaluateMotionBlur(
                                         c, core::RationalTime{0, core::kRate30})
                                         .value_or(core::MotionBlurSettings{});
                           mb.shutterAngleDegrees = clamped;
                           core::VfxEffectCatalog::setOrUpdateMotionBlur(c, mb);
                       });
}

int InspectorModel::motionBlurSamples() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) return 8;
    return core::VfxEffectCatalog::evaluateMotionBlur(*ctx.clip, currentClipLocalTime(*ctx.clip))
        .value_or(core::MotionBlurSettings{})
        .samples;
}

void InspectorModel::setMotionBlurSamples(int samples) {
    const int clamped = std::clamp(samples, 2, 16);
    commitClipMutation("vfx.mb.samples",
                       "Set Motion Blur Sample Count",
                       [clamped](core::Clip& c) {
                           auto mb = core::VfxEffectCatalog::evaluateMotionBlur(
                                         c, core::RationalTime{0, core::kRate30})
                                         .value_or(core::MotionBlurSettings{});
                           mb.samples = clamped;
                           core::VfxEffectCatalog::setOrUpdateMotionBlur(c, mb);
                       });
}

// ---- Selected Transition Inspector ----

bool InspectorModel::hasTransitionSelection() const {
    return findSelectedTransition().transition != nullptr;
}

QString InspectorModel::transitionName() const {
    const auto ctx = findSelectedTransition();
    if (ctx.transition == nullptr) return {};
    return QString::fromStdString(core::TransitionCatalog::displayNameFor(*ctx.transition));
}

QString InspectorModel::transitionTypeId() const {
    const auto ctx = findSelectedTransition();
    if (ctx.transition == nullptr) return QStringLiteral("cross_dissolve");
    if (const auto* spec = core::TransitionCatalog::findTransition(ctx.transition->shaderId)) {
        return QString::fromStdString(spec->id);
    }
    return QStringLiteral("cross_dissolve");
}

void InspectorModel::setTransitionTypeId(const QString& typeId) {
    const auto* spec =
        core::TransitionCatalog::findTransition(typeId.trimmed().toUtf8().toStdString());
    if (spec == nullptr) return;
    commitTransitionMutation("", [spec](core::Transition& tr) {
        core::TransitionCatalog::applyDefaultParameters(tr, *spec);
    });
}

double InspectorModel::transitionDurationSeconds() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr) ? ctx.transition->duration.toSecondsDouble() : 0.5;
}

void InspectorModel::setTransitionDurationSeconds(double sec) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return;
    const auto frames = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.04, 10.0) * seq->frameRate.toDouble())));
    const core::RationalTime dur{frames, seq->frameRate};
    commitTransitionMutation("transition.duration", [dur](core::Transition& tr) {
        tr.duration = dur;
    });
}

double InspectorModel::transitionMaxDurationSeconds() const {
    const auto ctx = findSelectedTransition();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.transition == nullptr || ctx.track == nullptr || seq == nullptr) {
        return 3.0;
    }
    const auto val = core::TransitionHandleValidator::validate(
        *ctx.track, projectController_.project().assets, *ctx.transition, seq->frameRate);
    return std::max(0.1, val.maxClipBoundDuration.toSecondsDouble());
}

double InspectorModel::transitionHandleSafeSeconds() const {
    const auto ctx = findSelectedTransition();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.transition == nullptr || ctx.track == nullptr || seq == nullptr) {
        return 3.0;
    }
    const auto val = core::TransitionHandleValidator::validate(
        *ctx.track, projectController_.project().assets, *ctx.transition, seq->frameRate);
    return std::max(0.0, val.maxHandleSafeDuration.toSecondsDouble());
}

int InspectorModel::transitionAlignment() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr) ? static_cast<int>(ctx.transition->alignment) : 1;
}

void InspectorModel::setTransitionAlignment(int alignCode) {
    const auto al = static_cast<core::CutAlignment>(std::clamp(alignCode, 0, 2));
    commitTransitionMutation("", [al](core::Transition& tr) { tr.alignment = al; });
}

bool InspectorModel::transitionIsCrossClip() const {
    const auto ctx = findSelectedTransition();
    return ctx.transition != nullptr && !ctx.transition->fromClipId.empty() &&
           !ctx.transition->toClipId.empty();
}

double InspectorModel::transitionSoftness() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr)
               ? static_cast<double>(core::TransitionCatalog::readSoftness(*ctx.transition))
               : 0.06;
}

void InspectorModel::setTransitionSoftness(double softness) {
    const auto clamped = static_cast<float>(std::clamp(softness, 0.0, 0.5));
    commitTransitionMutation("transition.softness", [clamped](core::Transition& tr) {
        core::TransitionCatalog::writeSoftness(tr, clamped);
    });
}

bool InspectorModel::transitionHasHandleWarning() const {
    const auto ctx = findSelectedTransition();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.transition == nullptr || ctx.track == nullptr || seq == nullptr) {
        return false;
    }
    const auto val = core::TransitionHandleValidator::validate(
        *ctx.track, projectController_.project().assets, *ctx.transition, seq->frameRate);
    return val.usedInsufficientHandlesFallback;
}

QString InspectorModel::transitionHandleStatusText() const {
    const auto ctx = findSelectedTransition();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.transition == nullptr || ctx.track == nullptr || seq == nullptr) {
        return {};
    }
    const auto val = core::TransitionHandleValidator::validate(
        *ctx.track, projectController_.project().assets, *ctx.transition, seq->frameRate);
    if (val.usedInsufficientHandlesFallback) {
        return QStringLiteral("Limited handles (%1s safe) — holding boundary frames")
            .arg(val.maxHandleSafeDuration.toSecondsDouble(), 0, 'f', 2);
    }
    return QStringLiteral("Full media handles available (up to %1s)")
        .arg(val.maxHandleSafeDuration.toSecondsDouble(), 0, 'f', 2);
}

QVariantMap InspectorModel::transitionControls() const {
    const auto ctx = findSelectedTransition();
    const auto* spec = (ctx.transition != nullptr)
                           ? core::TransitionCatalog::findTransition(ctx.transition->shaderId)
                           : nullptr;
    if (spec == nullptr) return {};
    return QVariantMap{
        {QStringLiteral("softness"), spec->usesSoftness},
        {QStringLiteral("direction"), spec->usesDirection},
        {QStringLiteral("blurLabel"), QString::fromStdString(spec->blurLabel)},
        {QStringLiteral("zoomLabel"), QString::fromStdString(spec->zoomLabel)},
        {QStringLiteral("invertLabel"), QString::fromStdString(spec->invertLabel)},
        {QStringLiteral("lumaMatte"), spec->usesLumaMatte},
        {QStringLiteral("defaultSoftness"), static_cast<double>(spec->defaultSoftness)},
        {QStringLiteral("defaultBlurRadius"), static_cast<double>(spec->defaultBlurRadius)},
        {QStringLiteral("defaultZoomFactor"), static_cast<double>(spec->defaultZoomFactor)},
        {QStringLiteral("defaultDirectionAngle"), static_cast<double>(spec->defaultDirectionAngle)},
    };
}

QStringList InspectorModel::transitionEasingNames() const {
    QStringList names;
    for (const auto e : {core::TransitionEasing::Linear,
                         core::TransitionEasing::EaseIn,
                         core::TransitionEasing::EaseOut,
                         core::TransitionEasing::EaseInOut,
                         core::TransitionEasing::Bounce}) {
        names.push_back(QString::fromUtf8(core::TransitionCatalog::easingName(e)));
    }
    return names;
}

QString InspectorModel::transitionEasing() const {
    const auto ctx = findSelectedTransition();
    const auto e = (ctx.transition != nullptr)
                       ? core::TransitionCatalog::readEasing(*ctx.transition)
                       : core::TransitionEasing::Linear;
    return QString::fromUtf8(core::TransitionCatalog::easingName(e));
}

void InspectorModel::setTransitionEasing(const QString& easingName) {
    const auto e = core::TransitionCatalog::parseEasing(easingName.toStdString());
    if (!e.has_value()) return;
    commitTransitionMutation("", [e](core::Transition& tr) {
        core::TransitionCatalog::writeEasing(tr, *e);
    });
}

double InspectorModel::transitionBlurRadius() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr)
               ? static_cast<double>(core::TransitionCatalog::readBlurRadius(*ctx.transition))
               : 0.0;
}

void InspectorModel::setTransitionBlurRadius(double radius) {
    commitTransitionMutation("transition.blur", [radius](core::Transition& tr) {
        core::TransitionCatalog::writeBlurRadius(tr, static_cast<float>(radius));
    });
}

double InspectorModel::transitionZoomFactor() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr)
               ? static_cast<double>(core::TransitionCatalog::readZoomFactor(*ctx.transition))
               : 1.0;
}

void InspectorModel::setTransitionZoomFactor(double zoom) {
    commitTransitionMutation("transition.zoom", [zoom](core::Transition& tr) {
        core::TransitionCatalog::writeZoomFactor(tr, static_cast<float>(zoom));
    });
}

double InspectorModel::transitionDirectionAngle() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr)
               ? static_cast<double>(core::TransitionCatalog::readDirectionAngle(*ctx.transition))
               : 0.0;
}

void InspectorModel::setTransitionDirectionAngle(double degrees) {
    commitTransitionMutation("transition.direction", [degrees](core::Transition& tr) {
        core::TransitionCatalog::writeDirectionAngle(tr, static_cast<float>(degrees));
    });
}

bool InspectorModel::transitionInvert() const {
    const auto ctx = findSelectedTransition();
    return ctx.transition != nullptr && core::TransitionCatalog::readInvert(*ctx.transition);
}

void InspectorModel::setTransitionInvert(bool invert) {
    commitTransitionMutation("", [invert](core::Transition& tr) {
        core::TransitionCatalog::writeInvert(tr, invert);
    });
}

QString InspectorModel::transitionTintColor() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr)
               ? colorToHexRgb(core::TransitionCatalog::readColorTint(*ctx.transition))
               : QStringLiteral("#FFFFFF");
}

void InspectorModel::setTransitionTintColor(const QString& hexColor) {
    commitTransitionMutation("transition.tintColor", [&hexColor](core::Transition& tr) {
        const float strength = core::TransitionCatalog::readColorTint(tr).a;
        core::TransitionCatalog::writeColorTint(tr, parseHexColorKeepAlpha(hexColor, strength));
    });
}

double InspectorModel::transitionTintStrength() const {
    const auto ctx = findSelectedTransition();
    return (ctx.transition != nullptr)
               ? static_cast<double>(core::TransitionCatalog::readColorTint(*ctx.transition).a)
               : 0.0;
}

void InspectorModel::setTransitionTintStrength(double strength) {
    commitTransitionMutation("transition.tintStrength", [strength](core::Transition& tr) {
        core::ColorRGBA tint = core::TransitionCatalog::readColorTint(tr);
        tint.a = static_cast<float>(std::clamp(strength, 0.0, 1.0));
        core::TransitionCatalog::writeColorTint(tr, tint);
    });
}

QUrl InspectorModel::transitionMatteUrl() const {
    const auto ctx = findSelectedTransition();
    const std::string path = (ctx.transition != nullptr)
                                 ? core::TransitionCatalog::readLumaMattePath(*ctx.transition)
                                 : std::string();
    return path.empty() ? QUrl() : QUrl::fromLocalFile(QString::fromStdString(path));
}

QString InspectorModel::transitionMatteName() const {
    return transitionMatteUrl().fileName();
}

bool InspectorModel::loadTransitionMatteUrl(const QUrl& fileUrl) {
    const auto ctx = findSelectedTransition();
    const QString localPath = fileUrl.toLocalFile();
    if (ctx.transition == nullptr || (ctx.track != nullptr && ctx.track->locked) ||
        localPath.isEmpty()) {
        return false;
    }
    QPointer<InspectorModel> self(this);
    QThreadPool::globalInstance()->start(
        [self, localPath, targetId = ctx.transition->id] {
            const auto matte =
                render::sharedLumaMatteCache().getOrLoad(
                    std::filesystem::path(localPath.toStdU16String()));
            const QString error =
                matte ? QString() : QString::fromStdString(matte.error().message);
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [self, localPath, targetId, error] {
                    if (self.isNull()) return;
                    const auto now = self->findSelectedTransition();
                    if (now.transition == nullptr || now.transition->id != targetId) return;
                    self->transitionMatteError_ = error;
                    if (error.isEmpty()) {
                        self->commitTransitionMutation("", [&localPath](core::Transition& tr) {
                            core::TransitionCatalog::writeLumaMattePath(tr,
                                                                        localPath.toStdString());
                        });
                    }
                    ++self->stateRevision_;
                    Q_EMIT self->clipChanged();
                },
                Qt::QueuedConnection);
        });
    return true;
}

bool InspectorModel::clearTransitionMatte() {
    transitionMatteError_.clear();
    return commitTransitionMutation("", [](core::Transition& tr) {
        core::TransitionCatalog::writeLumaMattePath(tr, {});
    });
}

void InspectorModel::beginTransitionDrag() {
    ++transitionDragEpoch_;
}

void InspectorModel::endTransitionDrag() {
    ++transitionDragEpoch_;
}

bool InspectorModel::removeTransition() {
    return timelineController_.removeSelectedTransition();
}

// ---- Audio ----

double InspectorModel::gainDb() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip,
                     core::KeyframeChannelId::AudioGainDb,
                     currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setGainDb(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -60.0, 12.0));
    commitClipMutation("clip.gainDb", "Adjust Audio Gain", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::AudioGainDb, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::pan() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr)
               ? static_cast<double>(core::evaluateChannelValue(
                     *ctx.clip, core::KeyframeChannelId::AudioPan, currentClipLocalTime(*ctx.clip)))
               : 0.0;
}

void InspectorModel::setPan(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -1.0, 1.0));
    commitClipMutation("clip.pan", "Adjust Audio Pan", [this, clamped](core::Clip& c) {
        core::setChannelValueAtTime(
            c, core::KeyframeChannelId::AudioPan, currentClipLocalTime(c), clamped);
    });
}

double InspectorModel::fadeInSeconds() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->audioSettings.fadeInDuration.toSecondsDouble() : 0.0;
}

void InspectorModel::setFadeInSeconds(double v) {
    const double clamped = std::max(0.0, v);
    const auto ticks = static_cast<std::int64_t>(std::llround(clamped * 1000.0));
    commitClipMutation("clip.fadeIn", "Adjust Audio Fade In", [ticks](core::Clip& c) {
        c.audioSettings.fadeInDuration = core::RationalTime{ticks, core::Rational{1000, 1}};
    });
}

double InspectorModel::fadeOutSeconds() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->audioSettings.fadeOutDuration.toSecondsDouble() : 0.0;
}

void InspectorModel::setFadeOutSeconds(double v) {
    const double clamped = std::max(0.0, v);
    const auto ticks = static_cast<std::int64_t>(std::llround(clamped * 1000.0));
    commitClipMutation("clip.fadeOut", "Adjust Audio Fade Out", [ticks](core::Clip& c) {
        c.audioSettings.fadeOutDuration = core::RationalTime{ticks, core::Rational{1000, 1}};
    });
}

bool InspectorModel::clipMuted() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && ctx.clip->audioSettings.muted;
}

void InspectorModel::setClipMuted(bool muted) {
    commitClipMutation("", "Toggle Clip Mute", [muted](core::Clip& c) {
        c.audioSettings.muted = muted;
    });
}

void InspectorModel::resetTransform() {
    commitClipMutation("", "Reset Clip Transform", [](core::Clip& c) {
        c.transform = core::Transform2D{};
        c.opacity = core::AnimatableProperty<float>{1.0f};
    });
}

bool InspectorModel::isChannelAnimated(int channelId) const {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    return ch.has_value() && ctx.clip != nullptr && core::isChannelAnimated(*ctx.clip, *ch);
}

bool InspectorModel::isChannelAtKeyframe(int channelId) const {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    if (!ch.has_value() || ctx.clip == nullptr) {
        return false;
    }
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational tolRate = (seq != nullptr)
                                       ? core::Rational{seq->frameRate.num * 2, seq->frameRate.den}
                                       : core::Rational{60, 1};
    const core::RationalTime tol{1, tolRate};
    return core::findChannelKeyframeAt(*ctx.clip, *ch, currentClipLocalTime(*ctx.clip), tol)
        .has_value();
}

bool InspectorModel::hasPrevChannelKeyframe(int channelId) const {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    if (!ch.has_value() || ctx.clip == nullptr) {
        return false;
    }
    return core::findPrevChannelKeyframeTime(*ctx.clip, *ch, currentClipLocalTime(*ctx.clip))
        .has_value();
}

bool InspectorModel::hasNextChannelKeyframe(int channelId) const {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    if (!ch.has_value() || ctx.clip == nullptr) {
        return false;
    }
    return core::findNextChannelKeyframeTime(*ctx.clip, *ch, currentClipLocalTime(*ctx.clip))
        .has_value();
}

bool InspectorModel::toggleChannelKeyframe(int channelId) {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    if (!ch.has_value() || ctx.clip == nullptr || (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }

    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational tolRate = (seq != nullptr)
                                       ? core::Rational{seq->frameRate.num * 2, seq->frameRate.den}
                                       : core::Rational{60, 1};
    const core::RationalTime tol{1, tolRate};
    const core::RationalTime local = currentClipLocalTime(*ctx.clip);

    core::Clip updated = *ctx.clip;
    (void)core::toggleChannelKeyframeAtTime(updated, *ch, local, tol);
    if (updated == *ctx.clip) {
        return false;
    }
    const core::ClipId targetClipId = updated.id;
    return projectController_.executeCommand(std::make_unique<core::EditClipKeyframesCommand>(
        projectController_.activeSequenceId(),
        targetClipId,
        std::move(updated),
        "",
        "Toggle Keyframe"));
}

bool InspectorModel::toggleUniformScaleKeyframe() {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational tolRate = (seq != nullptr)
                                       ? core::Rational{seq->frameRate.num * 2, seq->frameRate.den}
                                       : core::Rational{60, 1};
    const core::RationalTime tol{1, tolRate};
    const core::RationalTime local = currentClipLocalTime(*ctx.clip);

    core::Clip updated = *ctx.clip;
    const bool atX =
        core::findChannelKeyframeAt(updated, core::KeyframeChannelId::ScaleX, local, tol)
            .has_value();
    if (atX) {
        (void)core::toggleChannelKeyframeAtTime(
            updated, core::KeyframeChannelId::ScaleX, local, tol);
        if (core::findChannelKeyframeAt(updated, core::KeyframeChannelId::ScaleY, local, tol)
                .has_value()) {
            (void)core::toggleChannelKeyframeAtTime(
                updated, core::KeyframeChannelId::ScaleY, local, tol);
        }
    } else {
        (void)core::toggleChannelKeyframeAtTime(
            updated, core::KeyframeChannelId::ScaleX, local, tol);
        if (!core::findChannelKeyframeAt(updated, core::KeyframeChannelId::ScaleY, local, tol)
                 .has_value()) {
            (void)core::toggleChannelKeyframeAtTime(
                updated, core::KeyframeChannelId::ScaleY, local, tol);
        }
    }
    if (updated == *ctx.clip) {
        return false;
    }
    const core::ClipId targetClipId = updated.id;
    return projectController_.executeCommand(std::make_unique<core::EditClipKeyframesCommand>(
        projectController_.activeSequenceId(),
        targetClipId,
        std::move(updated),
        "",
        "Toggle Scale Keyframe"));
}

bool InspectorModel::seekPrevChannelKeyframe(int channelId) {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    if (!ch.has_value() || ctx.clip == nullptr || !seekCallback_) {
        return false;
    }
    const auto prev =
        core::findPrevChannelKeyframeTime(*ctx.clip, *ch, currentClipLocalTime(*ctx.clip));
    if (!prev.has_value()) {
        return false;
    }
    seekCallback_(ctx.clip->timelineStart + *prev);
    return true;
}

bool InspectorModel::seekNextChannelKeyframe(int channelId) {
    const auto ch = core::parseKeyframeChannelId(channelId);
    const auto ctx = findSelected();
    if (!ch.has_value() || ctx.clip == nullptr || !seekCallback_) {
        return false;
    }
    const auto next =
        core::findNextChannelKeyframeTime(*ctx.clip, *ch, currentClipLocalTime(*ctx.clip));
    if (!next.has_value()) {
        return false;
    }
    seekCallback_(ctx.clip->timelineStart + *next);
    return true;
}

// ---- Interactive Viewport Gizmo (`ViewportGizmoMapper` integration) ----

core::Vec2 InspectorModel::computeSelectedBaseNormSize(const core::Clip& clip) const {
    if (clip.reframe.active()) {
        return core::Vec2{1.0f, 1.0f}; // The camera fills the canvas
    }
    const core::Sequence* seq = projectController_.activeSequence();
    const std::uint32_t seqW = (seq != nullptr && seq->width > 0) ? seq->width : 1920U;
    const std::uint32_t seqH = (seq != nullptr && seq->height > 0) ? seq->height : 1080U;

    if (const auto* ts = std::get_if<core::TextClipSource>(&clip.source)) {
        return render::sharedTextRasterizer().measureNormalizedSize(*ts, seqW, seqH);
    }
    if (const auto* ss = std::get_if<core::StickerClipSource>(&clip.source)) {
        std::filesystem::path assetPath;
        if (!ss->stickerAssetId.empty()) {
            const auto it = projectController_.project().assets.find(ss->stickerAssetId);
            if (it != projectController_.project().assets.end()) {
                assetPath = it->second.filePath;
            }
        }
        return render::sharedStickerCache().measureNormalizedSize(*ss, assetPath, seqW, seqH);
    }
    const bool useFill =
        (seq != nullptr && seq->defaultScalingMode == core::CanvasFitMode::Fill);

    if (const auto* ms = std::get_if<core::MediaClipSource>(&clip.source)) {
        const auto it = projectController_.project().assets.find(ms->assetId);
        if (it != projectController_.project().assets.end() && it->second.video.has_value()) {
            const auto& vi = *it->second.video;
            const bool swap = (std::abs(vi.rotationDegrees % 180) >= 45);
            const float srcW = static_cast<float>(swap ? vi.height : vi.width);
            const float srcH = static_cast<float>(swap ? vi.width : vi.height);
            if (srcW > 0.0f && srcH > 0.0f) {
                const float tw = static_cast<float>(seqW);
                const float th = static_cast<float>(seqH);
                const float factor = useFill ? std::max(tw / srcW, th / srcH)
                                             : std::min(tw / srcW, th / srcH);
                return core::Vec2{(srcW * factor) / tw, (srcH * factor) / th};
            }
        }
    }
    if (const auto* ns = std::get_if<core::SequenceClipSource>(&clip.source)) {
        const auto sIt = projectController_.project().sequences.find(ns->sequenceId);
        if (sIt != projectController_.project().sequences.end() &&
            sIt->second.width > 0 && sIt->second.height > 0) {
            const float srcW = static_cast<float>(sIt->second.width);
            const float srcH = static_cast<float>(sIt->second.height);
            const float tw = static_cast<float>(seqW);
            const float th = static_cast<float>(seqH);
            const float factor = useFill ? std::max(tw / srcW, th / srcH)
                                         : std::min(tw / srcW, th / srcH);
            return core::Vec2{(srcW * factor) / tw, (srcH * factor) / th};
        }
    }
    return core::Vec2{1.0f, 1.0f};
}

void InspectorModel::beginGizmoInteraction() {
    ++gizmoInteractionEpoch_;
}

QVariantMap InspectorModel::computeViewportGizmo(double viewportW,
                                                 double viewportH,
                                                 double marginPx) const {
    QVariantMap out;
    const auto ctx = findSelected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->type == core::TrackType::Audio ||
        seq == nullptr || viewportW < 8.0 || viewportH < 8.0) {
        out.insert(QStringLiteral("visible"), false);
        return out;
    }

    const float seqAspect =
        (seq->height > 0) ? (static_cast<float>(seq->width) / static_cast<float>(seq->height))
                          : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    core::RationalTime localTime{0, seq->frameRate};
    if (playheadProvider_) {
        const core::RationalTime now = playheadProvider_();
        if (now >= ctx.clip->timelineStart && now <= ctx.clip->timelineRange().end()) {
            localTime = now - ctx.clip->timelineStart;
        }
    }

    core::GizmoTransformInput xfIn;
    xfIn.position = ctx.clip->transform.evaluatePosition(localTime);
    xfIn.scale = ctx.clip->transform.evaluateScale(localTime);
    xfIn.rotationDegrees = ctx.clip->transform.rotationDegrees.evaluate(localTime);
    xfIn.anchor = ctx.clip->transform.anchor.evaluate(localTime);

    const core::Vec2 baseNorm = computeSelectedBaseNormSize(*ctx.clip);
    const core::GizmoBoxGeometry geo =
        core::ViewportGizmoMapper::computeGizmoGeometry(xfIn, baseNorm, canvasRect, 24.0f);

    out.insert(QStringLiteral("visible"), true);
    out.insert(QStringLiteral("locked"), ctx.track->locked);
    out.insert(QStringLiteral("tlX"), static_cast<double>(geo.cornersViewportPx[0].x));
    out.insert(QStringLiteral("tlY"), static_cast<double>(geo.cornersViewportPx[0].y));
    out.insert(QStringLiteral("trX"), static_cast<double>(geo.cornersViewportPx[1].x));
    out.insert(QStringLiteral("trY"), static_cast<double>(geo.cornersViewportPx[1].y));
    out.insert(QStringLiteral("brX"), static_cast<double>(geo.cornersViewportPx[2].x));
    out.insert(QStringLiteral("brY"), static_cast<double>(geo.cornersViewportPx[2].y));
    out.insert(QStringLiteral("blX"), static_cast<double>(geo.cornersViewportPx[3].x));
    out.insert(QStringLiteral("blY"), static_cast<double>(geo.cornersViewportPx[3].y));
    out.insert(QStringLiteral("topMidX"), static_cast<double>(geo.topMidpointViewportPx.x));
    out.insert(QStringLiteral("topMidY"), static_cast<double>(geo.topMidpointViewportPx.y));
    out.insert(QStringLiteral("rotX"), static_cast<double>(geo.rotateHandleViewportPx.x));
    out.insert(QStringLiteral("rotY"), static_cast<double>(geo.rotateHandleViewportPx.y));
    out.insert(QStringLiteral("anchorX"), static_cast<double>(geo.anchorViewportPx.x));
    out.insert(QStringLiteral("anchorY"), static_cast<double>(geo.anchorViewportPx.y));
    out.insert(QStringLiteral("posX"), static_cast<double>(xfIn.position.x));
    out.insert(QStringLiteral("posY"), static_cast<double>(xfIn.position.y));
    out.insert(QStringLiteral("scale"), static_cast<double>(xfIn.scale.x));
    out.insert(QStringLiteral("rotationDegrees"), static_cast<double>(xfIn.rotationDegrees));
    return out;
}

int InspectorModel::hitTestViewportGizmo(double vx,
                                         double vy,
                                         double viewportW,
                                         double viewportH,
                                         double marginPx) const {
    const auto ctx = findSelected();
    const core::Sequence* seq = projectController_.activeSequence();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
        ctx.track->type == core::TrackType::Audio || seq == nullptr) {
        return static_cast<int>(core::GizmoHandle::None);
    }

    const float seqAspect =
        (seq->height > 0) ? (static_cast<float>(seq->width) / static_cast<float>(seq->height))
                          : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    core::RationalTime localTime{0, seq->frameRate};
    if (playheadProvider_) {
        const core::RationalTime now = playheadProvider_();
        if (now >= ctx.clip->timelineStart && now <= ctx.clip->timelineRange().end()) {
            localTime = now - ctx.clip->timelineStart;
        }
    }

    core::GizmoTransformInput xfIn;
    xfIn.position = ctx.clip->transform.evaluatePosition(localTime);
    xfIn.scale = ctx.clip->transform.evaluateScale(localTime);
    xfIn.rotationDegrees = ctx.clip->transform.rotationDegrees.evaluate(localTime);
    xfIn.anchor = ctx.clip->transform.anchor.evaluate(localTime);

    const core::Vec2 baseNorm = computeSelectedBaseNormSize(*ctx.clip);
    const core::GizmoBoxGeometry geo =
        core::ViewportGizmoMapper::computeGizmoGeometry(xfIn, baseNorm, canvasRect, 24.0f);

    return static_cast<int>(core::ViewportGizmoMapper::hitTest(
        core::Vec2{static_cast<float>(vx), static_cast<float>(vy)}, geo, 10.0f));
}

void InspectorModel::applyGizmoDragMove(double initialPosX,
                                        double initialPosY,
                                        double startVx,
                                        double startVy,
                                        double curVx,
                                        double curVy,
                                        double viewportW,
                                        double viewportH,
                                        double marginPx) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return;
    const float seqAspect =
        (seq->height > 0) ? (static_cast<float>(seq->width) / static_cast<float>(seq->height))
                          : (16.0f / 9.0f);
    const core::RectF canvasRect = core::ViewportGizmoMapper::computeLetterboxedCanvasRect(
        static_cast<float>(viewportW),
        static_cast<float>(viewportH),
        seqAspect,
        static_cast<float>(marginPx));

    const core::Vec2 solved = core::ViewportGizmoMapper::solveTranslatedPosition(
        core::Vec2{static_cast<float>(initialPosX), static_cast<float>(initialPosY)},
        core::Vec2{static_cast<float>(startVx), static_cast<float>(startVy)},
        core::Vec2{static_cast<float>(curVx), static_cast<float>(curVy)},
        canvasRect);

    commitClipMutation("gizmo.move." + std::to_string(gizmoInteractionEpoch_),
                       "Move Clip in Viewport",
                       [this, solved](core::Clip& c) {
                           const core::RationalTime local = currentClipLocalTime(c);
                           core::setChannelValueAtTime(
                               c, core::KeyframeChannelId::PositionX, local, solved.x);
                           core::setChannelValueAtTime(
                               c, core::KeyframeChannelId::PositionY, local, solved.y);
                       });
}

void InspectorModel::applyGizmoDragScale(double initialScale,
                                         double anchorVx,
                                         double anchorVy,
                                         double startVx,
                                         double startVy,
                                         double curVx,
                                         double curVy) {
    const float solved = core::ViewportGizmoMapper::solveUniformScaleFromDrag(
        static_cast<float>(initialScale),
        core::Vec2{static_cast<float>(anchorVx), static_cast<float>(anchorVy)},
        core::Vec2{static_cast<float>(startVx), static_cast<float>(startVy)},
        core::Vec2{static_cast<float>(curVx), static_cast<float>(curVy)},
        0.05f,
        8.0f);

    commitClipMutation("gizmo.scale." + std::to_string(gizmoInteractionEpoch_),
                       "Scale Clip in Viewport",
                       [this, solved](core::Clip& c) {
                           const core::RationalTime local = currentClipLocalTime(c);
                           core::setChannelValueAtTime(
                               c, core::KeyframeChannelId::ScaleX, local, solved);
                           core::setChannelValueAtTime(
                               c, core::KeyframeChannelId::ScaleY, local, solved);
                       });
}

void InspectorModel::applyGizmoDragRotate(double initialRotDeg,
                                          double anchorVx,
                                          double anchorVy,
                                          double startVx,
                                          double startVy,
                                          double curVx,
                                          double curVy) {
    const float solved = core::ViewportGizmoMapper::solveRotationDegreesFromDrag(
        static_cast<float>(initialRotDeg),
        core::Vec2{static_cast<float>(anchorVx), static_cast<float>(anchorVy)},
        core::Vec2{static_cast<float>(startVx), static_cast<float>(startVy)},
        core::Vec2{static_cast<float>(curVx), static_cast<float>(curVy)});

    commitClipMutation("gizmo.rotate." + std::to_string(gizmoInteractionEpoch_),
                       "Rotate Clip in Viewport",
                       [this, solved](core::Clip& c) {
                           core::setChannelValueAtTime(
                               c,
                               core::KeyframeChannelId::RotationDegrees,
                               currentClipLocalTime(c),
                               solved);
                       });
}

// ---- Part 4B: Camera Log Input Color (`Clip::inputColor`, multi-clip single undo step) ----

std::vector<InspectorModel::SelectedClipContext> InspectorModel::findSelectedInputColorClips() const {
    std::vector<SelectedClipContext> out;
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return out;
    }

    QStringList ids = timelineController_.selectedClipIds();
    if (ids.isEmpty() && !timelineController_.selectedClipId().isEmpty()) {
        ids.push_back(timelineController_.selectedClipId());
    }

    const auto& assets = projectController_.project().assets;
    std::vector<core::ClipId> seen;
    seen.reserve(static_cast<std::size_t>(ids.size()));

    for (const QString& qId : ids) {
        const core::ClipId cid{qId.trimmed().toStdString()};
        if (cid.empty() || std::find(seen.begin(), seen.end(), cid) != seen.end()) {
            continue;
        }
        seen.push_back(cid);

        const SelectedClipContext ctx = findClip(cid);
        if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked ||
            ctx.track->type == core::TrackType::Audio) {
            continue;
        }
        const auto* ms = std::get_if<core::MediaClipSource>(&ctx.clip->source);
        if (ms == nullptr) {
            continue;
        }
        const auto it = assets.find(ms->assetId);
        if (it == assets.end() || !it->second.video.has_value() || it->second.filePath.empty()) {
            continue;
        }
        out.push_back(ctx);
    }
    return out;
}

bool InspectorModel::hasInputColorControls() const {
    return !findSelectedInputColorClips().empty();
}

int InspectorModel::inputColorClipCount() const {
    return static_cast<int>(findSelectedInputColorClips().size());
}

QVariantList InspectorModel::clipInputColorProfiles() const {
    QVariantList list;
    const auto clips = findSelectedInputColorClips();
    const auto& assets = projectController_.project().assets;

    QString mediaLabel = QStringLiteral("From Media File");
    if (!clips.empty()) {
        std::optional<core::InputColorProfile> sharedAssetProfile;
        bool sameAssetProfile = true;
        for (const SelectedClipContext& ctx : clips) {
            const auto& ms = std::get<core::MediaClipSource>(ctx.clip->source);
            const core::InputColorProfile p =
                core::resolveAssetInputColorProfile(assets.at(ms.assetId));
            if (!sharedAssetProfile.has_value()) {
                sharedAssetProfile = p;
            } else if (*sharedAssetProfile != p) {
                sameAssetProfile = false;
                break;
            }
        }
        if (sameAssetProfile && sharedAssetProfile.has_value()) {
            const auto& info = core::inputColorProfileInfo(*sharedAssetProfile);
            mediaLabel = QStringLiteral("From Media File (%1)")
                             .arg(QString::fromUtf8(info.displayName.data(),
                                                    static_cast<qsizetype>(info.displayName.size())));
        }
    }

    list.push_back(QVariantMap{
        {QStringLiteral("id"), QStringLiteral("media")},
        {QStringLiteral("name"), mediaLabel},
    });
    for (const core::InputColorProfileInfo& info : core::allInputColorProfiles()) {
        list.push_back(QVariantMap{
            {QStringLiteral("id"),
             QString::fromUtf8(info.id.data(), static_cast<qsizetype>(info.id.size()))},
            {QStringLiteral("name"),
             QString::fromUtf8(info.displayName.data(),
                               static_cast<qsizetype>(info.displayName.size()))},
        });
    }
    return list;
}

QString InspectorModel::clipInputColorChoice() const {
    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return QStringLiteral("media");
    }
    const auto choiceOf = [](const core::Clip& c) -> QString {
        if (!c.inputColor.profileOverride.has_value()) {
            return QStringLiteral("media");
        }
        const std::string_view sv = core::toString(*c.inputColor.profileOverride);
        return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
    };
    const QString first = choiceOf(*clips.front().clip);
    for (std::size_t i = 1; i < clips.size(); ++i) {
        if (choiceOf(*clips[i].clip) != first) {
            return QStringLiteral("mixed");
        }
    }
    return first;
}

void InspectorModel::setClipInputColorChoice(const QString& choiceId) {
    const QString trimmed = choiceId.trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral("mixed")) {
        return;
    }

    core::ClipInputColorPatch patch;
    patch.setProfileOverride = true;
    if (trimmed == QStringLiteral("media")) {
        patch.profileOverride = std::nullopt;
    } else {
        const auto parsed = core::parseInputColorProfile(trimmed.toUtf8().toStdString());
        if (!parsed.has_value()) {
            return;
        }
        patch.profileOverride = *parsed;
    }

    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return;
    }
    bool anyDiff = false;
    std::vector<core::ClipId> ids;
    ids.reserve(clips.size());
    for (const SelectedClipContext& ctx : clips) {
        ids.push_back(ctx.clip->id);
        if (ctx.clip->inputColor.profileOverride != patch.profileOverride) {
            anyDiff = true;
        }
    }
    if (!anyDiff) {
        return;
    }
    (void)projectController_.executeCommand(std::make_unique<core::SetClipsInputColorCommand>(
        projectController_.activeSequenceId(),
        std::move(ids),
        patch,
        std::string{},
        "Set Clip Input Color"));
}

bool InspectorModel::clipInputColorHasLog() const {
    const auto clips = findSelectedInputColorClips();
    const auto& assets = projectController_.project().assets;
    for (const SelectedClipContext& ctx : clips) {
        const auto& ms = std::get<core::MediaClipSource>(ctx.clip->source);
        const auto it = assets.find(ms.assetId);
        if (it == assets.end()) {
            continue;
        }
        core::ClipInputColorSettings probe = ctx.clip->inputColor;
        probe.enabled = true;
        if (core::resolveClipInputColor(&it->second, probe).active()) {
            return true;
        }
    }
    return false;
}

bool InspectorModel::clipInputColorEnabled() const {
    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return true;
    }
    return std::all_of(clips.begin(), clips.end(), [](const SelectedClipContext& ctx) {
        return ctx.clip->inputColor.enabled;
    });
}

void InspectorModel::setClipInputColorEnabled(bool enabled) {
    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return;
    }
    bool anyDiff = false;
    std::vector<core::ClipId> ids;
    ids.reserve(clips.size());
    for (const SelectedClipContext& ctx : clips) {
        ids.push_back(ctx.clip->id);
        if (ctx.clip->inputColor.enabled != enabled) {
            anyDiff = true;
        }
    }
    if (!anyDiff) {
        return;
    }
    core::ClipInputColorPatch patch;
    patch.enabled = enabled;
    (void)projectController_.executeCommand(std::make_unique<core::SetClipsInputColorCommand>(
        projectController_.activeSequenceId(),
        std::move(ids),
        patch,
        std::string{},
        enabled ? "Enable Input Color Conversion" : "Bypass Input Color Conversion"));
}

double InspectorModel::clipInputColorExposureEv() const {
    const auto clips = findSelectedInputColorClips();
    return clips.empty() ? 0.0 : static_cast<double>(clips.front().clip->inputColor.exposureEv);
}

void InspectorModel::setClipInputColorExposureEv(double ev) {
    if (!std::isfinite(ev)) {
        return;
    }
    const float clamped = std::clamp(static_cast<float>(ev), -6.0f, 6.0f);
    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return;
    }
    bool anyDiff = false;
    std::vector<core::ClipId> ids;
    ids.reserve(clips.size());
    for (const SelectedClipContext& ctx : clips) {
        ids.push_back(ctx.clip->id);
        if (std::abs(ctx.clip->inputColor.exposureEv - clamped) > 1e-6f) {
            anyDiff = true;
        }
    }
    if (!anyDiff) {
        return;
    }
    core::ClipInputColorPatch patch;
    patch.exposureEv = clamped;
    (void)projectController_.executeCommand(std::make_unique<core::SetClipsInputColorCommand>(
        projectController_.activeSequenceId(),
        std::move(ids),
        patch,
        "inputcolor.exposure." + std::to_string(inputColorDragEpoch_),
        "Adjust Input Exposure"));
}

bool InspectorModel::hasCustomClipInputColor() const {
    const auto clips = findSelectedInputColorClips();
    return std::any_of(clips.begin(), clips.end(), [](const SelectedClipContext& ctx) {
        return !ctx.clip->inputColor.isDefault();
    });
}

void InspectorModel::beginInputColorDrag() {
    ++inputColorDragEpoch_;
}

void InspectorModel::endInputColorDrag() {
    ++inputColorDragEpoch_;
}

bool InspectorModel::resetClipInputColor() {
    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return false;
    }
    bool anyDiff = false;
    std::vector<core::ClipId> ids;
    ids.reserve(clips.size());
    for (const SelectedClipContext& ctx : clips) {
        ids.push_back(ctx.clip->id);
        if (!ctx.clip->inputColor.isDefault()) {
            anyDiff = true;
        }
    }
    if (!anyDiff) {
        return false;
    }
    core::ClipInputColorPatch patch;
    patch.enabled = true;
    patch.setProfileOverride = true;
    patch.profileOverride = std::nullopt;
    patch.exposureEv = 0.0f;
    return projectController_.executeCommand(std::make_unique<core::SetClipsInputColorCommand>(
        projectController_.activeSequenceId(),
        std::move(ids),
        patch,
        std::string{},
        "Reset Clip Input Color"));
}

QString InspectorModel::clipInputColorSummary() const {
    const auto clips = findSelectedInputColorClips();
    if (clips.empty()) {
        return {};
    }
    const auto& assets = projectController_.project().assets;
    if (clips.size() > 1U) {
        if (!clipInputColorEnabled() && clipInputColorHasLog()) {
            return QStringLiteral("%1 clips selected. Conversion off for comparison.")
                .arg(clips.size());
        }
        return QStringLiteral("%1 clips selected. Changes apply as one undo step.")
            .arg(clips.size());
    }

    const core::Clip& clip = *clips.front().clip;
    const auto& ms = std::get<core::MediaClipSource>(clip.source);
    const core::MediaAsset& asset = assets.at(ms.assetId);
    core::ClipInputColorSettings probe = clip.inputColor;
    probe.enabled = true;
    const core::EvaluatedInputColor underlying = core::resolveClipInputColor(&asset, probe);
    if (!underlying.active()) {
        const bool usesAuto =
            (!clip.inputColor.profileOverride.has_value() &&
             asset.inputColorProfile == core::InputColorProfile::Auto) ||
            (clip.inputColor.profileOverride == core::InputColorProfile::Auto);
        return usesAuto ? QStringLiteral("No log metadata in file. Treated as Rec.709.")
                        : QStringLiteral("Rec.709. No input conversion applied.");
    }
    if (!clip.inputColor.enabled) {
        return QStringLiteral("Conversion off (showing raw log to compare).");
    }
    const auto& info = core::inputColorProfileInfo(underlying.profile);
    return QStringLiteral("%1 to Rec.709 before Color Grading and LUT.")
        .arg(QString::fromUtf8(info.displayName.data(),
                               static_cast<qsizetype>(info.displayName.size())));
}

// ---- Step 4.4: Color Grading Suite (Basic, Wheels, Curves, `.cube` 3D LUT) ----

namespace {

[[nodiscard]] const core::CurveSpline& selectCurveConst(const core::ColorCurves& curves,
                                                        int idx) noexcept {
    switch (idx) {
        case 1: return curves.red;
        case 2: return curves.green;
        case 3: return curves.blue;
        case 4: return curves.hueVsSat;
        case 5: return curves.hueVsLuma;
        case 6: return curves.hueVsHue;
        case 7: return curves.lumaVsSat;
        case 0:
        default: return curves.masterRgb;
    }
}

[[nodiscard]] core::CurveSpline& selectCurveMut(core::ColorCurves& curves, int idx) noexcept {
    switch (idx) {
        case 1: return curves.red;
        case 2: return curves.green;
        case 3: return curves.blue;
        case 4: return curves.hueVsSat;
        case 5: return curves.hueVsLuma;
        case 6: return curves.hueVsHue;
        case 7: return curves.lumaVsSat;
        case 0:
        default: return curves.masterRgb;
    }
}

[[nodiscard]] core::Vec4 selectWheelConst(const core::ColorWheels& w, int idx) noexcept {
    switch (idx) {
        case 0: return w.lift;
        case 1: return w.gamma;
        case 2: return w.gain;
        case 3:
        default: return w.offset;
    }
}

[[nodiscard]] core::Vec4& selectWheelMut(core::ColorWheels& w, int idx) noexcept {
    switch (idx) {
        case 0: return w.lift;
        case 1: return w.gamma;
        case 2: return w.gain;
        case 3:
        default: return w.offset;
    }
}

[[nodiscard]] std::filesystem::path qStringToFsPath(const QString& qs) {
    const QByteArray u8 = qs.trimmed().toUtf8();
    const std::u8string s(reinterpret_cast<const char8_t*>(u8.constData()),
                           static_cast<std::size_t>(u8.size()));
    return std::filesystem::path(s);
}

[[nodiscard]] QString fsPathToQString(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(u8.data()),
                             static_cast<qsizetype>(u8.size()));
}

} // namespace

bool InspectorModel::commitColorGradeMutation(
    const std::string& mergeKey,
    const std::string& desc,
    const std::function<void(core::ColorGrade&)>& mutator) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }

    core::ColorGrade updated = ctx.clip->colorGrade;
    mutator(updated);
    if (updated == ctx.clip->colorGrade) {
        return false;
    }

    const core::ClipId targetClipId = ctx.clip->id;
    return projectController_.executeCommand(std::make_unique<core::SetColorGradeCommand>(
        projectController_.activeSequenceId(),
        targetClipId,
        std::move(updated),
        mergeKey,
        desc));
}

bool InspectorModel::hasColorGradeControls() const {
    return isVisualClip();
}

bool InspectorModel::colorGradeEnabled() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.enabled : true;
}

void InspectorModel::setColorGradeEnabled(bool enabled) {
    (void)commitColorGradeMutation(
        {},
        enabled ? "Enable Color Grade" : "Bypass Color Grade",
        [enabled](core::ColorGrade& g) { g.enabled = enabled; });
}

bool InspectorModel::hasActiveColorGrade() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && core::hasStoredColorGradeAdjustments(ctx.clip->colorGrade);
}

double InspectorModel::cgExposure() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.exposure : 0.0;
}

void InspectorModel::setCgExposure(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -4.0f, 4.0f);
    (void)commitColorGradeMutation(
        "cg.exposure." + std::to_string(colorGradeDragEpoch_),
        "Adjust Exposure",
        [clamped](core::ColorGrade& g) { g.basic.exposure = clamped; });
}

double InspectorModel::cgContrast() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.contrast : 1.0;
}

void InspectorModel::setCgContrast(double v) {
    const float clamped = std::clamp(static_cast<float>(v), 0.0f, 2.5f);
    (void)commitColorGradeMutation(
        "cg.contrast." + std::to_string(colorGradeDragEpoch_),
        "Adjust Contrast",
        [clamped](core::ColorGrade& g) { g.basic.contrast = clamped; });
}

double InspectorModel::cgHighlights() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.highlights : 0.0;
}

void InspectorModel::setCgHighlights(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.highlights." + std::to_string(colorGradeDragEpoch_),
        "Adjust Highlights",
        [clamped](core::ColorGrade& g) { g.basic.highlights = clamped; });
}

double InspectorModel::cgShadows() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.shadows : 0.0;
}

void InspectorModel::setCgShadows(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.shadows." + std::to_string(colorGradeDragEpoch_),
        "Adjust Shadows",
        [clamped](core::ColorGrade& g) { g.basic.shadows = clamped; });
}

double InspectorModel::cgWhites() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.whites : 0.0;
}

void InspectorModel::setCgWhites(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.whites." + std::to_string(colorGradeDragEpoch_),
        "Adjust Whites",
        [clamped](core::ColorGrade& g) { g.basic.whites = clamped; });
}

double InspectorModel::cgBlacks() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.blacks : 0.0;
}

void InspectorModel::setCgBlacks(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.blacks." + std::to_string(colorGradeDragEpoch_),
        "Adjust Blacks",
        [clamped](core::ColorGrade& g) { g.basic.blacks = clamped; });
}

double InspectorModel::cgTemperature() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.temperature : 0.0;
}

void InspectorModel::setCgTemperature(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.temp." + std::to_string(colorGradeDragEpoch_),
        "Adjust Temperature",
        [clamped](core::ColorGrade& g) { g.basic.temperature = clamped; });
}

double InspectorModel::cgTint() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.tint : 0.0;
}

void InspectorModel::setCgTint(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.tint." + std::to_string(colorGradeDragEpoch_),
        "Adjust Tint",
        [clamped](core::ColorGrade& g) { g.basic.tint = clamped; });
}

double InspectorModel::cgSaturation() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.saturation : 1.0;
}

void InspectorModel::setCgSaturation(double v) {
    const float clamped = std::clamp(static_cast<float>(v), 0.0f, 2.5f);
    (void)commitColorGradeMutation(
        "cg.saturation." + std::to_string(colorGradeDragEpoch_),
        "Adjust Saturation",
        [clamped](core::ColorGrade& g) { g.basic.saturation = clamped; });
}

double InspectorModel::cgVibrance() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.basic.vibrance : 0.0;
}

void InspectorModel::setCgVibrance(double v) {
    const float clamped = std::clamp(static_cast<float>(v), -1.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.vibrance." + std::to_string(colorGradeDragEpoch_),
        "Adjust Vibrance",
        [clamped](core::ColorGrade& g) { g.basic.vibrance = clamped; });
}

double InspectorModel::cgSharpen() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.sharpen : 0.0;
}

void InspectorModel::setCgSharpen(double amount01) {
    if (!std::isfinite(amount01)) {
        return;
    }
    const float clamped = std::clamp(static_cast<float>(amount01), 0.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.sharpen." + std::to_string(colorGradeDragEpoch_),
        "Adjust Sharpen",
        [clamped](core::ColorGrade& g) { g.sharpen = clamped; });
}

bool InspectorModel::hasHslSecondary() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && !core::isHslSecondaryIdentity(ctx.clip->colorGrade.hslSecondary);
}

QVariantMap InspectorModel::hslRangeState(int rangeIndex) const {
    core::HslRangeAdjustment a;
    const auto ctx = findSelected();
    if (ctx.clip != nullptr && rangeIndex >= 0 &&
        rangeIndex < static_cast<int>(core::kHslColorRangeCount)) {
        a = ctx.clip->colorGrade.hslSecondary.ranges[static_cast<std::size_t>(rangeIndex)];
    }
    return QVariantMap{
        {QStringLiteral("hue"), static_cast<double>(a.hueShift)},
        {QStringLiteral("saturation"), static_cast<double>(a.saturationShift)},
        {QStringLiteral("lightness"), static_cast<double>(a.lightnessShift)},
        {QStringLiteral("isDefault"), a == core::HslRangeAdjustment{}},
    };
}

bool InspectorModel::setHslRangeValue(int rangeIndex, int component, double value) {
    if (rangeIndex < 0 || rangeIndex >= static_cast<int>(core::kHslColorRangeCount) ||
        component < 0 || component > 2 || !std::isfinite(value)) {
        return false;
    }
    const float clamped = std::clamp(static_cast<float>(value), -1.0f, 1.0f);
    return commitColorGradeMutation(
        "cg.hsl." + std::to_string(rangeIndex) + "." + std::to_string(component) + "." +
            std::to_string(colorGradeDragEpoch_),
        "Adjust HSL Secondary",
        [rangeIndex, component, clamped](core::ColorGrade& g) {
            core::HslRangeAdjustment& a =
                g.hslSecondary.ranges[static_cast<std::size_t>(rangeIndex)];
            (component == 0   ? a.hueShift
             : component == 1 ? a.saturationShift
                              : a.lightnessShift) = clamped;
        });
}

bool InspectorModel::resetHslRange(int rangeIndex) {
    if (rangeIndex < 0 || rangeIndex >= static_cast<int>(core::kHslColorRangeCount)) {
        return false;
    }
    return commitColorGradeMutation({}, "Reset HSL Range", [rangeIndex](core::ColorGrade& g) {
        g.hslSecondary.ranges[static_cast<std::size_t>(rangeIndex)] = {};
    });
}

bool InspectorModel::resetHslSecondary() {
    return commitColorGradeMutation(
        {}, "Reset HSL Secondary", [](core::ColorGrade& g) { g.hslSecondary = {}; });
}

bool InspectorModel::autoColorAvailable() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked) {
        return false;
    }
    const auto* media = std::get_if<core::MediaClipSource>(&ctx.clip->source);
    if (media == nullptr) {
        return false;
    }
    const auto& assets = projectController_.project().assets;
    const auto it = assets.find(media->assetId);
    return it != assets.end() && it->second.video.has_value() && !it->second.filePath.empty();
}

QString InspectorModel::autoColorStatus() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && ctx.clip->id == autoColorStatusClipId_ ? autoColorStatus_
                                                                         : QString();
}

bool InspectorModel::applyAutoColor() {
    if (autoColorBusy_ || !autoColorAvailable()) {
        return false;
    }
    const core::Clip& clip = *findSelected().clip;
    const core::AssetId assetId = std::get<core::MediaClipSource>(clip.source).assetId;
    const core::MediaAsset& assetRef = projectController_.project().assets.at(assetId);
    const core::EvaluatedInputColor evalInputColor =
        core::resolveClipInputColor(&assetRef, clip.inputColor);

    // The frame under the playhead first; if it has no tonal detail (fade from black, title
    // card), or the playhead is outside the clip, fall back to frames spread over the clip.
    std::vector<core::RationalTime> sourceTimes;
    if (playheadProvider_) {
        const core::RationalTime local = playheadProvider_() - clip.timelineStart;
        if (local >= core::RationalTime{0, clip.duration.rate()} && local < clip.duration) {
            sourceTimes.push_back(clip.mapToSourceTime(local));
        }
    }
    for (const int quarter : {2, 1, 3}) {
        sourceTimes.push_back(clip.mapToSourceTime(
            core::RationalTime{clip.duration.value() * quarter / 4, clip.duration.rate()}));
    }

    autoColorBusy_ = true;
    autoColorStatusClipId_ = clip.id;
    autoColorStatus_.clear();
    ++stateRevision_;
    Q_EMIT clipChanged();

    QThreadPool::globalInstance()->start(
        [self = QPointer<InspectorModel>(this),
         path = assetRef.filePath,
         evalInputColor,
         sourceTimes = std::move(sourceTimes),
         sequenceId = projectController_.activeSequenceId(),
         clipId = clip.id,
         assetId] {
            core::AutoColorCorrection correction;
            QString error;
            if (auto decoder = media::VideoDecoder::open(path)) {
                bool decodedAny = false;
                for (const core::RationalTime& t : sourceTimes) {
                    const auto frame = decoder.value()->decodeFrameAt(t);
                    if (!frame || frame.value() == nullptr) {
                        continue;
                    }
                    decodedAny = true;
                    correction = media::computeAutoColorCorrection(*frame.value(), evalInputColor);
                    if (correction.usable) {
                        break;
                    }
                }
                if (!decodedAny) {
                    error = QStringLiteral("Could not read a frame from this clip.");
                }
            } else {
                error = QStringLiteral("Could not open this clip's media file.");
            }
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [self, sequenceId, clipId, assetId, correction, error] {
                    if (!self.isNull()) {
                        self->finishAutoColor(sequenceId, clipId, assetId, correction, error);
                    }
                },
                Qt::QueuedConnection);
        });
    return true;
}

void InspectorModel::finishAutoColor(const core::SequenceId& sequenceId,
                                     const core::ClipId& clipId,
                                     const core::AssetId& assetId,
                                     const core::AutoColorCorrection& correction,
                                     const QString& error) {
    autoColorBusy_ = false;

    // The clip may have been removed, replaced, or locked while its frame was decoding
    const auto ctx = projectController_.activeSequenceId() == sequenceId ? findClip(clipId)
                                                                         : SelectedClipContext{};
    const auto* media =
        ctx.clip != nullptr ? std::get_if<core::MediaClipSource>(&ctx.clip->source) : nullptr;
    if (media != nullptr && media->assetId == assetId) {
        if (!error.isEmpty()) {
            autoColorStatus_ = error;
        } else if (!correction.usable) {
            autoColorStatus_ = QStringLiteral("This clip is too dark or too flat to analyze.");
        } else if (ctx.track->locked) {
            autoColorStatus_ = QStringLiteral("The track is locked.");
        } else {
            core::ColorGrade updated = ctx.clip->colorGrade;
            core::applyAutoColorCorrection(updated, correction);
            updated.enabled = true;
            if (updated == ctx.clip->colorGrade) {
                autoColorStatus_ = QStringLiteral("Already balanced. Nothing to change.");
            } else if (projectController_.executeCommand(
                           std::make_unique<core::SetColorGradeCommand>(
                               sequenceId, clipId, std::move(updated), "", "Auto Color"))) {
                autoColorStatus_ = QStringLiteral("Exposure, contrast and temperature set.");
            }
        }
    }
    ++stateRevision_;
    Q_EMIT clipChanged();
}

double InspectorModel::cgWheelLumaMix() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? ctx.clip->colorGrade.wheels.lumaMix : 1.0;
}

void InspectorModel::setCgWheelLumaMix(double v) {
    const float clamped = std::clamp(static_cast<float>(v), 0.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.lumamix." + std::to_string(colorGradeDragEpoch_),
        "Adjust Color Wheel Luma Mix",
        [clamped](core::ColorGrade& g) { g.wheels.lumaMix = clamped; });
}

QVariantMap InspectorModel::colorWheelState(int wheelIndex) const {
    QVariantMap out;
    const auto ctx = findSelected();
    const core::Vec4 w = (ctx.clip != nullptr)
                             ? selectWheelConst(ctx.clip->colorGrade.wheels, wheelIndex)
                             : core::Vec4{0.0f, 0.0f, 0.0f, 0.0f};
    const core::Vec2 disc = core::rgbOffsetToWheelDisc(w, 0.5f);
    const bool isDef = std::abs(w.x) <= 1e-5f && std::abs(w.y) <= 1e-5f &&
                       std::abs(w.z) <= 1e-5f && std::abs(w.w) <= 1e-5f;
    out.insert(QStringLiteral("x"), static_cast<double>(disc.x));
    out.insert(QStringLiteral("y"), static_cast<double>(disc.y));
    out.insert(QStringLiteral("luma"), static_cast<double>(w.w));
    out.insert(QStringLiteral("r"), static_cast<double>(w.x));
    out.insert(QStringLiteral("g"), static_cast<double>(w.y));
    out.insert(QStringLiteral("b"), static_cast<double>(w.z));
    out.insert(QStringLiteral("isDefault"), isDef);
    return out;
}

bool InspectorModel::setColorWheelDisc(int wheelIndex, double dx, double dy, bool coalesce) {
    const int clampedIdx = std::clamp(wheelIndex, 0, 3);
    const std::string mergeKey =
        coalesce ? ("cg.wheel.disc." + std::to_string(clampedIdx) + "." +
                    std::to_string(colorGradeDragEpoch_))
                 : std::string{};
    return commitColorGradeMutation(
        mergeKey,
        "Adjust Color Wheel",
        [clampedIdx, dx, dy](core::ColorGrade& g) {
            core::Vec4& dst = selectWheelMut(g.wheels, clampedIdx);
            dst = core::wheelDiscToRgbOffset(
                static_cast<float>(dx), static_cast<float>(dy), dst.w, 0.5f);
        });
}

bool InspectorModel::setColorWheelLuma(int wheelIndex, double luma, bool coalesce) {
    const int clampedIdx = std::clamp(wheelIndex, 0, 3);
    const float clampedLuma = std::clamp(static_cast<float>(luma), -0.75f, 0.75f);
    const std::string mergeKey =
        coalesce ? ("cg.wheel.luma." + std::to_string(clampedIdx) + "." +
                    std::to_string(colorGradeDragEpoch_))
                 : std::string{};
    return commitColorGradeMutation(
        mergeKey,
        "Adjust Color Wheel Luma",
        [clampedIdx, clampedLuma](core::ColorGrade& g) {
            selectWheelMut(g.wheels, clampedIdx).w = clampedLuma;
        });
}

bool InspectorModel::resetColorWheel(int wheelIndex) {
    const int clampedIdx = std::clamp(wheelIndex, 0, 3);
    return commitColorGradeMutation({}, "Reset Color Wheel", [clampedIdx](core::ColorGrade& g) {
        selectWheelMut(g.wheels, clampedIdx) = core::Vec4{0.0f, 0.0f, 0.0f, 0.0f};
    });
}

void InspectorModel::setActiveColorCurve(int curveIndex) {
    const int clamped = std::clamp(curveIndex, 0, 7);
    if (activeColorCurve_ == clamped) {
        return;
    }
    activeColorCurve_ = clamped;
    ++stateRevision_;
    Q_EMIT clipChanged();
}

QVariantList InspectorModel::colorCurvePoints() const {
    QVariantList out;
    const auto ctx = findSelected();
    const core::CurveSpline fallback =
        (activeColorCurve_ >= 4) ? core::CurveSpline::flat(0.5f) : core::CurveSpline::identity();
    const core::CurveSpline& spline =
        (ctx.clip != nullptr) ? selectCurveConst(ctx.clip->colorGrade.curves, activeColorCurve_)
                              : fallback;
    for (const core::Vec2& pt : spline.points()) {
        QVariantMap m;
        m.insert(QStringLiteral("x"), static_cast<double>(pt.x));
        m.insert(QStringLiteral("y"), static_cast<double>(pt.y));
        out.push_back(std::move(m));
    }
    return out;
}

QVariantList InspectorModel::colorCurveSamples() const {
    QVariantList out;
    const auto ctx = findSelected();
    const core::CurveSpline fallback =
        (activeColorCurve_ >= 4) ? core::CurveSpline::flat(0.5f) : core::CurveSpline::identity();
    const core::CurveSpline& spline =
        (ctx.clip != nullptr) ? selectCurveConst(ctx.clip->colorGrade.curves, activeColorCurve_)
                              : fallback;
    const auto baked = spline.bake1DLut(128U, 0.0f, 1.0f);
    out.reserve(static_cast<qsizetype>(baked.size()));
    for (const float v : baked) {
        out.push_back(static_cast<double>(v));
    }
    return out;
}

bool InspectorModel::updateColorCurvePoint(int pointIndex, double x, double y, bool coalesce) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || pointIndex < 0) {
        return false;
    }
    const core::CurveSpline& curSpline =
        selectCurveConst(ctx.clip->colorGrade.curves, activeColorCurve_);
    std::vector<core::Vec2> pts = curSpline.points();
    const auto uIdx = static_cast<std::size_t>(pointIndex);
    if (uIdx >= pts.size()) {
        return false;
    }

    float newX = std::clamp(static_cast<float>(x), 0.0f, 1.0f);
    const float newY = std::clamp(static_cast<float>(y), 0.0f, 1.0f);
    if (uIdx == 0U) {
        newX = 0.0f;
    } else if (uIdx + 1U == pts.size()) {
        newX = 1.0f;
    } else {
        const float minX = pts[uIdx - 1U].x + 0.01f;
        const float maxX = pts[uIdx + 1U].x - 0.01f;
        newX = std::clamp(newX, minX, std::max(minX, maxX));
    }
    pts[uIdx] = core::Vec2{newX, newY};

    const int curveIdx = activeColorCurve_;
    const std::string mergeKey =
        coalesce ? ("cg.curve." + std::to_string(curveIdx) + "." +
                    std::to_string(pointIndex) + "." + std::to_string(colorGradeDragEpoch_))
                 : std::string{};
    return commitColorGradeMutation(
        mergeKey,
        "Edit Color Curve",
        [curveIdx, movedPts = std::move(pts)](core::ColorGrade& g) {
            selectCurveMut(g.curves, curveIdx).setPoints(movedPts);
        });
}

bool InspectorModel::addColorCurvePoint(double x, double y) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return false;
    }
    std::vector<core::Vec2> pts =
        selectCurveConst(ctx.clip->colorGrade.curves, activeColorCurve_).points();
    const float clampedX = std::clamp(static_cast<float>(x), 0.02f, 0.98f);
    const float clampedY = std::clamp(static_cast<float>(y), 0.0f, 1.0f);
    pts.push_back(core::Vec2{clampedX, clampedY});

    const int curveIdx = activeColorCurve_;
    return commitColorGradeMutation(
        {},
        "Add Color Curve Point",
        [curveIdx, movedPts = std::move(pts)](core::ColorGrade& g) {
            selectCurveMut(g.curves, curveIdx).setPoints(movedPts);
        });
}

bool InspectorModel::removeColorCurvePoint(int pointIndex) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return false;
    }
    std::vector<core::Vec2> pts =
        selectCurveConst(ctx.clip->colorGrade.curves, activeColorCurve_).points();
    // Preserve start/end anchor knots `[0]` and `[size - 1]`
    if (pointIndex <= 0 || static_cast<std::size_t>(pointIndex + 1) >= pts.size() ||
        pts.size() <= 2U) {
        return false;
    }
    pts.erase(pts.begin() + pointIndex);

    const int curveIdx = activeColorCurve_;
    return commitColorGradeMutation(
        {},
        "Remove Color Curve Point",
        [curveIdx, movedPts = std::move(pts)](core::ColorGrade& g) {
            selectCurveMut(g.curves, curveIdx).setPoints(movedPts);
        });
}

bool InspectorModel::resetActiveColorCurve() {
    const int curveIdx = activeColorCurve_;
    const core::CurveSpline resetSpline =
        (curveIdx >= 4) ? core::CurveSpline::flat(0.5f) : core::CurveSpline::identity();
    return commitColorGradeMutation(
        {},
        "Reset Color Curve",
        [curveIdx, resetSpline](core::ColorGrade& g) {
            selectCurveMut(g.curves, curveIdx) = resetSpline;
        });
}

bool InspectorModel::resetAllColorCurves() {
    return commitColorGradeMutation({}, "Reset All Color Curves", [](core::ColorGrade& g) {
        g.curves = core::ColorCurves{};
    });
}

bool InspectorModel::cgLutEnabled() const {
    const auto ctx = findSelected();
    return ctx.clip != nullptr && ctx.clip->colorGrade.lut.enabled;
}

void InspectorModel::setCgLutEnabled(bool enabled) {
    (void)commitColorGradeMutation(
        {},
        enabled ? "Enable 3D LUT" : "Disable 3D LUT",
        [enabled](core::ColorGrade& g) { g.lut.enabled = enabled; });
}

QString InspectorModel::cgLutPath() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->colorGrade.lut.lutPath.empty()) {
        return {};
    }
    return fsPathToQString(ctx.clip->colorGrade.lut.lutPath);
}

QString InspectorModel::cgLutFileName() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || ctx.clip->colorGrade.lut.lutPath.empty()) {
        return QStringLiteral("No .cube LUT loaded");
    }
    return fsPathToQString(ctx.clip->colorGrade.lut.lutPath.filename());
}

double InspectorModel::cgLutIntensity() const {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr) {
        return 1.0;
    }
    return static_cast<double>(
        ctx.clip->colorGrade.lut.intensity.evaluate(currentClipLocalTime(*ctx.clip)));
}

void InspectorModel::setCgLutIntensity(double intensity01) {
    const float clamped = std::clamp(static_cast<float>(intensity01), 0.0f, 1.0f);
    (void)commitColorGradeMutation(
        "cg.lut.intensity." + std::to_string(colorGradeDragEpoch_),
        "Adjust 3D LUT Intensity",
        [clamped](core::ColorGrade& g) { g.lut.intensity.setStaticValue(clamped); });
}

bool InspectorModel::loadCubeLutFile(const QString& filePath) {
    const auto ctx = findSelected();
    if (ctx.clip == nullptr || (ctx.track != nullptr && ctx.track->locked)) {
        return false;
    }

    const std::filesystem::path p = qStringToFsPath(filePath);
    const auto loadRes = render::sharedCubeLutCache().getOrLoad(p);
    if (!loadRes.hasValue()) {
        cgLutErrorText_ = QString::fromStdString(loadRes.error().message);
        ++stateRevision_;
        Q_EMIT clipChanged();
        return false;
    }

    cgLutErrorText_.clear();
    const bool committed = commitColorGradeMutation(
        {},
        "Load .cube 3D LUT",
        [p](core::ColorGrade& g) {
            g.enabled = true;
            g.lut.enabled = true;
            g.lut.lutPath = p;
        });
    if (!committed) {
        ++stateRevision_;
        Q_EMIT clipChanged();
    }
    return true;
}

bool InspectorModel::loadCubeLutUrl(const QUrl& fileUrl) {
    return loadCubeLutFile(fileUrl.toLocalFile());
}

bool InspectorModel::clearCubeLut() {
    cgLutErrorText_.clear();
    return commitColorGradeMutation({}, "Clear 3D LUT", [](core::ColorGrade& g) {
        g.lut.enabled = false;
        g.lut.lutPath.clear();
    });
}

void InspectorModel::beginColorGradeDrag() {
    ++colorGradeDragEpoch_;
}

void InspectorModel::endColorGradeDrag() {
    ++colorGradeDragEpoch_;
}

bool InspectorModel::resetColorGrade() {
    cgLutErrorText_.clear();
    return commitColorGradeMutation({}, "Reset Color Grade", [](core::ColorGrade& g) {
        g = core::ColorGrade{};
    });
}

} // namespace cutpro::app
