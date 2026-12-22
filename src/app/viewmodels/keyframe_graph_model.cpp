#include "viewmodels/keyframe_graph_model.h"

#include <cutpro/core/commands/keyframe_commands.h>

#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <variant>

namespace cutpro::app {

namespace {

const core::Rational kGraphMicroRate{1000000, 1};

[[nodiscard]] core::RationalTime secondsToMicroTime(double seconds) noexcept {
    const auto ticks = static_cast<std::int64_t>(std::llround(seconds * 1000000.0));
    return core::RationalTime{ticks, kGraphMicroRate};
}

} // namespace

KeyframeGraphModel::KeyframeGraphModel(ProjectController& projectController,
                                       TimelineController& timelineController,
                                       PlaybackController& playbackController,
                                       QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      timelineController_(timelineController),
      playbackController_(playbackController) {
    connect(&timelineController_, &TimelineController::selectionChanged, this, [this]() {
        const QString curId = timelineController_.selectedClipId();
        if (curId != lastSelectedClipId_) {
            lastSelectedClipId_ = curId;
            selectedIndices_.clear();
            ensureValidActiveChannelForSelection();
        }
        rebuildCachedGraphSamples();
        Q_EMIT selectionChanged();
        Q_EMIT graphChanged();
        Q_EMIT playheadChanged();
    });

    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        rebuildCachedGraphSamples();
        Q_EMIT selectionChanged();
        Q_EMIT graphChanged();
        Q_EMIT playheadChanged();
    });

    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        lastSelectedClipId_.clear();
        selectedIndices_.clear();
        rebuildCachedGraphSamples();
        Q_EMIT selectionChanged();
        Q_EMIT graphChanged();
        Q_EMIT playheadChanged();
    });

    connect(&playbackController_,
            &PlaybackController::playheadChanged,
            this,
            &KeyframeGraphModel::playheadChanged);

    rebuildCachedGraphSamples();
}

void KeyframeGraphModel::setPanelVisible(bool visible) {
    if (panelVisible_ == visible) {
        return;
    }
    panelVisible_ = visible;
    Q_EMIT panelVisibleChanged();
}

void KeyframeGraphModel::togglePanel() {
    setPanelVisible(!panelVisible_);
}

KeyframeGraphModel::SelectedContext KeyframeGraphModel::findSelectedClip() const {
    const QString selId = timelineController_.selectedClipId();
    const core::Sequence* seq = projectController_.activeSequence();
    if (selId.isEmpty() || seq == nullptr) {
        return {};
    }
    const core::ClipId cid{selId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == cid) {
                return SelectedContext{&t, &c};
            }
        }
    }
    return {};
}

core::RationalTime KeyframeGraphModel::currentClampedLocalTime(const core::Clip& clip) const {
    const core::RationalTime now = playbackController_.currentTime();
    const core::RationalTime raw = now - clip.timelineStart;
    const core::RationalTime zero{0, clip.duration.rate()};
    if (raw <= zero) {
        return zero;
    }
    if (raw >= clip.duration) {
        return clip.duration;
    }
    return raw;
}

bool KeyframeGraphModel::isChannelApplicableToClip(const core::Track& track,
                                                   const core::Clip& clip,
                                                   core::KeyframeChannelId channel) const {
    const auto& spec = core::keyframeChannelSpec(channel);
    if (spec.isAudioChannel) {
        return std::holds_alternative<core::MediaClipSource>(clip.source) ||
               std::holds_alternative<core::SequenceClipSource>(clip.source);
    }
    return track.type != core::TrackType::Audio;
}

void KeyframeGraphModel::ensureValidActiveChannelForSelection() {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr || ctx.track == nullptr) {
        return;
    }
    if (isChannelApplicableToClip(*ctx.track, *ctx.clip, activeChannel_)) {
        return;
    }
    for (const auto& spec : core::allKeyframeChannelSpecs()) {
        if (isChannelApplicableToClip(*ctx.track, *ctx.clip, spec.id)) {
            activeChannel_ = spec.id;
            return;
        }
    }
}

bool KeyframeGraphModel::hasTargetClip() const {
    return findSelectedClip().clip != nullptr;
}

