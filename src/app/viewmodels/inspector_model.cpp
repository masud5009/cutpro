#include "viewmodels/inspector_model.h"

#include <cutpro/core/commands/keyframe_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/keyframe_ops.h>
#include <cutpro/core/model/speed_ramp_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <QColor>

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

} // namespace

InspectorModel::InspectorModel(ProjectController& projectController,
                               TimelineController& timelineController,
                               std::function<core::RationalTime()> playheadTimeProvider,
                               std::function<void(const core::RationalTime&)> seekCallback,
                               QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController),
      playheadProvider_(std::move(playheadTimeProvider)),
      seekCallback_(std::move(seekCallback)) {
    connect(&timelineController_, &TimelineController::selectionChanged, this, [this]() {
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
    const core::Sequence* seq = projectController_.activeSequence();
    if (selId.isEmpty() || seq == nullptr) {
        return {};
    }
    const core::ClipId cid{selId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == cid) {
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

    return projectController_.executeCommand(std::make_unique<core::SetTransitionCommand>(
        projectController_.activeSequenceId(),
        ctx.track->id,
        std::move(copy),
        mergeKey));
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

int InspectorModel::inAnimationType() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<int>(ts->inAnimation.type);
        }
    }
    return 0;
}

void InspectorModel::setInAnimationType(int typeCode) {
    const auto tp = static_cast<core::TextInOutAnimationType>(std::clamp(typeCode, 0, 7));
    commitClipMutation("", "Set Entry Animation", [tp](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->inAnimation.type = tp;
        }
    });
}

double InspectorModel::inAnimationDuration() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return ts->inAnimation.duration.toSecondsDouble();
        }
    }
    return 0.5;
}

void InspectorModel::setInAnimationDuration(double sec) {
    const auto ticks = static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.05, 5.0) * 1000.0));
    commitClipMutation("text.inDur", "Adjust Entry Animation Duration", [ticks](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->inAnimation.duration = core::RationalTime{ticks, core::Rational{1000, 1}};
        }
    });
}

int InspectorModel::outAnimationType() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<int>(ts->outAnimation.type);
        }
    }
    return 0;
}

void InspectorModel::setOutAnimationType(int typeCode) {
    const auto tp = static_cast<core::TextInOutAnimationType>(std::clamp(typeCode, 0, 7));
    commitClipMutation("", "Set Exit Animation", [tp](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->outAnimation.type = tp;
        }
    });
}

double InspectorModel::outAnimationDuration() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return ts->outAnimation.duration.toSecondsDouble();
        }
    }
    return 0.5;
}

void InspectorModel::setOutAnimationDuration(double sec) {
    const auto ticks = static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.05, 5.0) * 1000.0));
    commitClipMutation("text.outDur", "Adjust Exit Animation Duration", [ticks](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->outAnimation.duration = core::RationalTime{ticks, core::Rational{1000, 1}};
        }
    });
}

int InspectorModel::loopAnimationType() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return static_cast<int>(ts->loopAnimation.type);
        }
    }
    return 0;
}

void InspectorModel::setLoopAnimationType(int typeCode) {
    const auto tp = static_cast<core::TextLoopAnimationType>(std::clamp(typeCode, 0, 3));
    commitClipMutation("", "Set Loop Animation", [tp](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->loopAnimation.type = tp;
        }
    });
}

double InspectorModel::loopAnimationDuration() const {
    const auto ctx = findSelected();
    if (ctx.clip != nullptr) {
        if (const auto* ts = std::get_if<core::TextClipSource>(&ctx.clip->source)) {
            return ts->loopAnimation.cycleDuration.toSecondsDouble();
        }
    }
    return 1.5;
}

void InspectorModel::setLoopAnimationDuration(double sec) {
    const auto ticks = static_cast<std::int64_t>(std::llround(std::clamp(sec, 0.15, 8.0) * 1000.0));
    commitClipMutation("text.loopDur", "Adjust Loop Cycle Duration", [ticks](core::Clip& c) {
        if (auto* ts = std::get_if<core::TextClipSource>(&c.source)) {
            ts->loopAnimation.cycleDuration = core::RationalTime{ticks, core::Rational{1000, 1}};
        }
    });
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

// ---- Selected Transition Inspector ----

bool InspectorModel::hasTransitionSelection() const {
    return findSelectedTransition().transition != nullptr;
}

QString InspectorModel::transitionName() const {
    const auto ctx = findSelectedTransition();
    if (ctx.transition == nullptr) return {};
    if (const auto* spec = core::TransitionCatalog::findTransition(ctx.transition->shaderId)) {
        return QString::fromStdString(spec->displayName);
    }
    return QString::fromStdString(ctx.transition->shaderId);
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
                const float fit = std::min(tw / srcW, th / srcH);
                return core::Vec2{(srcW * fit) / tw, (srcH * fit) / th};
            }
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

} // namespace cutpro::app
