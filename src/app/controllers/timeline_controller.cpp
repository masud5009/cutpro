#include "controllers/timeline_controller.h"

#include <cutpro/core/commands/command.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/snap_index.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace cutpro::app {

TimelineController::TimelineController(
    ProjectController& projectController,
    MediaBinModel& mediaBinModel,
    std::function<core::RationalTime()> playheadTimeProvider,
    QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      mediaBinModel_(mediaBinModel),
      trackModel_(projectController, mediaBinModel, this),
      playheadProvider_(std::move(playheadTimeProvider)) {
    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        clearSelection();
        clearSnapGuide();
        Q_EMIT timelineMetricsChanged();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        revalidateSelection();
        Q_EMIT timelineMetricsChanged();
    });
}

void TimelineController::setPixelsPerSecond(double pps) {
    const double clamped = std::clamp(pps, 10.0, 500.0);
    if (std::abs(clamped - pixelsPerSecond_) < 1e-4) {
        return;
    }
    pixelsPerSecond_ = clamped;
    updateViewportWindow(lastScrollPx_, lastViewportWidthPx_);
    Q_EMIT zoomChanged();
}

void TimelineController::zoomIn() {
    setPixelsPerSecond(pixelsPerSecond_ * 1.35);
}

void TimelineController::zoomOut() {
    setPixelsPerSecond(pixelsPerSecond_ / 1.35);
}

void TimelineController::updateViewportWindow(double scrollOffsetPx, double viewportWidthPx) {
    lastScrollPx_ = std::max(0.0, scrollOffsetPx);
    lastViewportWidthPx_ = std::max(200.0, viewportWidthPx);
    const double startSec = lastScrollPx_ / pixelsPerSecond_;
    const double endSec = (lastScrollPx_ + lastViewportWidthPx_) / pixelsPerSecond_;
    trackModel_.setViewportRange(startSec, endSec);
}

void TimelineController::setSnappingEnabled(bool enabled) {
    if (snappingEnabled_ != enabled) {
        snappingEnabled_ = enabled;
        if (!snappingEnabled_) {
            clearSnapGuide();
        }
        Q_EMIT snappingChanged();
    }
}

double TimelineController::totalDurationSeconds() const {
    const auto snap = projectController_.snapshotPublisher().acquire();
    return (snap != nullptr) ? snap->totalDuration().toSecondsDouble() : 0.0;
}

double TimelineController::sequenceFps() const {
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        return seq->frameRate.toDouble();
    }
    return 30.0;
}

void TimelineController::selectClip(const QString& clipId) {
    if (selectedClipId_ == clipId) {
        return;
    }
    selectedClipId_ = clipId;
    trackModel_.setSelectedClipId(selectedClipId_);
    Q_EMIT selectionChanged();
}

void TimelineController::clearSelection() {
    selectClip(QString());
}

void TimelineController::revalidateSelection() {
    if (selectedClipId_.isEmpty()) {
        return;
    }
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        clearSelection();
        return;
    }
    const core::ClipId target{selectedClipId_.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == target) {
                return;
            }
        }
    }
    clearSelection();
}

core::RationalTime TimelineController::secondsToSequenceFrames(double seconds) const {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::Rational fps = (seq != nullptr) ? seq->frameRate : core::kRate30;
    const auto frames =
        static_cast<std::int64_t>(std::llround(std::max(0.0, seconds) * fps.toDouble()));
    return core::RationalTime{frames, fps};
}