QString KeyframeGraphModel::clipId() const {
    const auto ctx = findSelectedClip();
    return (ctx.clip != nullptr) ? QString::fromStdString(ctx.clip->id.value()) : QString();
}

QString KeyframeGraphModel::clipName() const {
    const auto ctx = findSelectedClip();
    return (ctx.clip != nullptr) ? QString::fromStdString(ctx.clip->name) : QString();
}

double KeyframeGraphModel::clipStartSeconds() const {
    const auto ctx = findSelectedClip();
    return (ctx.clip != nullptr) ? ctx.clip->timelineStart.toSecondsDouble() : 0.0;
}

double KeyframeGraphModel::clipDurationSeconds() const {
    const auto ctx = findSelectedClip();
    return (ctx.clip != nullptr) ? std::max(0.01, ctx.clip->duration.toSecondsDouble()) : 1.0;
}

double KeyframeGraphModel::playheadClipLocalSeconds() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return 0.0;
    }
    return currentClampedLocalTime(*ctx.clip).toSecondsDouble();
}

bool KeyframeGraphModel::playheadInsideClip() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const core::RationalTime now = playbackController_.currentTime();
    return now >= ctx.clip->timelineStart && now <= ctx.clip->timelineRange().end();
}

bool KeyframeGraphModel::isAtKeyframe() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational tolRate =
        (seq != nullptr) ? core::Rational{seq->frameRate.num * 2, seq->frameRate.den}
                         : core::Rational{60, 1};
    const core::RationalTime tol{1, tolRate}; // Half-frame hit tolerance
    return core::findChannelKeyframeAt(
               *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip), tol)
        .has_value();
}

bool KeyframeGraphModel::hasPrevKeyframe() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    return core::findPrevChannelKeyframeTime(
               *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip))
        .has_value();
}

bool KeyframeGraphModel::hasNextKeyframe() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    return core::findNextChannelKeyframeTime(
               *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip))
        .has_value();
}

double KeyframeGraphModel::currentEvaluatedValue() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return static_cast<double>(core::keyframeChannelSpec(activeChannel_).defaultValue);
    }
    return static_cast<double>(core::evaluateChannelValue(
        *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip)));
}

double KeyframeGraphModel::currentEvaluatedSpeed() const {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return 0.0;
    }
    return core::evaluateChannelSpeed(
        *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip));
}

QVariantList KeyframeGraphModel::availableChannels() const {
    QVariantList out;
    const auto ctx = findSelectedClip();
    for (const auto& spec : core::allKeyframeChannelSpecs()) {
        if (ctx.clip != nullptr && ctx.track != nullptr &&
            !isChannelApplicableToClip(*ctx.track, *ctx.clip, spec.id)) {
            continue;
        }
        QVariantMap item;
        item.insert(QStringLiteral("channelId"), static_cast<int>(spec.id));
        item.insert(QStringLiteral("key"),
                    QString::fromUtf8(spec.key.data(), static_cast<qsizetype>(spec.key.size())));
        item.insert(QStringLiteral("name"),
                    QString::fromUtf8(spec.displayName.data(),
                                      static_cast<qsizetype>(spec.displayName.size())));
        item.insert(QStringLiteral("unit"),
                    QString::fromUtf8(spec.unitSuffix.data(),
                                      static_cast<qsizetype>(spec.unitSuffix.size())));
        item.insert(QStringLiteral("displayScale"), static_cast<double>(spec.displayScale));
        if (ctx.clip != nullptr) {
            const auto kfs = core::listChannelKeyframes(*ctx.clip, spec.id);
            item.insert(QStringLiteral("isAnimated"), !kfs.empty());
            item.insert(QStringLiteral("keyframeCount"), static_cast<int>(kfs.size()));
        } else {
            item.insert(QStringLiteral("isAnimated"), false);
            item.insert(QStringLiteral("keyframeCount"), 0);
        }
        out.push_back(std::move(item));
    }
    return out;
}

void KeyframeGraphModel::setActiveChannelId(int channelId) {
    const auto parsed = core::parseKeyframeChannelId(channelId);
    if (!parsed.has_value() || *parsed == activeChannel_) {
        return;
    }
    activeChannel_ = *parsed;
    selectedIndices_.clear();
    rebuildCachedGraphSamples();
    Q_EMIT selectionChanged();
    Q_EMIT graphChanged();
    Q_EMIT playheadChanged();
}

