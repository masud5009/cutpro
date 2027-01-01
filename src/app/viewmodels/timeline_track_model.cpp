#include "viewmodels/timeline_track_model.h"

#include "viewmodels/timeline_clip_model.h"

#include <cutpro/core/math/blend_math.h>
#include <cutpro/core/math/clip_animation_evaluator.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/keyframe_ops.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/core/timeline/trim_tools.h>

#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace cutpro::app {

namespace {

[[nodiscard]] QVariantList sliceWaveformBars(const QVariantList& fullBars,
                                             double assetDurationSec,
                                             double sourceInSec,
                                             double clipDurationSec,
                                             int maxUiBars = 96) {
    if (fullBars.isEmpty() || assetDurationSec <= 1e-4 || clipDurationSec <= 1e-4) {
        return fullBars;
    }

    const int total = static_cast<int>(fullBars.size());
    const double normStart = std::clamp(sourceInSec / assetDurationSec, 0.0, 1.0);
    const double normEnd =
        std::clamp((sourceInSec + clipDurationSec) / assetDurationSec, normStart, 1.0);

    const int firstIdx = std::clamp(static_cast<int>(std::floor(normStart * total)), 0, total - 1);
    const int lastIdx = std::clamp(static_cast<int>(std::ceil(normEnd * total)), firstIdx + 1, total);
    const int span = std::max(1, lastIdx - firstIdx);
    const int outCount = std::min(span, maxUiBars);

    QVariantList sliced;
    sliced.reserve(outCount);
    for (int i = 0; i < outCount; ++i) {
        const int src0 = firstIdx + (i * span) / outCount;
        const int src1 = std::max(src0 + 1, firstIdx + ((i + 1) * span) / outCount);
        double peak = 0.02;
        for (int k = src0; k < std::min(src1, total); ++k) {
            peak = std::max(peak, fullBars[k].toDouble());
        }
        sliced.push_back(peak);
    }
    return sliced;
}

} // namespace

TimelineTrackModel::TimelineTrackModel(ProjectController& projectController,
                                       const MediaBinModel& mediaBinModel,
                                       QObject* parent)
    : QAbstractListModel(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel) {
    connect(&projectController_,
            &ProjectController::projectReset,
            this,
            &TimelineTrackModel::rebuildTrackOrder);
    connect(&projectController_,
            &ProjectController::activeSequenceChanged,
            this,
            &TimelineTrackModel::rebuildTrackOrder);
    connect(&projectController_,
            &ProjectController::projectMutated,
            this,
            &TimelineTrackModel::notifyClipsUpdated);
    connect(&mediaBinModel_,
            &MediaBinModel::assetImported,
            this,
            [this](const QString&, const QString&) { notifyClipsUpdated(); });
    connect(&mediaBinModel_, &MediaBinModel::previewsChanged, this, &TimelineTrackModel::notifyClipsUpdated);

    rebuildTrackOrder();
}

int TimelineTrackModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(displayTrackOrder_.size());
}

QString TimelineTrackModel::trackIdAtRow(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= displayTrackOrder_.size()) {
        return {};
    }
    return QString::fromStdString(displayTrackOrder_[static_cast<std::size_t>(row)].value());
}

void TimelineTrackModel::refreshClipModels() {
    QHash<QString, TimelineClipModel*> next;
    for (int row = 0; row < rowCount(); ++row) {
        const QString trackId = trackIdAtRow(row);
        TimelineClipModel* model = clipModels_.take(trackId);
        if (model == nullptr) {
            model = new TimelineClipModel(this);
        }
        model->setClips(data(index(row, 0), VisibleClipsRole).toList());
        next.insert(trackId, model);
    }
    for (TimelineClipModel* unused : std::as_const(clipModels_)) {
        unused->deleteLater();
    }
    clipModels_ = std::move(next);
}