double TimelineController::previewSnapSeconds(double rawSeconds,
                                              const QString& excludeClipId,
                                              double thresholdPx) {
    const double clampedSec = std::max(0.0, rawSeconds);
    if (!snappingEnabled_) {
        clearSnapGuide();
        return clampedSec;
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return clampedSec;
    }

    core::SnapBuildOptions opts;
    opts.includeOrigin = true;
    if (playheadProvider_) {
        opts.playheadTime = playheadProvider_();
    }
    if (!excludeClipId.isEmpty()) {
        const core::ClipId exId{excludeClipId.toStdString()};
        opts.excludedClipIds.insert(exId);
        // Also exclude linked sibling clips so a linked A/V pair never snaps against itself
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == exId && c.linkGroupId.has_value()) {
                    const auto siblings = core::findClipsInLinkGroup(*seq, *c.linkGroupId);
                    for (const auto& ref : siblings) {
                        opts.excludedClipIds.insert(ref.clipId);
                    }
                }
            }
        }
    }

    const core::SnapIndex snapIndex = core::SnapIndex::build(*seq, opts);
    const core::RationalTime query = secondsToSequenceFrames(clampedSec);
    const double threshSec = std::max(0.01, thresholdPx / pixelsPerSecond_);
    const auto threshTicks =
        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(threshSec * seq->frameRate.toDouble())));
    const core::RationalTime threshold{threshTicks, seq->frameRate};

    if (const auto match = snapIndex.findNearest(query, threshold); match.has_value()) {
        const double snappedSec = match->snappedTime.toSecondsDouble();
        if (std::abs(activeSnapGuideSec_ - snappedSec) > 1e-5) {
            activeSnapGuideSec_ = snappedSec;
            Q_EMIT snapGuideChanged();
        }
        return snappedSec;
    }

    clearSnapGuide();
    return clampedSec;
}

void TimelineController::clearSnapGuide() {
    if (activeSnapGuideSec_ >= 0.0) {
        activeSnapGuideSec_ = -1.0;
        Q_EMIT snapGuideChanged();
    }
}

bool TimelineController::addAssetToTimeline(const QString& assetId,
                                            const QString& preferredTrackId,
                                            double atSeconds) {
    const core::AssetId aid{assetId.toStdString()};
    const auto assetIt = projectController_.project().assets.find(aid);
    const core::Sequence* seq = projectController_.activeSequence();
    if (assetIt == projectController_.project().assets.end() || seq == nullptr) {
        return false;
    }
    const core::MediaAsset& asset = assetIt->second;

    const core::Rational fps = seq->frameRate;
    core::RationalTime clipDur = asset.duration.rescaledTo(fps, core::RoundingMode::Nearest);
    if (clipDur.value() <= 0) {
        clipDur = core::RationalTime{fps.num * 5 / fps.den, fps}; // 5s default for still images
    }

    auto findTrackEnd = [&](const core::TrackId& tid) -> core::RationalTime {
        core::RationalTime maxEnd{0, fps};
        for (const core::Track& t : seq->tracks) {
            if (t.id == tid) {
                for (const core::Clip& c : t.clips) {
                    const core::RationalTime e = (c.timelineStart + c.duration).rescaledTo(fps);
                    if (e > maxEnd) maxEnd = e;
                }
            }
        }
        return maxEnd;
    };

    auto findFirstUnlockedTrack = [&](core::TrackType desiredType) -> core::TrackId {
        if (!preferredTrackId.isEmpty()) {
            const core::TrackId pref{preferredTrackId.toStdString()};
            for (const core::Track& t : seq->tracks) {
                if (t.id == pref && t.type == desiredType && !t.locked) {
                    return t.id;
                }
            }
        }
        for (const core::Track& t : seq->tracks) {
            if (t.type == desiredType && !t.locked) {
                return t.id;
            }
        }
        return {};
    };

    const bool hasV = asset.video.has_value() || asset.kind == core::MediaKind::Image;
    const bool hasA = asset.audio.has_value();

    // Linked Video + Audio placement when asset has both streams and no audio-only track was forced
    if (hasV && hasA && preferredTrackId.isEmpty()) {
        const core::TrackId vTrackId = findFirstUnlockedTrack(core::TrackType::Video);
        const core::TrackId aTrackId = findFirstUnlockedTrack(core::TrackType::Audio);
        if (vTrackId.empty()) {
            return false;
        }

        const core::RationalTime startPos =
            (atSeconds >= 0.0) ? secondsToSequenceFrames(atSeconds)
                               : std::max(findTrackEnd(vTrackId),
                                          aTrackId.empty() ? core::RationalTime{0, fps}
                                                           : findTrackEnd(aTrackId));

        const core::ClipId vClipId{"clip_v_" + std::to_string(nextClipSeq_.fetch_add(1))};
        core::Clip vClip;
        vClip.id = vClipId;
        vClip.name = asset.name;
        vClip.source = core::MediaClipSource{aid};
        vClip.timelineStart = startPos;
        vClip.duration = clipDur;
        vClip.sourceIn = core::RationalTime{0, fps};

        if (!aTrackId.empty()) {
            const core::LinkGroupId linkId{"link_" + std::to_string(nextLinkSeq_.fetch_add(1))};
            vClip.linkGroupId = linkId;

            core::Clip aClip = vClip;
            aClip.id = core::ClipId{"clip_a_" + std::to_string(nextClipSeq_.fetch_add(1))};
            aClip.linkGroupId = linkId;

            auto macro = std::make_unique<core::MacroCommand>("Add Linked Clip: " + asset.name);
            macro->addCommand(std::make_unique<core::OverwriteClipCommand>(
                projectController_.activeSequenceId(), vTrackId, vClip));
            macro->addCommand(std::make_unique<core::OverwriteClipCommand>(
                projectController_.activeSequenceId(), aTrackId, aClip));

            if (projectController_.executeCommand(std::move(macro))) {
                selectClip(QString::fromStdString(vClipId.value()));
                return true;
            }
            return false;
        }
    }

    const core::TrackType targetType =
        hasV ? core::TrackType::Video : core::TrackType::Audio;
    const core::TrackId targetTrackId = findFirstUnlockedTrack(targetType);
    if (targetTrackId.empty()) {
        return false;
    }

    const core::RationalTime startPos =
        (atSeconds >= 0.0) ? secondsToSequenceFrames(atSeconds) : findTrackEnd(targetTrackId);

    const core::ClipId newClipId{"clip_" + std::to_string(nextClipSeq_.fetch_add(1))};
    core::Clip clip;
    clip.id = newClipId;
    clip.name = asset.name;
    clip.source = core::MediaClipSource{aid};
    clip.timelineStart = startPos;
    clip.duration = clipDur;
    clip.sourceIn = core::RationalTime{0, fps};

    bool isMagnetic = false;
    for (const core::Track& t : seq->tracks) {
        if (t.id == targetTrackId) isMagnetic = t.magnetic;
    }

    std::unique_ptr<core::ICommand> cmd;
    if (isMagnetic) {
        cmd = std::make_unique<core::InsertClipCommand>(
            projectController_.activeSequenceId(), targetTrackId, std::move(clip));
    } else {
        cmd = std::make_unique<core::OverwriteClipCommand>(
            projectController_.activeSequenceId(), targetTrackId, std::move(clip));
    }

    if (projectController_.executeCommand(std::move(cmd))) {
        selectClip(QString::fromStdString(newClipId.value()));
        return true;
    }
    return false;
}