QString KeyframeGraphModel::activeChannelName() const {
    const auto& spec = core::keyframeChannelSpec(activeChannel_);
    return QString::fromUtf8(
        spec.displayName.data(), static_cast<qsizetype>(spec.displayName.size()));
}

QString KeyframeGraphModel::activeChannelUnit() const {
    const auto& spec = core::keyframeChannelSpec(activeChannel_);
    return QString::fromUtf8(
        spec.unitSuffix.data(), static_cast<qsizetype>(spec.unitSuffix.size()));
}

double KeyframeGraphModel::activeChannelDisplayScale() const {
    return static_cast<double>(core::keyframeChannelSpec(activeChannel_).displayScale);
}

double KeyframeGraphModel::channelMinRaw() const {
    return static_cast<double>(core::keyframeChannelSpec(activeChannel_).minValue);
}

double KeyframeGraphModel::channelMaxRaw() const {
    return static_cast<double>(core::keyframeChannelSpec(activeChannel_).maxValue);
}

void KeyframeGraphModel::setGraphMode(int mode) {
    const GraphMode nextMode = (mode == 1) ? SpeedGraph : ValueGraph;
    if (graphMode_ == nextMode) {
        return;
    }
    graphMode_ = nextMode;
    rebuildCachedGraphSamples();
    Q_EMIT graphChanged();
}

bool KeyframeGraphModel::isChannelAnimated() const {
    const auto ctx = findSelectedClip();
    return ctx.clip != nullptr && core::isChannelAnimated(*ctx.clip, activeChannel_);
}

int KeyframeGraphModel::keyframeCount() const {
    return static_cast<int>(cachedNodes_.size());
}

int KeyframeGraphModel::selectedInterpolation() const {
    if (selectedIndices_.empty()) {
        return -1;
    }
    const std::size_t idx = selectedIndices_.front();
    if (idx >= static_cast<std::size_t>(cachedNodes_.size())) {
        return -1;
    }
    return cachedNodes_[static_cast<qsizetype>(idx)]
        .toMap()
        .value(QStringLiteral("interpolation"), -1)
        .toInt();
}

int KeyframeGraphModel::selectedTangentMode() const {
    if (selectedIndices_.empty()) {
        return -1;
    }
    const std::size_t idx = selectedIndices_.front();
    if (idx >= static_cast<std::size_t>(cachedNodes_.size())) {
        return -1;
    }
    return cachedNodes_[static_cast<qsizetype>(idx)]
        .toMap()
        .value(QStringLiteral("tangentMode"), -1)
        .toInt();
}

void KeyframeGraphModel::selectKeyframe(int index, bool additive) {
    const int count = keyframeCount();
    if (index < 0 || index >= count) {
        if (!additive && !selectedIndices_.empty()) {
            selectedIndices_.clear();
            rebuildCachedGraphSamples();
            Q_EMIT selectionChanged();
            Q_EMIT graphChanged();
        }
        return;
    }
    const auto uIdx = static_cast<std::size_t>(index);
    if (!additive) {
        selectedIndices_ = {uIdx};
    } else if (std::find(selectedIndices_.begin(), selectedIndices_.end(), uIdx) ==
               selectedIndices_.end()) {
        selectedIndices_.push_back(uIdx);
        std::sort(selectedIndices_.begin(), selectedIndices_.end());
    }
    rebuildCachedGraphSamples();
    Q_EMIT selectionChanged();
    Q_EMIT graphChanged();
}

void KeyframeGraphModel::toggleSelectKeyframe(int index) {
    const int count = keyframeCount();
    if (index < 0 || index >= count) {
        return;
    }
    const auto uIdx = static_cast<std::size_t>(index);
    const auto it = std::find(selectedIndices_.begin(), selectedIndices_.end(), uIdx);
    if (it != selectedIndices_.end()) {
        selectedIndices_.erase(it);
    } else {
        selectedIndices_.push_back(uIdx);
        std::sort(selectedIndices_.begin(), selectedIndices_.end());
    }
    rebuildCachedGraphSamples();
    Q_EMIT selectionChanged();
    Q_EMIT graphChanged();
}