void TimelineTrackModel::rebuildTrackOrder() {
    std::vector<core::TrackId> newOrder;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        for (auto it = seq->tracks.rbegin(); it != seq->tracks.rend(); ++it) {
            if (it->type != core::TrackType::Audio) {
                newOrder.push_back(it->id);
            }
        }
        for (const core::Track& t : seq->tracks) {
            if (t.type == core::TrackType::Audio) {
                newOrder.push_back(t.id);
            }
        }
    }

    beginResetModel();
    displayTrackOrder_ = std::move(newOrder);
    refreshClipModels();
    endResetModel();
    Q_EMIT tracksChanged();
}

void TimelineTrackModel::notifyClipsUpdated() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        rebuildTrackOrder();
        return;
    }
    std::vector<core::TrackId> expectedOrder;
    expectedOrder.reserve(seq->tracks.size());
    for (auto it = seq->tracks.rbegin(); it != seq->tracks.rend(); ++it) {
        if (it->type != core::TrackType::Audio) {
            expectedOrder.push_back(it->id);
        }
    }
    for (const core::Track& t : seq->tracks) {
        if (t.type == core::TrackType::Audio) {
            expectedOrder.push_back(t.id);
        }
    }
    if (expectedOrder != displayTrackOrder_) {
        rebuildTrackOrder();
        return;
    }
    if (!displayTrackOrder_.empty()) {
        refreshClipModels();
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0));
    }
}

void TimelineTrackModel::setViewportRange(double startSec, double endSec) {
    const double clampedStart = std::max(0.0, startSec);
    const double clampedEnd = std::max(clampedStart + 1.0, endSec);
    if (std::abs(clampedStart - viewportStartSec_) < 0.25 &&
        std::abs(clampedEnd - viewportEndSec_) < 0.25) {
        return;
    }
    viewportStartSec_ = clampedStart;
    viewportEndSec_ = clampedEnd;
    if (!displayTrackOrder_.empty()) {
        refreshClipModels();
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0),
                           {VisibleClipsRole, VisibleTransitionsRole});
    }
}

void TimelineTrackModel::setSelectedClipId(const QString& clipId) {
    QStringList list;
    if (!clipId.isEmpty()) {
        list.push_back(clipId);
    }
    setSelectedClipIds(list);
}

void TimelineTrackModel::setSelectedClipIds(const QStringList& clipIds) {
    QSet<QString> nextSet;
    for (const QString& id : clipIds) {
        if (!id.isEmpty()) {
            nextSet.insert(id);
        }
    }
    const QString primary = clipIds.isEmpty() ? QString() : clipIds.last();
    if (selectedClipId_ == primary && selectedClipIds_ == nextSet) {
        return;
    }
    selectedClipId_ = primary;
    selectedClipIds_ = std::move(nextSet);
    if (!displayTrackOrder_.empty()) {
        refreshClipModels();
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0),
                           {VisibleClipsRole});
    }
}

void TimelineTrackModel::setSelectedTransitionId(const QString& transitionId) {
    if (selectedTransitionId_ == transitionId) {
        return;
    }
    selectedTransitionId_ = transitionId;
    if (!displayTrackOrder_.empty()) {
        Q_EMIT dataChanged(index(0, 0),
                           index(static_cast<int>(displayTrackOrder_.size()) - 1, 0),
                           {VisibleTransitionsRole});
    }
}