bool TimelineController::moveClip(const QString& clipId,
                                  const QString& targetTrackId,
                                  double newStartSeconds) {
    clearSnapGuide();
    if (clipId.isEmpty() || targetTrackId.isEmpty()) {
        return false;
    }
    core::MoveClipOptions opts;
    opts.moveLinkedClips = true;
    opts.overwriteOnOverlap = true;

    return projectController_.executeCommand(std::make_unique<core::MoveClipCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.toStdString()},
        core::TrackId{targetTrackId.toStdString()},
        secondsToSequenceFrames(newStartSeconds),
        opts));
}

bool TimelineController::splitAtTime(double timelineSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const core::RationalTime splitTime = secondsToSequenceFrames(timelineSeconds);

    // 1. If selected clip spans `splitTime`, split it (and its linked group)
    if (!selectedClipId_.isEmpty()) {
        const core::ClipId selId{selectedClipId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == selId && splitTime > c.timelineStart &&
                    splitTime < (c.timelineStart + c.duration)) {
                    core::SplitClipOptions opts;
                    opts.splitLinkedClips = true;
                    const core::ClipId rightId{"clip_r_" + std::to_string(nextClipSeq_.fetch_add(1))};
                    opts.primaryRightClipId = rightId;
                    if (projectController_.executeCommand(std::make_unique<core::SplitClipCommand>(
                            projectController_.activeSequenceId(), selId, splitTime, opts))) {
                        selectClip(QString::fromStdString(rightId.value()));
                        return true;
                    }
                    return false;
                }
            }
        }
    }

    // 2. Otherwise split all unlocked clips under `splitTime` (deduplicating link groups)
    auto macro = std::make_unique<core::MacroCommand>("Split at Playhead");
    std::unordered_set<core::LinkGroupId> handledLinks;
    int count = 0;

    for (const core::Track& t : seq->tracks) {
        if (t.locked) {
            continue;
        }
        for (const core::Clip& c : t.clips) {
            if (splitTime > c.timelineStart && splitTime < (c.timelineStart + c.duration)) {
                if (c.linkGroupId.has_value()) {
                    if (handledLinks.contains(*c.linkGroupId)) {
                        continue;
                    }
                    handledLinks.insert(*c.linkGroupId);
                }
                core::SplitClipOptions opts;
                opts.splitLinkedClips = true;
                macro->addCommand(std::make_unique<core::SplitClipCommand>(
                    projectController_.activeSequenceId(), c.id, splitTime, opts));
                ++count;
            }
        }
    }

    if (count == 0) {
        return false;
    }
    return projectController_.executeCommand(std::move(macro));
}