void KeyframeGraphModel::selectKeyframesInRect(double minTimeSec,
                                               double maxTimeSec,
                                               double minRawVal,
                                               double maxRawVal,
                                               bool additive) {
    const double tLo = std::min(minTimeSec, maxTimeSec);
    const double tHi = std::max(minTimeSec, maxTimeSec);
    const double vLo = std::min(minRawVal, maxRawVal);
    const double vHi = std::max(minRawVal, maxRawVal);

    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return;
    }
    const auto kfs = core::listChannelKeyframes(*ctx.clip, activeChannel_);
    std::unordered_set<std::size_t> nextSel;
    if (additive) {
        nextSel.insert(selectedIndices_.begin(), selectedIndices_.end());
    }
    for (std::size_t i = 0; i < kfs.size(); ++i) {
        const double t = kfs[i].time.toSecondsDouble();
        const double v = static_cast<double>(kfs[i].value);
        if (t >= tLo && t <= tHi && v >= vLo && v <= vHi) {
            nextSel.insert(i);
        }
    }

    selectedIndices_.assign(nextSel.begin(), nextSel.end());
    std::sort(selectedIndices_.begin(), selectedIndices_.end());
    rebuildCachedGraphSamples();
    Q_EMIT selectionChanged();
    Q_EMIT graphChanged();
}

void KeyframeGraphModel::selectAllKeyframes() {
    const int count = keyframeCount();
    selectedIndices_.resize(static_cast<std::size_t>(std::max(0, count)));
    for (int i = 0; i < count; ++i) {
        selectedIndices_[static_cast<std::size_t>(i)] = static_cast<std::size_t>(i);
    }
    rebuildCachedGraphSamples();
    Q_EMIT selectionChanged();
    Q_EMIT graphChanged();
}

void KeyframeGraphModel::clearSelection() {
    if (selectedIndices_.empty()) {
        return;
    }
    selectedIndices_.clear();
    rebuildCachedGraphSamples();
    Q_EMIT selectionChanged();
    Q_EMIT graphChanged();
}

bool KeyframeGraphModel::isKeyframeSelected(int index) const {
    if (index < 0) {
        return false;
    }
    return std::find(selectedIndices_.begin(),
                     selectedIndices_.end(),
                     static_cast<std::size_t>(index)) != selectedIndices_.end();
}

QVariantList KeyframeGraphModel::selectedIndices() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(selectedIndices_.size()));
    for (std::size_t idx : selectedIndices_) {
        out.push_back(static_cast<int>(idx));
    }
    return out;
}

void KeyframeGraphModel::focusChannel(int channelId, bool openPanel) {
    setActiveChannelId(channelId);
    if (openPanel) {
        setPanelVisible(true);
    }
}

void KeyframeGraphModel::focusClipKeyframe(const QString& targetClipId, double clipLocalSeconds) {
    if (targetClipId.isEmpty()) {
        return;
    }
    timelineController_.selectClip(targetClipId);
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return;
    }
    const core::RationalTime local = secondsToMicroTime(std::max(0.0, clipLocalSeconds));
    const core::RationalTime clampedLocal =
        (local > ctx.clip->duration) ? ctx.clip->duration : local;
    playbackController_.seekTime(ctx.clip->timelineStart + clampedLocal);

    // Focus the first animated channel that owns a keyframe at `clampedLocal` (if active channel doesn't)
    const core::RationalTime tol{2000, kGraphMicroRate}; // 2 ms
    if (const auto hitActive =
            core::findChannelKeyframeAt(*ctx.clip, activeChannel_, clampedLocal, tol);
        hitActive.has_value()) {
        selectKeyframe(static_cast<int>(*hitActive), false);
        return;
    }
    for (const auto& spec : core::allKeyframeChannelSpecs()) {
        if (!isChannelApplicableToClip(*ctx.track, *ctx.clip, spec.id)) {
            continue;
        }
        if (const auto hit = core::findChannelKeyframeAt(*ctx.clip, spec.id, clampedLocal, tol);
            hit.has_value()) {
            activeChannel_ = spec.id;
            selectedIndices_ = {*hit};
            rebuildCachedGraphSamples();
            Q_EMIT selectionChanged();
            Q_EMIT graphChanged();
            Q_EMIT playheadChanged();
            return;
        }
    }
}