QVariant TimelineTrackModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 ||
        static_cast<std::size_t>(index.row()) >= displayTrackOrder_.size()) {
        return {};
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }

    const core::TrackId& targetId = displayTrackOrder_[static_cast<std::size_t>(index.row())];
    const core::Track* track = nullptr;
    for (const core::Track& t : seq->tracks) {
        if (t.id == targetId) {
            track = &t;
            break;
        }
    }
    if (track == nullptr) {
        return {};
    }

    constexpr double kOverscanSec = 4.0;
    const double winStart = std::max(0.0, viewportStartSec_ - kOverscanSec);
    const double winEnd = viewportEndSec_ + kOverscanSec;

    switch (role) {
        case TrackIdRole:
            return QString::fromStdString(track->id.value());
        case TrackNameRole:
        case Qt::DisplayRole:
            return QString::fromStdString(track->name);
        case TrackTypeStringRole:
            if (track->type == core::TrackType::Audio) return QStringLiteral("audio");
            if (track->type == core::TrackType::Caption) return QStringLiteral("caption");
            return QStringLiteral("video");
        case IsVideoTrackRole:
            return track->type != core::TrackType::Audio;
        case MutedRole:
            return track->muted;
        case SoloRole:
            return track->solo;
        case LockedRole:
            return track->locked;
        case SyncLockRole:
            return track->syncLock;
        case MagneticRole:
            return track->magnetic;
        case ClipCountRole:
            return static_cast<int>(track->clips.size());
        case VisibleClipsRole: {
            QVariantList visible;
            for (std::size_t clipIdx = 0; clipIdx < track->clips.size(); ++clipIdx) {
                const core::Clip& clip = track->clips[clipIdx];
                const QString qClipId = QString::fromStdString(clip.id.value());
                const double cStart = clip.timelineStart.toSecondsDouble();
                const double cDur = clip.duration.toSecondsDouble();
                const double cEnd = cStart + cDur;
                const bool isSelected = selectedClipIds_.contains(qClipId);

                if (!isSelected && (cEnd < winStart || cStart > winEnd)) {
                    continue;
                }

                QVariantMap m;
                m.insert(QStringLiteral("clipId"), qClipId);
                m.insert(QStringLiteral("trackId"), QString::fromStdString(track->id.value()));
                m.insert(QStringLiteral("name"), QString::fromStdString(clip.name));
                m.insert(QStringLiteral("startSec"), cStart);
                m.insert(QStringLiteral("durationSec"), cDur);
                m.insert(QStringLiteral("sourceInSec"), clip.sourceIn.toSecondsDouble());
                m.insert(QStringLiteral("selected"), isSelected);
                m.insert(QStringLiteral("isVideo"), track->type != core::TrackType::Audio);
                m.insert(QStringLiteral("linked"), clip.linkGroupId.has_value());
                bool isMultiClipGroup = false;
                if (clip.linkGroupId.has_value()) {
                    const auto members = core::findClipsInLinkGroup(*seq, *clip.linkGroupId);
                    if (members.size() > 2U ||
                        (members.size() == 2U &&
                         members[0].trackIndex == members[1].trackIndex)) {
                        isMultiClipGroup = true;
                    } else if (clip.linkGroupId->value().starts_with("grp_merged")) {
                        isMultiClipGroup = true;
                    }
                }
                m.insert(QStringLiteral("isGrouped"), isMultiClipGroup);
                m.insert(QStringLiteral("isFlipped"),
                         (track->type != core::TrackType::Audio) &&
                             (clip.transform.flipHorizontal || clip.transform.flipVertical));
                m.insert(QStringLiteral("clipMuted"), clip.audioSettings.muted);

                QString clipKind = QStringLiteral("other");
                bool isNestedSequence = false;
                QString nestedSequenceId;
                bool isAdjustmentLayer = false;
                if (std::holds_alternative<core::MediaClipSource>(clip.source)) {
                    clipKind = (track->type == core::TrackType::Audio) ? QStringLiteral("audio")
                                                                       : QStringLiteral("media");
                } else if (const auto* seqSrc = std::get_if<core::SequenceClipSource>(&clip.source)) {
                    clipKind = (track->type == core::TrackType::Audio)
                                   ? QStringLiteral("nested_audio")
                                   : QStringLiteral("nested");
                    isNestedSequence = true;
                    nestedSequenceId = QString::fromStdString(seqSrc->sequenceId.value());
                } else if (std::holds_alternative<core::AdjustmentLayerSource>(clip.source)) {
                    clipKind = QStringLiteral("adjustment");
                    isAdjustmentLayer = true;
                } else if (std::holds_alternative<core::TextClipSource>(clip.source)) {
                    clipKind = (track->type == core::TrackType::Caption)
                                   ? QStringLiteral("caption")
                                   : QStringLiteral("text");
                } else if (std::holds_alternative<core::StickerClipSource>(clip.source)) {
                    clipKind = QStringLiteral("sticker");
                }
                m.insert(QStringLiteral("clipKind"), clipKind);
                m.insert(QStringLiteral("isNestedSequence"), isNestedSequence);
                m.insert(QStringLiteral("nestedSequenceId"), nestedSequenceId);
                m.insert(QStringLiteral("isAdjustmentLayer"), isAdjustmentLayer);

                const bool hasCustomBlend =
                    (track->type != core::TrackType::Audio) &&
                    (clip.blendMode != core::BlendMode::Normal);
                QString blendBadge;
                if (hasCustomBlend) {
                    if (const auto* bSpec = core::findBlendModeSpec(clip.blendMode)) {
                        blendBadge = QString::fromUtf8(
                            bSpec->badgeLabel.data(),
                            static_cast<qsizetype>(bSpec->badgeLabel.size()));
                    }
                }
                m.insert(QStringLiteral("hasCustomBlendMode"), hasCustomBlend);
                m.insert(QStringLiteral("blendModeBadge"), blendBadge);

                QString filterLabel;
                if (const auto optF = core::FilterPresetCatalog::evaluateClipFilter(
                        clip, core::RationalTime{0, seq->frameRate});
                    optF.has_value() && optF->enabled) {
                    if (const auto* spec = core::FilterPresetCatalog::findPreset(optF->presetId)) {
                        filterLabel = QString::fromStdString(spec->displayName);
                    }
                }
                m.insert(QStringLiteral("hasFilter"), !filterLabel.isEmpty());
                m.insert(QStringLiteral("filterName"), filterLabel);

                const bool hasGrade =
                    clip.colorGrade.enabled &&
                    core::hasStoredColorGradeAdjustments(clip.colorGrade);
                const bool hasLut =
                    hasGrade && clip.colorGrade.lut.enabled &&
                    !clip.colorGrade.lut.lutPath.empty();
                m.insert(QStringLiteral("hasColorGrade"), hasGrade);
                m.insert(QStringLiteral("hasLut"), hasLut);

                const bool isFreeze = clip.timeRemap.isFreezeFrame();
                const bool isRamp = clip.timeRemap.isSpeedRamp();
                const bool isRev = !isFreeze && clip.timeRemap.reverse;
                const double speedVal =
                    isFreeze ? 0.0 : (isRamp ? clip.timeRemap.averageNormalizedSpeed() : clip.timeRemap.rate);
                const bool customSpeed = !isFreeze && !isRamp && (std::abs(speedVal - 1.0) > 0.005);
                QString speedText;
                if (customSpeed) {
                    if (std::abs(speedVal - std::round(speedVal)) < 0.01) {
                        speedText = QStringLiteral("%1x").arg(static_cast<int>(std::llround(speedVal)));
                    } else if (speedVal < 1.0) {
                        speedText = QStringLiteral("%1x").arg(speedVal, 0, 'f', 2);
                        while (speedText.endsWith(QStringLiteral("0x")) &&
                               !speedText.endsWith(QStringLiteral(".0x"))) {
                            speedText.chop(2);
                            speedText.append(QLatin1Char('x'));
                        }
                    } else {
                        speedText = QStringLiteral("%1x").arg(speedVal, 0, 'f', 1);
                    }
                }
                m.insert(QStringLiteral("isFreezeFrame"), isFreeze);
                m.insert(QStringLiteral("isSpeedRamp"), isRamp);
                m.insert(QStringLiteral("isReversed"), isRev);
                m.insert(QStringLiteral("speedRate"), speedVal);
                m.insert(QStringLiteral("hasCustomSpeed"), customSpeed);
                m.insert(QStringLiteral("speedLabel"), speedText);

                QString thumbUrl;
                QString filmstripAssetId;
                double assetDurationSec = 0.0;
                bool isStillImage = false;
                QVariantList peaks;
                bool isPlaceholderSlot = false;
                bool isUnfilledPlaceholder = false;
                QString placeholderSlotId;
                const auto& manifest = projectController_.project().templateManifest;
                if (!manifest.placeholders.empty()) {
                    if (const auto* slot = manifest.findSlotForClip(clip.id); slot != nullptr) {
                        isPlaceholderSlot = true;
                        isUnfilledPlaceholder = !slot->filled;
                        placeholderSlotId = QString::fromStdString(slot->id.value());
                    }
                }

                if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
                    const std::string& aid = mediaSrc->assetId.value();
                    thumbUrl = mediaBinModel_.thumbnailUrlForAsset(aid);
                    m.insert(QStringLiteral("isFileMissing"), mediaBinModel_.isMissing(mediaSrc->assetId));
                    if (const auto aIt =
                            projectController_.project().assets.find(mediaSrc->assetId);
                        aIt != projectController_.project().assets.end()) {
                        if (aIt->second.filePath.empty() &&
                            (manifest.isTemplate ||
                             aIt->second.id.value().starts_with("placeholder_"))) {
                            isPlaceholderSlot = true;
                            isUnfilledPlaceholder = true;
                        } else {
                            assetDurationSec = std::max(0.0, aIt->second.duration.toSecondsDouble());
                            isStillImage = (aIt->second.kind == core::MediaKind::Image);
                            if (track->type != core::TrackType::Audio &&
                                aIt->second.video.has_value() &&
                                !mediaBinModel_.isMissing(mediaSrc->assetId)) {
                                filmstripAssetId = QString::fromLatin1(
                                    QUrl::toPercentEncoding(QString::fromStdString(aid)));
                            }
                            if (!isFreeze) {
                                const double assetDur = aIt->second.duration.toSecondsDouble();
                                const double srcSpanSec =
                                    clip.timeRemap.effectiveSourceSpan(clip.duration).toSecondsDouble();
                                peaks = sliceWaveformBars(mediaBinModel_.waveformPeaksForAsset(aid),
                                                          assetDur,
                                                          clip.sourceIn.toSecondsDouble(),
                                                          srcSpanSec);
                            }
                        }
                    }
                }
                bool hasBgRemoval = false;
                bool bgMatteStale = false;
                if (track->type != core::TrackType::Audio &&
                    std::holds_alternative<core::MediaClipSource>(clip.source)) {
                    const auto& bg = clip.backgroundRemoval;
                    if (bg.enabled || !bg.matteCachePath.empty()) {
                        const auto& mediaSrcBg = std::get<core::MediaClipSource>(clip.source);
                        const auto aItBg =
                            projectController_.project().assets.find(mediaSrcBg.assetId);
                        const bool validMatte =
                            (aItBg != projectController_.project().assets.end()) &&
                            core::isMatteCacheValidForClip(clip, aItBg->second);
                        bgMatteStale = !validMatte;
                        hasBgRemoval = bg.enabled || bgMatteStale;
                    }
                }
                m.insert(QStringLiteral("hasBgRemoval"), hasBgRemoval);
                m.insert(QStringLiteral("bgMatteStale"), bgMatteStale);
                m.insert(QStringLiteral("hasMasks"),
                         (track->type != core::TrackType::Audio) &&
                             core::hasAnyActiveMasksOnClip(clip));

                const bool isVisTrack = (track->type != core::TrackType::Audio);
                const auto optCk = core::VfxEffectCatalog::evaluateChromaKey(
                    clip, core::RationalTime{0, seq->frameRate});
                const auto optMb = core::VfxEffectCatalog::evaluateMotionBlur(
                    clip, core::RationalTime{0, seq->frameRate});
                m.insert(QStringLiteral("hasChromaKey"),
                         isVisTrack && optCk.has_value() && optCk->enabled);
                m.insert(QStringLiteral("hasMotionBlur"),
                         isVisTrack && optMb.has_value() && optMb->enabled);
                m.insert(QStringLiteral("isStabilized"),
                         isVisTrack && clip.stabilization.enabled &&
                             clip.stabilization.hasTrajectory());
                m.insert(QStringLiteral("isReframed"), isVisTrack && clip.reframe.active());
                m.insert(QStringLiteral("isCleanedUp"), isVisTrack && clip.cleanup.active());
                m.insert(QStringLiteral("isFollowing"),
                         isVisTrack && clip.follow.has_value() && clip.transform.positionX.isAnimated());
                m.insert(QStringLiteral("hasOpticalFlow"),
                         isVisTrack && !isFreeze &&
                             clip.timeRemap.frameBlend == core::FrameBlendMode::OpticalFlow);

                int enabledVfxCount = 0;
                QStringList enabledVfxNames;
                if (isVisTrack) {
                    const auto vfxList = core::VideoFxCatalog::listClipVideoFx(
                        clip, core::RationalTime{0, seq->frameRate});
                    for (const auto& vfxItem : vfxList) {
                        if (!vfxItem.enabled || vfxItem.intensity <= 0.0001f) {
                            continue;
                        }
                        ++enabledVfxCount;
                        if (const auto* spec = core::VideoFxCatalog::findEffect(vfxItem.fxId)) {
                            enabledVfxNames.push_back(QString::fromStdString(spec->displayName));
                        } else {
                            enabledVfxNames.push_back(QString::fromStdString(vfxItem.fxId));
                        }
                    }
                }
                m.insert(QStringLiteral("videoFxCount"), enabledVfxCount);
                m.insert(QStringLiteral("videoFxSummary"),
                         enabledVfxNames.join(QStringLiteral(", ")));

                QStringList animParts;
                if (isVisTrack) {
                    core::ClipAnimationSettings effAnim = clip.animation;
                    if (effAnim.isIdentity()) {
                        if (const auto* ts = std::get_if<core::TextClipSource>(&clip.source)) {
                            effAnim.inAnimation.type = static_cast<core::ClipInOutAnimationType>(
                                static_cast<std::uint8_t>(ts->inAnimation.type));
                            effAnim.outAnimation.type = static_cast<core::ClipInOutAnimationType>(
                                static_cast<std::uint8_t>(ts->outAnimation.type));
                            effAnim.comboAnimation.type = static_cast<core::ClipComboAnimationType>(
                                static_cast<std::uint8_t>(ts->loopAnimation.type));
                        }
                    }
                    if (effAnim.inAnimation.type != core::ClipInOutAnimationType::None &&
                        effAnim.inAnimation.intensity > 0.0f) {
                        animParts.push_back(QStringLiteral("In:") + QString::fromUtf8(
                            core::ClipAnimationEvaluator::toString(effAnim.inAnimation.type)));
                    }
                    if (effAnim.outAnimation.type != core::ClipInOutAnimationType::None &&
                        effAnim.outAnimation.intensity > 0.0f) {
                        animParts.push_back(QStringLiteral("Out:") + QString::fromUtf8(
                            core::ClipAnimationEvaluator::toString(effAnim.outAnimation.type)));
                    }
                    if (effAnim.comboAnimation.type != core::ClipComboAnimationType::None &&
                        effAnim.comboAnimation.intensity > 0.0f) {
                        animParts.push_back(QString::fromUtf8(
                            core::ClipAnimationEvaluator::toString(effAnim.comboAnimation.type)));
                    }
                }
                const bool has3D =
                    isVisTrack &&
                    (clip.transform.has3DPerspective(core::RationalTime{0, seq->frameRate}) ||
                     clip.transform.rotateXDegrees.isAnimated() ||
                     clip.transform.rotateYDegrees.isAnimated() ||
                     clip.transform.zDepthOffset.isAnimated());
                m.insert(QStringLiteral("hasClipAnimation"), !animParts.isEmpty());
                m.insert(QStringLiteral("clipAnimationSummary"),
                         animParts.join(QStringLiteral(", ")));
                m.insert(QStringLiteral("has3DPerspective"), has3D);

                // Media handle limits & adjacent cut indicators (Step 4.1)
                const core::HandleLimitInfo handles = core::computeClipHandleLimits(
                    projectController_.project(), seq->id, clip);
                const bool touchesLeft =
                    (clipIdx > 0U) &&
                    (track->clips[clipIdx - 1U].timelineRange().end() == clip.timelineStart);
                const bool touchesRight =
                    (clipIdx + 1U < track->clips.size()) &&
                    (clip.timelineRange().end() == track->clips[clipIdx + 1U].timelineStart);
                m.insert(QStringLiteral("atLeftMediaLimit"),
                         handles.hasFiniteLeftLimit && handles.atLeftMediaLimit);
                m.insert(QStringLiteral("atRightMediaLimit"),
                         handles.hasFiniteRightLimit && handles.atRightMediaLimit);
                m.insert(QStringLiteral("touchesLeftNeighbor"), touchesLeft);
                m.insert(QStringLiteral("touchesRightNeighbor"), touchesRight);

                // J-Cut / L-Cut Split-Edit Offset Indicator
                bool hasSplitOffset = false;
                qint64 splitInFrames = 0;
                qint64 splitOutFrames = 0;
                QString splitBadgeText;
                if (clip.linkGroupId.has_value()) {
                    const core::SplitEditOffsetInfo split =
                        core::computeSplitEditOffset(*seq, *clip.linkGroupId);
                    if (split.hasSplitOffset()) {
                        hasSplitOffset = true;
                        splitInFrames = static_cast<qint64>(split.inOffsetFrames);
                        splitOutFrames = static_cast<qint64>(split.outOffsetFrames);
                        auto fmtOff = [](qint64 f) -> QString {
                            const QString prefix = (f < 0) ? QStringLiteral("J ")
                                                           : QStringLiteral("L +");
                            return prefix + QString::number(f) + QStringLiteral("f");
                        };
                        if (splitInFrames != 0 &&
                            (splitOutFrames == 0 || splitInFrames == splitOutFrames)) {
                            splitBadgeText = fmtOff(splitInFrames);
                        } else if (splitOutFrames != 0 && splitInFrames == 0) {
                            splitBadgeText = fmtOff(splitOutFrames);
                        } else {
                            splitBadgeText = fmtOff(splitInFrames) + QStringLiteral(" / ") +
                                             fmtOff(splitOutFrames);
                        }
                    }
                }
                m.insert(QStringLiteral("hasSplitOffset"), hasSplitOffset);
                m.insert(QStringLiteral("splitOffsetInFrames"), splitInFrames);
                m.insert(QStringLiteral("splitOffsetOutFrames"), splitOutFrames);
                m.insert(QStringLiteral("splitEditBadgeText"), splitBadgeText);

                // Deduplicated clip-local keyframe timestamps for clickable `◆` timeline diamonds (Steps 4.2 & 4.6)
                std::vector<core::RationalTime> kfTimes =
                    core::collectAllClipKeyframeTimes(clip);
                for (const core::Mask& msk : clip.masks) {
                    const auto mskTimes = core::collectMaskKeyframeTimes(msk);
                    kfTimes.insert(kfTimes.end(), mskTimes.begin(), mskTimes.end());
                }
                if (kfTimes.size() > 1U) {
                    std::sort(kfTimes.begin(), kfTimes.end());
                    std::vector<core::RationalTime> dedup;
                    dedup.reserve(kfTimes.size());
                    for (const core::RationalTime& kt : kfTimes) {
                        if (dedup.empty() ||
                            std::abs((kt - dedup.back()).toSecondsDouble()) > 1e-4) {
                            dedup.push_back(kt);
                        }
                    }
                    kfTimes = std::move(dedup);
                }
                QVariantList kfSecList;
                if (!kfTimes.empty()) {
                    kfSecList.reserve(static_cast<qsizetype>(kfTimes.size()));
                    for (const core::RationalTime& kt : kfTimes) {
                        kfSecList.push_back(kt.toSecondsDouble());
                    }
                }
                m.insert(QStringLiteral("hasKeyframes"), !kfSecList.isEmpty());
                m.insert(QStringLiteral("keyframeTimesSec"), std::move(kfSecList));

                m.insert(QStringLiteral("isPlaceholderSlot"), isPlaceholderSlot);
                m.insert(QStringLiteral("isUnfilledPlaceholder"), isUnfilledPlaceholder);
                m.insert(QStringLiteral("placeholderSlotId"), placeholderSlotId);
                m.insert(QStringLiteral("thumbnailUrl"), thumbUrl);
                m.insert(QStringLiteral("filmstripAssetId"), filmstripAssetId);
                m.insert(QStringLiteral("assetDurationSec"), assetDurationSec);
                m.insert(QStringLiteral("isStillImage"), isStillImage);
                m.insert(QStringLiteral("waveformPeaks"), peaks);

                // Beats as seconds from the clip's start, thinned out where they would merge
                QVariantList beatSecs;
                const core::AudioClipSettings& audio = clip.audioSettings;
                if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source);
                    mediaSrc != nullptr && !audio.muted) {
                    const auto& assets = projectController_.project().assets;
                    if (const auto aIt = assets.find(mediaSrc->assetId);
                        aIt != assets.end() && aIt->second.beats.has_value()) {
                        for (const core::RationalTime& beat : core::clipBeatTimes(clip, aIt->second)) {
                            const double sec = beat.toSecondsDouble();
                            if (sec >= viewportStartSec_ - 1.0 && sec <= viewportEndSec_ + 1.0) {
                                beatSecs.push_back(sec - cStart);
                            }
                        }
                    }
                }
                m.insert(QStringLiteral("beatTimesSec"), beatSecs);
                m.insert(QStringLiteral("isMulticam"), clip.multicam.has_value());
                m.insert(QStringLiteral("audioTag"),
                         audio.stem.mode == core::StemMode::Vocals       ? QStringLiteral("VOCALS")
                         : audio.stem.mode == core::StemMode::Background ? QStringLiteral("MUSIC")
                         : audio.voiceChanger.isEnabled()                ? QStringLiteral("VOICE FX")
                         : audio.enhance.isEnabled()                     ? QStringLiteral("ENHANCED")
                                                                         : QString());
                visible.push_back(std::move(m));
            }
            return visible;
        }
        case VisibleTransitionsRole: {
            QVariantList visibleTrs;
            for (const core::Transition& tr : track->transitions) {
                const auto optWin =
                    core::TransitionHandleValidator::computeTransitionWindow(track->clips, tr);
                if (!optWin.has_value()) {
                    continue;
                }
                const QString qTrId = QString::fromStdString(tr.id.value());
                const double tStart = optWin->start().toSecondsDouble();
                const double tDur = optWin->duration().toSecondsDouble();
                const double tEnd = tStart + tDur;
                const bool isSelected = (qTrId == selectedTransitionId_);

                if (!isSelected && (tEnd < winStart || tStart > winEnd)) {
                    continue;
                }

                const auto* spec = core::TransitionCatalog::findTransition(tr.shaderId);
                const QString label =
                    QString::fromStdString(core::TransitionCatalog::displayNameFor(tr));

                QVariantMap tm;
                tm.insert(QStringLiteral("transitionId"), qTrId);
                tm.insert(QStringLiteral("trackId"), QString::fromStdString(track->id.value()));
                tm.insert(QStringLiteral("typeId"),
                          (spec != nullptr) ? QString::fromStdString(spec->id) : QString());
                tm.insert(QStringLiteral("label"), label);
                tm.insert(QStringLiteral("startSec"), tStart);
                tm.insert(QStringLiteral("durationSec"), tDur);
                tm.insert(QStringLiteral("isCrossClip"),
                          !tr.fromClipId.empty() && !tr.toClipId.empty());
                tm.insert(QStringLiteral("selected"), isSelected);
                visibleTrs.push_back(std::move(tm));
            }
            return visibleTrs;
        }
        case ClipModelRole:
            return QVariant::fromValue(static_cast<QObject*>(
                clipModels_.value(QString::fromStdString(track->id.value()))));
        default:
            return {};
    }
}

QHash<int, QByteArray> TimelineTrackModel::roleNames() const {
    return {
        {TrackIdRole, "trackId"},
        {TrackNameRole, "trackName"},
        {TrackTypeStringRole, "trackType"},
        {IsVideoTrackRole, "isVideoTrack"},
        {MutedRole, "muted"},
        {SoloRole, "solo"},
        {LockedRole, "locked"},
        {SyncLockRole, "syncLock"},
        {MagneticRole, "magnetic"},
        {ClipCountRole, "clipCount"},
        {VisibleClipsRole, "visibleClips"},
        {VisibleTransitionsRole, "visibleTransitions"},
        {ClipModelRole, "clipModel"},
    };
}

} // namespace cutpro::app