bool TimelineController::splitAtPlayhead() {
    const double t = playheadProvider_ ? playheadProvider_().toSecondsDouble() : 0.0;
    return splitAtTime(t);
}

bool TimelineController::trimClip(const QString& clipId, bool trimInEdge, double deltaSeconds) {
    clearSnapGuide();
    const core::Sequence* seq = projectController_.activeSequence();
    if (clipId.isEmpty() || seq == nullptr) {
        return false;
    }
    const auto deltaFrames =
        static_cast<std::int64_t>(std::llround(deltaSeconds * seq->frameRate.toDouble()));
    if (deltaFrames == 0) {
        return false;
    }

    core::TrimClipOptions opts;
    opts.trimLinkedClips = true;
    opts.ripplePolicy = core::RipplePolicy::AutoTrackMode;

    return projectController_.executeCommand(std::make_unique<core::TrimClipCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.toStdString()},
        trimInEdge ? core::TrimEdge::In : core::TrimEdge::Out,
        core::RationalTime{deltaFrames, seq->frameRate},
        opts));
}

bool TimelineController::deleteSelectedClip(bool ripple) {
    if (selectedClipId_.isEmpty()) {
        return false;
    }
    const core::ClipId cid{selectedClipId_.toStdString()};
    core::DeleteClipOptions opts;
    opts.deleteLinkedClips = true;
    opts.propagateSyncLock = true;
    opts.ripplePolicy =
        ripple ? core::RipplePolicy::ForceRipple : core::RipplePolicy::AutoTrackMode;

    if (projectController_.executeCommand(std::make_unique<core::DeleteClipCommand>(
            projectController_.activeSequenceId(), cid, opts))) {
        clearSelection();
        return true;
    }
    return false;
}

bool TimelineController::toggleTrackMute(const QString& trackId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return false;
    const core::TrackId tid{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == tid) {
            core::TrackFlagsPatch p;
            p.muted = !t.muted;
            return projectController_.executeCommand(std::make_unique<core::ModifyTrackStateCommand>(
                projectController_.activeSequenceId(), tid, p, "Toggle Track Mute"));
        }
    }
    return false;
}

bool TimelineController::toggleTrackSolo(const QString& trackId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return false;
    const core::TrackId tid{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == tid) {
            core::TrackFlagsPatch p;
            p.solo = !t.solo;
            return projectController_.executeCommand(std::make_unique<core::ModifyTrackStateCommand>(
                projectController_.activeSequenceId(), tid, p, "Toggle Track Solo"));
        }
    }
    return false;
}

bool TimelineController::toggleTrackLock(const QString& trackId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return false;
    const core::TrackId tid{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == tid) {
            core::TrackFlagsPatch p;
            p.locked = !t.locked;
            return projectController_.executeCommand(std::make_unique<core::ModifyTrackStateCommand>(
                projectController_.activeSequenceId(), tid, p, "Toggle Track Lock"));
        }
    }
    return false;
}

bool TimelineController::toggleTrackSyncLock(const QString& trackId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return false;
    const core::TrackId tid{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == tid) {
            core::TrackFlagsPatch p;
            p.syncLock = !t.syncLock;
            return projectController_.executeCommand(std::make_unique<core::ModifyTrackStateCommand>(
                projectController_.activeSequenceId(), tid, p, "Toggle Track Sync-Lock"));
        }
    }
    return false;
}

bool TimelineController::toggleTrackMagnetic(const QString& trackId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) return false;
    const core::TrackId tid{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == tid) {
            core::TrackFlagsPatch p;
            p.magnetic = !t.magnetic;
            return projectController_.executeCommand(std::make_unique<core::ModifyTrackStateCommand>(
                projectController_.activeSequenceId(), tid, p, "Toggle Magnetic Track"));
        }
    }
    return false;
}

} // namespace cutpro::app