void KeyframeGraphModel::seekClipLocalSeconds(double clipLocalSeconds) {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return;
    }
    const double clamped =
        std::clamp(clipLocalSeconds, 0.0, std::max(0.0, ctx.clip->duration.toSecondsDouble()));
    playbackController_.seekTime(ctx.clip->timelineStart + secondsToMicroTime(clamped));
}

bool KeyframeGraphModel::seekToPrevKeyframe() {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const auto prev = core::findPrevChannelKeyframeTime(
        *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip));
    if (!prev.has_value()) {
        return false;
    }
    playbackController_.seekTime(ctx.clip->timelineStart + *prev);
    if (const auto hit = core::findChannelKeyframeAt(
            *ctx.clip, activeChannel_, *prev, core::RationalTime{500, kGraphMicroRate});
        hit.has_value()) {
        selectKeyframe(static_cast<int>(*hit), false);
    }
    return true;
}

bool KeyframeGraphModel::seekToNextKeyframe() {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const auto next = core::findNextChannelKeyframeTime(
        *ctx.clip, activeChannel_, currentClampedLocalTime(*ctx.clip));
    if (!next.has_value()) {
        return false;
    }
    playbackController_.seekTime(ctx.clip->timelineStart + *next);
    if (const auto hit = core::findChannelKeyframeAt(
            *ctx.clip, activeChannel_, *next, core::RationalTime{500, kGraphMicroRate});
        hit.has_value()) {
        selectKeyframe(static_cast<int>(*hit), false);
    }
    return true;
}

void KeyframeGraphModel::beginInteractiveDrag() {
    ++dragEpoch_;
}

void KeyframeGraphModel::endInteractiveDrag() {
    ++dragEpoch_;
}

bool KeyframeGraphModel::executeKeyframeEdit(
    const std::string& mergeKey,
    const std::string& description,
    const std::function<bool(core::Clip&)>& mutator) {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr || ctx.track == nullptr || ctx.track->locked) {
        return false;
    }

    core::Clip updated = *ctx.clip;
    if (!mutator(updated) || updated == *ctx.clip) {
        return false;
    }

    const core::ClipId cid = updated.id;
    return projectController_.executeCommand(std::make_unique<core::EditClipKeyframesCommand>(
        projectController_.activeSequenceId(),
        cid,
        std::move(updated),
        mergeKey,
        description));
}

bool KeyframeGraphModel::toggleKeyframeAtPlayhead() {
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        return false;
    }
    const core::RationalTime localTime = currentClampedLocalTime(*ctx.clip);
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational tolRate = (seq != nullptr)
                                       ? core::Rational{seq->frameRate.num * 2, seq->frameRate.den}
                                       : core::Rational{60, 1};
    const core::RationalTime tol{1, tolRate};

    bool added = false;
    const bool ok = executeKeyframeEdit(
        "",
        "Toggle Keyframe",
        [&](core::Clip& c) {
            added = core::toggleChannelKeyframeAtTime(c, activeChannel_, localTime, tol);
            return true;
        });

    if (ok && added) {
        if (const auto ctxAfter = findSelectedClip(); ctxAfter.clip != nullptr) {
            if (const auto hit =
                    core::findChannelKeyframeAt(*ctxAfter.clip, activeChannel_, localTime, tol);
                hit.has_value()) {
                selectKeyframe(static_cast<int>(*hit), false);
            }
        }
    }
    return ok;
}

bool KeyframeGraphModel::addOrUpdateKeyframeAt(double clipLocalSeconds, double rawValue) {
    const core::RationalTime localTime = secondsToMicroTime(std::max(0.0, clipLocalSeconds));
    std::size_t insertedIdx = 0;
    const bool ok = executeKeyframeEdit(
        "",
        "Add Keyframe",
        [&](core::Clip& c) {
            core::Keyframe<float> kf;
            kf.time = localTime;
            kf.value = static_cast<float>(rawValue);
            kf.interpolation = core::InterpolationMode::Bezier;
            kf.tangentMode = core::TangentMode::Smooth;
            insertedIdx = core::upsertChannelKeyframe(c, activeChannel_, std::move(kf));
            return true;
        });
    if (ok) {
        selectKeyframe(static_cast<int>(insertedIdx), false);
    }
    return ok;
}

