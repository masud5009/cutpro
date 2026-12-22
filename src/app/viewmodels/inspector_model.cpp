#include "viewmodels/inspector_model.h"

#include <cutpro/core/commands/project_commands.h>

#include <algorithm>
#include <cmath>

namespace cutpro::app {

InspectorModel::InspectorModel(ProjectController& projectController,
                               TimelineController& timelineController,
                               QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController) {
    connect(&timelineController_, &TimelineController::selectionChanged, this, &InspectorModel::clipChanged);
    connect(&projectController_, &ProjectController::projectMutated, this, &InspectorModel::clipChanged);
    connect(&projectController_, &ProjectController::projectReset, this, &InspectorModel::clipChanged);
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

double InspectorModel::posX() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.position.staticValue().x) : 0.0;
}

void InspectorModel::setPosX(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -2.0, 2.0));
    commitClipMutation("clip.posX", "Adjust Position X", [clamped](core::Clip& c) {
        core::Vec2 p = c.transform.position.staticValue();
        p.x = clamped;
        c.transform.position.clearKeyframes();
        c.transform.position.setStaticValue(p);
    });
}

double InspectorModel::posY() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.position.staticValue().y) : 0.0;
}

void InspectorModel::setPosY(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -2.0, 2.0));
    commitClipMutation("clip.posY", "Adjust Position Y", [clamped](core::Clip& c) {
        core::Vec2 p = c.transform.position.staticValue();
        p.y = clamped;
        c.transform.position.clearKeyframes();
        c.transform.position.setStaticValue(p);
    });
}

double InspectorModel::scale() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.scale.staticValue().x) : 1.0;
}

void InspectorModel::setScale(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.05, 5.0));
    commitClipMutation("clip.scale", "Adjust Scale", [clamped](core::Clip& c) {
        c.transform.scale.clearKeyframes();
        c.transform.scale.setStaticValue(core::Vec2{clamped, clamped});
    });
}

double InspectorModel::rotationDegrees() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.rotationDegrees.staticValue()) : 0.0;
}

void InspectorModel::setRotationDegrees(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -180.0, 180.0));
    commitClipMutation("clip.rotation", "Adjust Rotation", [clamped](core::Clip& c) {
        c.transform.rotationDegrees.clearKeyframes();
        c.transform.rotationDegrees.setStaticValue(clamped);
    });
}

double InspectorModel::opacity() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->opacity.staticValue()) : 1.0;
}

void InspectorModel::setOpacity(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 1.0));
    commitClipMutation("clip.opacity", "Adjust Opacity", [clamped](core::Clip& c) {
        c.opacity.clearKeyframes();
        c.opacity.setStaticValue(clamped);
    });
}

double InspectorModel::cropLeft() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.crop.left.staticValue()) : 0.0;
}

void InspectorModel::setCropLeft(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropLeft", "Adjust Crop Left", [clamped](core::Clip& c) {
        c.transform.crop.left.clearKeyframes();
        c.transform.crop.left.setStaticValue(clamped);
    });
}

double InspectorModel::cropRight() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.crop.right.staticValue()) : 0.0;
}

void InspectorModel::setCropRight(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropRight", "Adjust Crop Right", [clamped](core::Clip& c) {
        c.transform.crop.right.clearKeyframes();
        c.transform.crop.right.setStaticValue(clamped);
    });
}

double InspectorModel::cropTop() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.crop.top.staticValue()) : 0.0;
}

void InspectorModel::setCropTop(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropTop", "Adjust Crop Top", [clamped](core::Clip& c) {
        c.transform.crop.top.clearKeyframes();
        c.transform.crop.top.setStaticValue(clamped);
    });
}

double InspectorModel::cropBottom() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->transform.crop.bottom.staticValue()) : 0.0;
}

void InspectorModel::setCropBottom(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, 0.0, 0.9));
    commitClipMutation("clip.cropBottom", "Adjust Crop Bottom", [clamped](core::Clip& c) {
        c.transform.crop.bottom.clearKeyframes();
        c.transform.crop.bottom.setStaticValue(clamped);
    });
}

double InspectorModel::gainDb() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->audioSettings.gainDb.staticValue()) : 0.0;
}

void InspectorModel::setGainDb(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -60.0, 12.0));
    commitClipMutation("clip.gainDb", "Adjust Audio Gain", [clamped](core::Clip& c) {
        c.audioSettings.gainDb.clearKeyframes();
        c.audioSettings.gainDb.setStaticValue(clamped);
    });
}

double InspectorModel::pan() const {
    const auto ctx = findSelected();
    return (ctx.clip != nullptr) ? static_cast<double>(ctx.clip->audioSettings.pan.staticValue()) : 0.0;
}

void InspectorModel::setPan(double v) {
    const auto clamped = static_cast<float>(std::clamp(v, -1.0, 1.0));
    commitClipMutation("clip.pan", "Adjust Audio Pan", [clamped](core::Clip& c) {
        c.audioSettings.pan.clearKeyframes();
        c.audioSettings.pan.setStaticValue(clamped);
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

} // namespace cutpro::app