bool KeyframeGraphModel::moveSelectedKeyframes(double deltaTimeSeconds,
                                               double deltaRawValue,
                                               bool coalesce) {
    if (selectedIndices_.empty()) {
        return false;
    }
    const core::RationalTime dt = secondsToMicroTime(deltaTimeSeconds);
    const std::string mergeKey =
        coalesce ? ("kf.move." + std::to_string(dragEpoch_)) : std::string{};
    std::vector<std::size_t> updatedSel = selectedIndices_;

    const bool ok = executeKeyframeEdit(
        mergeKey,
        "Move Keyframes",
        [&](core::Clip& c) {
            const auto res = core::moveChannelKeyframes(
                c, activeChannel_, selectedIndices_, dt, static_cast<float>(deltaRawValue));
            if (!res.hasValue()) {
                return false;
            }
            updatedSel = res.value().updatedSelectedIndices;
            return true;
        });
    if (ok && updatedSel != selectedIndices_) {
        selectedIndices_ = std::move(updatedSel);
        rebuildCachedGraphSamples();
        Q_EMIT selectionChanged();
        Q_EMIT graphChanged();
    }
    return ok;
}

bool KeyframeGraphModel::scaleSelectedKeyframes(double anchorTimeSeconds,
                                                double scaleFactor,
                                                bool coalesce) {
    std::vector<std::size_t> targetIndices = selectedIndices_;
    if (targetIndices.size() < 2) {
        // Convenience: if < 2 keyframes are explicitly selected, scale all keyframes on the channel
        const int count = keyframeCount();
        if (count < 2) {
            return false;
        }
        targetIndices.resize(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            targetIndices[static_cast<std::size_t>(i)] = static_cast<std::size_t>(i);
        }
    }

    const core::RationalTime anchor = secondsToMicroTime(std::max(0.0, anchorTimeSeconds));
    const std::string mergeKey =
        coalesce ? ("kf.scale." + std::to_string(dragEpoch_)) : std::string{};

    return executeKeyframeEdit(
        mergeKey,
        "Time-Scale Keyframes",
        [&](core::Clip& c) {
            const auto res = core::scaleChannelKeyframesTime(
                c, activeChannel_, targetIndices, anchor, scaleFactor);
            return res.hasValue();
        });
}

bool KeyframeGraphModel::deleteSelectedKeyframes() {
    if (selectedIndices_.empty()) {
        return false;
    }
    const std::vector<std::size_t> toDelete = selectedIndices_;
    const bool ok = executeKeyframeEdit(
        "",
        "Delete Keyframes",
        [&](core::Clip& c) {
            return core::removeChannelKeyframes(c, activeChannel_, toDelete).hasValue();
        });
    if (ok) {
        selectedIndices_.clear();
        rebuildCachedGraphSamples();
        Q_EMIT selectionChanged();
        Q_EMIT graphChanged();
    }
    return ok;
}

bool KeyframeGraphModel::setTangentHandle(int keyframeIndex,
                                          bool isOutHandle,
                                          double dtSecondsOffset,
                                          double dvRawOffset,
                                          bool coalesce) {
    if (keyframeIndex < 0) {
        return false;
    }
    const std::string mergeKey =
        coalesce ? ("kf.tan." + std::to_string(keyframeIndex) +
                    (isOutHandle ? ".out." : ".in.") + std::to_string(dragEpoch_))
                 : std::string{};
    const core::Vec2 handle{
        static_cast<float>(dtSecondsOffset),
        static_cast<float>(dvRawOffset),
    };

    return executeKeyframeEdit(
        mergeKey,
        "Adjust Bezier Tangent",
        [&](core::Clip& c) {
            return core::setChannelKeyframeTangentHandle(
                       c,
                       activeChannel_,
                       static_cast<std::size_t>(keyframeIndex),
                       isOutHandle,
                       handle,
                       /*promoteSmoothToAlignedOnDrag=*/true)
                .hasValue();
        });
}

bool KeyframeGraphModel::setSelectedInterpolation(int interpolationMode) {
    const auto mode =
        static_cast<core::InterpolationMode>(std::clamp(interpolationMode, 0, 2));
    std::vector<std::size_t> targets = selectedIndices_;
    if (targets.empty()) {
        const int count = keyframeCount();
        targets.resize(static_cast<std::size_t>(std::max(0, count)));
        for (int i = 0; i < count; ++i) {
            targets[static_cast<std::size_t>(i)] = static_cast<std::size_t>(i);
        }
    }
    if (targets.empty()) {
        return false;
    }
    return executeKeyframeEdit(
        "",
        "Set Keyframe Interpolation",
        [&](core::Clip& c) {
            return core::setChannelKeyframeInterpolation(c, activeChannel_, targets, mode)
                .hasValue();
        });
}

bool KeyframeGraphModel::setSelectedTangentMode(int tangentMode) {
    const auto mode = static_cast<core::TangentMode>(std::clamp(tangentMode, 0, 2));
    std::vector<std::size_t> targets = selectedIndices_;
    if (targets.empty()) {
        const int count = keyframeCount();
        targets.resize(static_cast<std::size_t>(std::max(0, count)));
        for (int i = 0; i < count; ++i) {
            targets[static_cast<std::size_t>(i)] = static_cast<std::size_t>(i);
        }
    }
    if (targets.empty()) {
        return false;
    }
    return executeKeyframeEdit(
        "",
        "Set Keyframe Tangent Mode",
        [&](core::Clip& c) {
            return core::setChannelKeyframeTangentMode(c, activeChannel_, targets, mode)
                .hasValue();
        });
}

bool KeyframeGraphModel::applyEasingPreset(int presetId) {
    const auto preset = static_cast<core::EasingPreset>(std::clamp(presetId, 0, 4));
    const std::vector<std::size_t> targets = selectedIndices_;
    return executeKeyframeEdit(
        "",
        "Apply Keyframe Easing Preset",
        [&](core::Clip& c) {
            return core::applyChannelEasingPreset(c, activeChannel_, targets, preset).hasValue();
        });
}

void KeyframeGraphModel::rebuildCachedGraphSamples() {
    cachedNodes_.clear();
    cachedValueSamples_.clear();
    cachedSpeedSamples_.clear();

    const auto& spec = core::keyframeChannelSpec(activeChannel_);
    const auto ctx = findSelectedClip();
    if (ctx.clip == nullptr) {
        cachedGraphMin_ = static_cast<double>(spec.minValue);
        cachedGraphMax_ = static_cast<double>(spec.maxValue);
        selectedIndices_.clear();
        return;
    }

    const auto kfs = core::listChannelKeyframes(*ctx.clip, activeChannel_);
    // Prune out-of-range selected indices
    selectedIndices_.erase(
        std::remove_if(selectedIndices_.begin(),
                       selectedIndices_.end(),
                       [&](std::size_t idx) { return idx >= kfs.size(); }),
        selectedIndices_.end());
    std::unordered_set<std::size_t> selSet(selectedIndices_.begin(), selectedIndices_.end());

    cachedNodes_.reserve(static_cast<qsizetype>(kfs.size()));
    for (std::size_t i = 0; i < kfs.size(); ++i) {
        const auto& kf = kfs[i];
        QVariantMap node;
        node.insert(QStringLiteral("index"), static_cast<int>(i));
        node.insert(QStringLiteral("timeSec"), kf.time.toSecondsDouble());
        node.insert(QStringLiteral("value"), static_cast<double>(kf.value));
        node.insert(QStringLiteral("displayValue"),
                    static_cast<double>(kf.value * spec.displayScale));
        node.insert(QStringLiteral("interpolation"), static_cast<int>(kf.interpolation));
        node.insert(QStringLiteral("tangentMode"), static_cast<int>(kf.tangentMode));
        node.insert(QStringLiteral("inTangentX"), static_cast<double>(kf.inTangent.x));
        node.insert(QStringLiteral("inTangentY"), static_cast<double>(kf.inTangent.y));
        node.insert(QStringLiteral("outTangentX"), static_cast<double>(kf.outTangent.x));
        node.insert(QStringLiteral("outTangentY"), static_cast<double>(kf.outTangent.y));
        node.insert(QStringLiteral("selected"), selSet.contains(i));
        cachedNodes_.push_back(std::move(node));
    }

    const double durSec = std::max(0.01, ctx.clip->duration.toSecondsDouble());
    constexpr int kSampleSteps = 160;

    // Build sorted sample timestamps including exact pre/post step instants around keyframes
    // so `Hold` segments draw vertical steps cleanly in QML `Canvas`!
    std::vector<double> sampleTimes;
    sampleTimes.reserve(static_cast<std::size_t>(kSampleSteps) + 1U + kfs.size() * 2U);
    for (int s = 0; s <= kSampleSteps; ++s) {
        sampleTimes.push_back((durSec * static_cast<double>(s)) / static_cast<double>(kSampleSteps));
    }
    for (const auto& kf : kfs) {
        const double kt = std::clamp(kf.time.toSecondsDouble(), 0.0, durSec);
        if (kt > 1e-5) {
            sampleTimes.push_back(kt - 1e-5);
        }
        sampleTimes.push_back(kt);
    }
    std::sort(sampleTimes.begin(), sampleTimes.end());

    double minVal = 1e30;
    double maxVal = -1e30;
    double minSpd = 0.0;
    double maxSpd = 0.0;

    double lastT = -1.0;
    for (const double tSec : sampleTimes) {
        if (lastT >= 0.0 && (tSec - lastT) < 5e-7) {
            continue;
        }
        lastT = tSec;
        const core::RationalTime rt = secondsToMicroTime(tSec);
        const double val =
            static_cast<double>(core::evaluateChannelValue(*ctx.clip, activeChannel_, rt));
        const double spd = core::evaluateChannelSpeed(*ctx.clip, activeChannel_, rt);

        minVal = std::min(minVal, val);
        maxVal = std::max(maxVal, val);
        minSpd = std::min(minSpd, spd);
        maxSpd = std::max(maxSpd, spd);

        QVariantMap vPt;
        vPt.insert(QStringLiteral("t"), tSec);
        vPt.insert(QStringLiteral("v"), val);
        cachedValueSamples_.push_back(std::move(vPt));

        QVariantMap sPt;
        sPt.insert(QStringLiteral("t"), tSec);
        sPt.insert(QStringLiteral("v"), spd);
        cachedSpeedSamples_.push_back(std::move(sPt));
    }

    // Include Bezier handle endpoints in Value Graph vertical bounds so selected handles never clip
    for (std::size_t i = 0; i < kfs.size(); ++i) {
        if (selSet.contains(i) && kfs[i].interpolation == core::InterpolationMode::Bezier) {
            minVal = std::min(minVal, static_cast<double>(kfs[i].value + kfs[i].inTangent.y));
            maxVal = std::max(maxVal, static_cast<double>(kfs[i].value + kfs[i].inTangent.y));
            minVal = std::min(minVal, static_cast<double>(kfs[i].value + kfs[i].outTangent.y));
            maxVal = std::max(maxVal, static_cast<double>(kfs[i].value + kfs[i].outTangent.y));
        }
    }

    if (graphMode_ == ValueGraph) {
        if (minVal > maxVal) {
            minVal = static_cast<double>(spec.minValue);
            maxVal = static_cast<double>(spec.maxValue);
        }
        // For bounded `[0..1]` channels like Opacity/Crop, keep natural `[0..1]` baseline visible
        if (spec.minValue == 0.0f && spec.maxValue <= 1.0f) {
            minVal = std::min(minVal, 0.0);
            maxVal = std::max(maxVal, 1.0);
        }
        const double span = std::max(0.1, maxVal - minVal);
        const double pad = span * 0.14;
        cachedGraphMin_ = minVal - pad;
        cachedGraphMax_ = maxVal + pad;
    } else {
        const double absPeak = std::max({0.5, std::abs(minSpd), std::abs(maxSpd)});
        const double span = std::max(0.5, (maxSpd - minSpd));
        if (minSpd >= -1e-6) {
            cachedGraphMin_ = -0.12 * absPeak;
            cachedGraphMax_ = std::max(absPeak * 1.18, 0.5);
        } else if (maxSpd <= 1e-6) {
            cachedGraphMin_ = std::min(-absPeak * 1.18, -0.5);
            cachedGraphMax_ = 0.12 * absPeak;
        } else {
            const double pad = span * 0.15;
            cachedGraphMin_ = minSpd - pad;
            cachedGraphMax_ = maxSpd + pad;
        }
    }
}

} // namespace cutpro::app
