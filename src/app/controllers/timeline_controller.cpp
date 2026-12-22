#include "controllers/timeline_controller.h"

#include <cutpro/core/commands/command.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/commands/trim_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/snap_index.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/render/passes/sticker_cache.h>

#include <QFileInfo>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <filesystem>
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
        endTrimGesture();
        clearSelection();
        clearSnapGuide();
        Q_EMIT timelineMetricsChanged();
        Q_EMIT freezeAvailabilityChanged();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        revalidateSelection();
        Q_EMIT timelineMetricsChanged();
        Q_EMIT freezeAvailabilityChanged();
    });
    connect(this, &TimelineController::selectionChanged, this, &TimelineController::freezeAvailabilityChanged);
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

QVariantList TimelineController::builtInStickers() const {
    QVariantList list;
    for (const auto& info : render::StickerCache::builtInStickers()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(info.stickerId));
        m.insert(QStringLiteral("name"), QString::fromStdString(info.displayName));
        m.insert(QStringLiteral("animated"), info.animated);
        list.push_back(std::move(m));
    }
    return list;
}

QVariantList TimelineController::builtInTransitions() const {
    QVariantList list;
    for (const auto& spec : core::TransitionCatalog::builtInTransitions()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        m.insert(QStringLiteral("canonicalId"), QString::fromStdString(spec.canonicalId));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec.displayName));
        m.insert(QStringLiteral("category"),
                 QString::fromStdString(core::TransitionCatalog::categoryName(spec.category)));
        m.insert(QStringLiteral("defaultDurationSec"), spec.defaultDuration.toSecondsDouble());
        list.push_back(std::move(m));
    }
    return list;
}

QVariantList TimelineController::builtInFilterPresets() const {
    QVariantList list;
    for (const auto& spec : core::FilterPresetCatalog::builtInPresets()) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec.displayName));
        m.insert(QStringLiteral("category"),
                 QString::fromStdString(core::FilterPresetCatalog::categoryName(spec.category)));
        list.push_back(std::move(m));
    }
    return list;
}

void TimelineController::selectClip(const QString& clipId) {
    if (selectedClipId_ == clipId && selectedTransitionId_.isEmpty()) {
        return;
    }
    selectedClipId_ = clipId;
    selectedTransitionId_.clear();
    trackModel_.setSelectedClipId(selectedClipId_);
    trackModel_.setSelectedTransitionId(QString());
    Q_EMIT selectionChanged();
}

void TimelineController::selectTransition(const QString& transitionId) {
    if (selectedTransitionId_ == transitionId && selectedClipId_.isEmpty()) {
        return;
    }
    selectedTransitionId_ = transitionId;
    selectedClipId_.clear();
    trackModel_.setSelectedClipId(QString());
    trackModel_.setSelectedTransitionId(selectedTransitionId_);
    Q_EMIT selectionChanged();
}

void TimelineController::clearSelection() {
    if (selectedClipId_.isEmpty() && selectedTransitionId_.isEmpty()) {
        return;
    }
    selectedClipId_.clear();
    selectedTransitionId_.clear();
    trackModel_.setSelectedClipId(QString());
    trackModel_.setSelectedTransitionId(QString());
    Q_EMIT selectionChanged();
}

void TimelineController::revalidateSelection() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        clearSelection();
        return;
    }

    if (!selectedClipId_.isEmpty()) {
        const core::ClipId target{selectedClipId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == target) {
                    return;
                }
            }
        }
        clearSelection();
        return;
    }

    if (!selectedTransitionId_.isEmpty()) {
        const core::TransitionId targetTr{selectedTransitionId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Transition& tr : t.transitions) {
                if (tr.id == targetTr) {
                    return;
                }
            }
        }
        clearSelection();
    }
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

bool TimelineController::placeOverlayClipAbovePrimary(core::Clip clip,
                                                      const std::string& commandTitle) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }

    const core::TimeRange desiredRange = clip.timelineRange();
    std::vector<std::size_t> videoTrackIndices;
    std::size_t insertAfterVideoIdx = 0;
    for (std::size_t i = 0; i < seq->tracks.size(); ++i) {
        if (seq->tracks[i].type == core::TrackType::Video) {
            videoTrackIndices.push_back(i);
            insertAfterVideoIdx = i + 1U;
        }
    }

    // Prefer an unlocked overlay track strictly above primary V1 (`videoTrackIndices[0]`)
    core::TrackId chosenTrackId;
    for (std::size_t k = 1; k < videoTrackIndices.size(); ++k) {
        const core::Track& t = seq->tracks[videoTrackIndices[k]];
        if (t.locked) {
            continue;
        }
        bool hasOverlap = false;
        for (const core::Clip& existing : t.clips) {
            if (existing.timelineRange().overlaps(desiredRange)) {
                hasOverlap = true;
                break;
            }
        }
        if (!hasOverlap) {
            chosenTrackId = t.id;
            break;
        }
    }

    const QString qNewClipId = QString::fromStdString(clip.id.value());

    if (!chosenTrackId.empty()) {
        if (projectController_.executeCommand(std::make_unique<core::OverwriteClipCommand>(
                projectController_.activeSequenceId(), chosenTrackId, std::move(clip)))) {
            selectClip(qNewClipId);
            return true;
        }
        return false;
    }

    // Create a new unlocked overlay Video track above existing Video tracks (undoable in 1 step!)
    core::Track newOverlayTrack;
    for (;;) {
        const auto n = nextTrackSeq_.fetch_add(1, std::memory_order_relaxed);
        const core::TrackId candidate{"v" + std::to_string(n)};
        bool clash = false;
        for (const core::Track& t : seq->tracks) {
            if (t.id == candidate) {
                clash = true;
                break;
            }
        }
        if (!clash) {
            newOverlayTrack.id = candidate;
            newOverlayTrack.name = "V" + std::to_string(n) + "  •  Overlay";
            break;
        }
    }
    newOverlayTrack.type = core::TrackType::Video;
    newOverlayTrack.magnetic = false;
    newOverlayTrack.syncLock = true;
    newOverlayTrack.visible = true;

    const core::TrackId createdTid = newOverlayTrack.id;
    auto macro = std::make_unique<core::MacroCommand>(commandTitle);
    macro->addCommand(std::make_unique<core::AddTrackCommand>(
        projectController_.activeSequenceId(), std::move(newOverlayTrack), insertAfterVideoIdx));
    macro->addCommand(std::make_unique<core::OverwriteClipCommand>(
        projectController_.activeSequenceId(), createdTid, std::move(clip)));

    if (projectController_.executeCommand(std::move(macro))) {
        selectClip(qNewClipId);
        return true;
    }
    return false;
}

bool TimelineController::addTextClip(const QString& initialText,
                                     double atSeconds,
                                     double durationSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }

    const core::Rational fps = seq->frameRate;
    const double startSec =
        (atSeconds >= 0.0) ? atSeconds
                           : (playheadProvider_ ? std::max(0.0, playheadProvider_().toSecondsDouble())
                                                : 0.0);
    const core::RationalTime startPos = secondsToSequenceFrames(startSec);
    const auto durFrames = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(std::max(0.2, durationSeconds) * fps.toDouble())));

    const QString effectiveText =
        initialText.isEmpty() ? QStringLiteral("Title Text") : initialText;
    const QByteArray utf8Text = effectiveText.toUtf8();

    core::TextClipSource textSrc;
    textSrc.text = std::string(utf8Text.constData(), static_cast<std::size_t>(utf8Text.size()));
    textSrc.style.fontFamily = "Segoe UI";
    textSrc.style.fontSize = 68.0f;
    textSrc.style.bold = true;
    textSrc.style.alignment = core::TextAlignment::Center;
    textSrc.style.fillColor = core::ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
    textSrc.style.strokeEnabled = true;
    textSrc.style.strokeColor = core::ColorRGBA{0.05f, 0.06f, 0.09f, 1.0f};
    textSrc.style.strokeWidth = 3.0f;
    textSrc.style.shadow.enabled = true;
    textSrc.style.shadow.color = core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.65f};
    textSrc.style.shadow.blurRadius = 6.0f;

    core::Clip clip;
    clip.id = core::ClipId{"clip_txt_" + std::to_string(nextClipSeq_.fetch_add(1))};
    const QString shortLabel = effectiveText.simplified().left(24);
    const QByteArray labelUtf8 = shortLabel.toUtf8();
    clip.name = labelUtf8.isEmpty()
                    ? "Title"
                    : std::string(labelUtf8.constData(), static_cast<std::size_t>(labelUtf8.size()));
    clip.source = std::move(textSrc);
    clip.timelineStart = startPos;
    clip.duration = core::RationalTime{durFrames, fps};
    clip.sourceIn = core::RationalTime{0, fps};
    // Default lower-center / center-title placement
    clip.transform.position.setStaticValue(core::Vec2{0.0f, 0.25f});

    return placeOverlayClipAbovePrimary(std::move(clip), "Add Text Title");
}

bool TimelineController::addStickerClip(const QString& stickerIdOrPath,
                                        double atSeconds,
                                        double durationSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    const QString trimmed = stickerIdOrPath.trimmed();
    if (seq == nullptr || trimmed.isEmpty()) {
        return false;
    }

    const core::Rational fps = seq->frameRate;
    const double startSec =
        (atSeconds >= 0.0) ? atSeconds
                           : (playheadProvider_ ? std::max(0.0, playheadProvider_().toSecondsDouble())
                                                : 0.0);
    const core::RationalTime startPos = secondsToSequenceFrames(startSec);
    const auto durFrames = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(std::max(0.2, durationSeconds) * fps.toDouble())));

    core::StickerClipSource stickerSrc;
    stickerSrc.loopAnimation = true;
    stickerSrc.playbackRate = 1.0;

    std::string clipLabel = "Sticker";
    if (trimmed.startsWith(QStringLiteral("builtin:"))) {
        stickerSrc.stickerId = trimmed.toUtf8().toStdString();
        for (const auto& b : render::StickerCache::builtInStickers()) {
            if (b.stickerId == stickerSrc.stickerId) {
                clipLabel = b.displayName;
                break;
            }
        }
    } else {
        const QByteArray u8 = trimmed.toUtf8();
        stickerSrc.filePath = std::filesystem::path(std::u8string(u8.begin(), u8.end()));
        const QByteArray baseUtf8 = QFileInfo(trimmed).fileName().toUtf8();
        if (!baseUtf8.isEmpty()) {
            clipLabel =
                std::string(baseUtf8.constData(), static_cast<std::size_t>(baseUtf8.size()));
        }
    }

    core::Clip clip;
    clip.id = core::ClipId{"clip_stk_" + std::to_string(nextClipSeq_.fetch_add(1))};
    clip.name = clipLabel;
    clip.source = std::move(stickerSrc);
    clip.timelineStart = startPos;
    clip.duration = core::RationalTime{durFrames, fps};
    clip.sourceIn = core::RationalTime{0, fps};

    return placeOverlayClipAbovePrimary(std::move(clip), "Add Sticker: " + clipLabel);
}

bool TimelineController::addStickerFromUrl(const QUrl& fileUrl,
                                           double atSeconds,
                                           double durationSeconds) {
    const QString localPath = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    return addStickerClip(localPath, atSeconds, durationSeconds);
}

bool TimelineController::applyTransitionOnTrack(const QString& trackId,
                                                const QString& fromClipId,
                                                const QString& toClipId,
                                                const QString& transitionId,
                                                double durationSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::TransitionSpec* spec =
        core::TransitionCatalog::findTransition(transitionId.trimmed().toUtf8().toStdString());
    if (seq == nullptr || spec == nullptr || trackId.isEmpty()) {
        return false;
    }

    const core::Rational fps = seq->frameRate;
    core::RationalTime dur = spec->defaultDuration.rescaledTo(fps, core::RoundingMode::Nearest);
    if (durationSeconds > 0.0) {
        const auto frames = std::max<std::int64_t>(
            1, static_cast<std::int64_t>(std::llround(durationSeconds * fps.toDouble())));
        dur = core::RationalTime{frames, fps};
    }

    core::Transition tr;
    tr.id = core::TransitionId{"tr_" + std::to_string(nextTransitionSeq_.fetch_add(1))};
    tr.fromClipId = core::ClipId{fromClipId.toStdString()};
    tr.toClipId = core::ClipId{toClipId.toStdString()};
    tr.alignment = core::CutAlignment::Center;
    tr.duration = dur;
    core::TransitionCatalog::applyDefaultParameters(tr, *spec);

    // Reuse existing TransitionId if replacing on the exact same cut/edge
    const core::TrackId tid{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == tid) {
            for (const core::Transition& ex : t.transitions) {
                if (ex.fromClipId == tr.fromClipId && ex.toClipId == tr.toClipId) {
                    tr.id = ex.id;
                    tr.alignment = ex.alignment;
                    if (durationSeconds <= 0.0) {
                        tr.duration = ex.duration;
                    }
                    break;
                }
            }
            break;
        }
    }

    const QString qTrId = QString::fromStdString(tr.id.value());
    if (projectController_.executeCommand(std::make_unique<core::SetTransitionCommand>(
            projectController_.activeSequenceId(), tid, std::move(tr)))) {
        selectTransition(qTrId);
        return true;
    }
    return false;
}

bool TimelineController::applyTransitionToSelection(const QString& transitionId,
                                                    double durationSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    const core::TransitionSpec* spec =
        core::TransitionCatalog::findTransition(transitionId.trimmed().toUtf8().toStdString());
    if (seq == nullptr || spec == nullptr) {
        return false;
    }

    // 1. If a transition is currently selected, change its preset type directly
    if (!selectedTransitionId_.isEmpty()) {
        const core::TransitionId selTr{selectedTransitionId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Transition& ex : t.transitions) {
                if (ex.id == selTr) {
                    return applyTransitionOnTrack(QString::fromStdString(t.id.value()),
                                                  QString::fromStdString(ex.fromClipId.value()),
                                                  QString::fromStdString(ex.toClipId.value()),
                                                  transitionId,
                                                  durationSeconds);
                }
            }
        }
    }

    // 2. If a visual clip is selected, prefer an adjacent touching cut; else apply single-clip In/Out
    if (!selectedClipId_.isEmpty()) {
        const core::ClipId selCid{selectedClipId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            if (t.type == core::TrackType::Audio || t.locked) {
                continue;
            }
            for (std::size_t i = 0; i < t.clips.size(); ++i) {
                if (t.clips[i].id != selCid) {
                    continue;
                }
                const core::Clip& cur = t.clips[i];
                const bool touchesRight =
                    (i + 1U < t.clips.size()) &&
                    (cur.timelineRange().end() == t.clips[i + 1U].timelineStart);
                const bool touchesLeft =
                    (i > 0U) && (t.clips[i - 1U].timelineRange().end() == cur.timelineStart);

                const double playSec =
                    playheadProvider_ ? playheadProvider_().toSecondsDouble() : 0.0;
                const double distStart = std::abs(playSec - cur.timelineStart.toSecondsDouble());
                const double distEnd =
                    std::abs(playSec - cur.timelineRange().end().toSecondsDouble());

                if (touchesLeft && touchesRight) {
                    if (distStart < distEnd) {
                        return applyTransitionOnTrack(
                            QString::fromStdString(t.id.value()),
                            QString::fromStdString(t.clips[i - 1U].id.value()),
                            QString::fromStdString(cur.id.value()),
                            transitionId,
                            durationSeconds);
                    }
                    return applyTransitionOnTrack(
                        QString::fromStdString(t.id.value()),
                        QString::fromStdString(cur.id.value()),
                        QString::fromStdString(t.clips[i + 1U].id.value()),
                        transitionId,
                        durationSeconds);
                }
                if (touchesRight) {
                    return applyTransitionOnTrack(
                        QString::fromStdString(t.id.value()),
                        QString::fromStdString(cur.id.value()),
                        QString::fromStdString(t.clips[i + 1U].id.value()),
                        transitionId,
                        durationSeconds);
                }
                if (touchesLeft) {
                    return applyTransitionOnTrack(
                        QString::fromStdString(t.id.value()),
                        QString::fromStdString(t.clips[i - 1U].id.value()),
                        QString::fromStdString(cur.id.value()),
                        transitionId,
                        durationSeconds);
                }

                // Standalone clip (no touching neighbors): Single-clip In or Out based on playhead
                if (distEnd < distStart) {
                    return applyTransitionOnTrack(QString::fromStdString(t.id.value()),
                                                  QString::fromStdString(cur.id.value()),
                                                  QString(),
                                                  transitionId,
                                                  durationSeconds);
                }
                return applyTransitionOnTrack(QString::fromStdString(t.id.value()),
                                              QString(),
                                              QString::fromStdString(cur.id.value()),
                                              transitionId,
                                              durationSeconds);
            }
        }
    }

    return false;
}

bool TimelineController::removeSelectedTransition() {
    if (selectedTransitionId_.isEmpty()) {
        return false;
    }
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const core::TransitionId tid{selectedTransitionId_.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Transition& tr : t.transitions) {
            if (tr.id == tid) {
                if (projectController_.executeCommand(std::make_unique<core::RemoveTransitionCommand>(
                        projectController_.activeSequenceId(), t.id, tid))) {
                    clearSelection();
                    return true;
                }
                return false;
            }
        }
    }
    return false;
}

bool TimelineController::moveClip(const QString& clipId,
                                  const QString& targetTrackId,
                                  double newStartSeconds,
                                  bool altModifier) {
    clearSnapGuide();
    if (clipId.isEmpty() || targetTrackId.isEmpty()) {
        return false;
    }
    core::MoveClipOptions opts;
    opts.moveLinkedClips = !shouldIgnoreLink(altModifier);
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

bool TimelineController::canFreezeAtPlayhead() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || !playheadProvider_) {
        return false;
    }
    const core::RationalTime playhead =
        playheadProvider_().rescaledTo(seq->frameRate, core::RoundingMode::Nearest);

    auto isEligibleFreezeSource = [](const core::Track& t, const core::Clip& c) -> bool {
        if (t.type != core::TrackType::Video || t.locked || !c.enabled) {
            return false;
        }
        return std::holds_alternative<core::MediaClipSource>(c.source) ||
               std::holds_alternative<core::SequenceClipSource>(c.source);
    };

    if (!selectedClipId_.isEmpty()) {
        const core::ClipId selId{selectedClipId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == selId) {
                    if (isEligibleFreezeSource(t, c) && c.timelineRange().contains(playhead)) {
                        return true;
                    }
                    break;
                }
            }
        }
    }

    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (isEligibleFreezeSource(t, c) && c.timelineRange().contains(playhead)) {
                return true;
            }
        }
    }
    return false;
}

bool TimelineController::setClipSpeed(const QString& clipId, double rate, bool coalesce) {
    if (clipId.isEmpty() || !std::isfinite(rate) || rate <= 0.0) {
        return false;
    }
    const core::ClipId cid{clipId.toStdString()};
    core::SetClipSpeedOptions opts;
    opts.affectLinkedClips = true;
    opts.propagateSyncLock = true;
    opts.ripplePolicy = core::RipplePolicy::AutoTrackMode;

    const std::string mergeKey = coalesce ? ("speed:" + cid.value()) : std::string{};
    return projectController_.executeCommand(
        std::make_unique<core::SetClipSpeedCommand>(
            projectController_.activeSequenceId(), cid, rate, opts, mergeKey));
}

bool TimelineController::setClipReverse(const QString& clipId, bool reversed) {
    if (clipId.isEmpty()) {
        return false;
    }
    const core::ClipId cid{clipId.toStdString()};
    core::SetClipReverseOptions opts;
    opts.affectLinkedClips = true;
    return projectController_.executeCommand(std::make_unique<core::SetClipReverseCommand>(
        projectController_.activeSequenceId(), cid, reversed, opts));
}

bool TimelineController::insertFreezeFrameAtPlayhead(double holdSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || !playheadProvider_) {
        return false;
    }
    const core::Rational fps = seq->frameRate;
    const core::RationalTime playhead =
        playheadProvider_().rescaledTo(fps, core::RoundingMode::Nearest);
    const auto holdFrames = std::max<std::int64_t>(
        1, static_cast<std::int64_t>(std::llround(std::clamp(holdSeconds, 0.1, 60.0) * fps.toDouble())));
    const core::RationalTime holdDur{holdFrames, fps};

    auto isEligibleFreezeSource = [](const core::Track& t, const core::Clip& c) -> bool {
        if (t.type != core::TrackType::Video || t.locked || !c.enabled) {
            return false;
        }
        return std::holds_alternative<core::MediaClipSource>(c.source) ||
               std::holds_alternative<core::SequenceClipSource>(c.source);
    };

    core::ClipId targetClipId;
    if (!selectedClipId_.isEmpty()) {
        const core::ClipId selId{selectedClipId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                if (c.id == selId && isEligibleFreezeSource(t, c) &&
                    c.timelineRange().contains(playhead)) {
                    targetClipId = c.id;
                    break;
                }
            }
            if (!targetClipId.empty()) break;
        }
    }

    if (targetClipId.empty()) {
        // Pick topmost unlocked video clip under playhead
        for (auto it = seq->tracks.rbegin(); it != seq->tracks.rend(); ++it) {
            for (const core::Clip& c : it->clips) {
                if (isEligibleFreezeSource(*it, c) && c.timelineRange().contains(playhead)) {
                    targetClipId = c.id;
                    break;
                }
            }
            if (!targetClipId.empty()) break;
        }
    }

    if (targetClipId.empty()) {
        return false;
    }

    const core::ClipId freezeId{"clip_freeze_" + std::to_string(nextClipSeq_.fetch_add(1))};
    core::InsertFreezeFrameOptions opts;
    opts.splitLinkedClips = true;
    opts.propagateSyncLock = true;
    opts.freezeClipId = freezeId;

    if (projectController_.executeCommand(std::make_unique<core::InsertFreezeFrameCommand>(
            projectController_.activeSequenceId(), targetClipId, playhead, holdDur, opts))) {
        selectClip(QString::fromStdString(freezeId.value()));
        return true;
    }
    return false;
}

void TimelineController::setActiveToolMode(int mode) {
    const int clamped = std::clamp(mode, 0, 4);
    const auto next = static_cast<core::TrimToolMode>(clamped);
    if (activeToolMode_ == next) {
        return;
    }
    if (activeGesture_.active) {
        endTrimGesture();
    }
    activeToolMode_ = next;
    Q_EMIT toolModeChanged();
}

QString TimelineController::activeToolName() const {
    switch (activeToolMode_) {
        case core::TrimToolMode::Ripple:
            return QStringLiteral("Ripple");
        case core::TrimToolMode::Roll:
            return QStringLiteral("Roll");
        case core::TrimToolMode::Slip:
            return QStringLiteral("Slip");
        case core::TrimToolMode::Slide:
            return QStringLiteral("Slide");
        case core::TrimToolMode::Select:
        default:
            return QStringLiteral("Select");
    }
}

void TimelineController::setLinkedSelectionEnabled(bool enabled) {
    if (linkedSelectionEnabled_ == enabled) {
        return;
    }
    linkedSelectionEnabled_ = enabled;
    Q_EMIT linkedSelectionChanged();
}

void TimelineController::setTrimMonitorSink(
    std::function<void(const std::optional<core::TrimMonitorState>&)> sink) {
    trimMonitorSink_ = std::move(sink);
}

void TimelineController::publishTrimMonitorFromGesture() {
    if (!trimMonitorSink_) {
        return;
    }
    if (!activeGesture_.active) {
        trimMonitorSink_(std::nullopt);
        return;
    }
    const auto snap = projectController_.snapshotPublisher().acquire();
    if (!snap) {
        trimMonitorSink_(std::nullopt);
        return;
    }

    core::ActiveTrimSession sess;
    sess.toolMode = activeGesture_.mode;
    sess.edge = activeGesture_.edge;
    sess.primaryClipId = activeGesture_.primaryClipId;
    sess.secondaryClipId = activeGesture_.secondaryClipId;
    sess.cumulativeAppliedDelta = activeGesture_.appliedCumulativeDelta;
    sess.latestBounds = activeGesture_.latestBounds;

    const core::TrimMonitorState state = core::computeTrimMonitorState(*snap, sess);
    if (state.active) {
        trimMonitorSink_(state);
    } else {
        trimMonitorSink_(std::nullopt);
    }
}

bool TimelineController::trimClip(const QString& clipId,
                                  bool trimInEdge,
                                  double deltaSeconds,
                                  bool altModifier) {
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
    opts.ignoreLink = shouldIgnoreLink(altModifier);
    opts.trimLinkedClips = !opts.ignoreLink;
    opts.ripplePolicy = (activeToolMode_ == core::TrimToolMode::Ripple)
                            ? core::RipplePolicy::ForceRipple
                            : core::RipplePolicy::AutoTrackMode;

    return projectController_.executeCommand(std::make_unique<core::TrimClipCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.toStdString()},
        trimInEdge ? core::TrimEdge::In : core::TrimEdge::Out,
        core::RationalTime{deltaFrames, seq->frameRate},
        opts));
}

bool TimelineController::rippleTrimClip(const QString& clipId,
                                        bool trimInEdge,
                                        double deltaSeconds,
                                        bool altModifier) {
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

    core::RippleTrimOptions opts;
    opts.ignoreLink = shouldIgnoreLink(altModifier);
    opts.propagateSyncLock = true;
    return projectController_.executeCommand(std::make_unique<core::RippleTrimCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.toStdString()},
        trimInEdge ? core::TrimEdge::In : core::TrimEdge::Out,
        core::RationalTime{deltaFrames, seq->frameRate},
        opts));
}

bool TimelineController::rollTrimCut(const QString& leftClipId,
                                     const QString& rightClipId,
                                     double deltaSeconds,
                                     bool altModifier) {
    clearSnapGuide();
    const core::Sequence* seq = projectController_.activeSequence();
    if (leftClipId.isEmpty() || rightClipId.isEmpty() || seq == nullptr) {
        return false;
    }
    const auto deltaFrames =
        static_cast<std::int64_t>(std::llround(deltaSeconds * seq->frameRate.toDouble()));
    if (deltaFrames == 0) {
        return false;
    }

    core::RollTrimOptions opts;
    opts.ignoreLink = shouldIgnoreLink(altModifier);
    return projectController_.executeCommand(std::make_unique<core::RollTrimCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{leftClipId.toStdString()},
        core::ClipId{rightClipId.toStdString()},
        core::RationalTime{deltaFrames, seq->frameRate},
        opts));
}

bool TimelineController::slipClip(const QString& clipId,
                                  double deltaSeconds,
                                  bool altModifier) {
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

    core::SlipClipOptions opts;
    opts.ignoreLink = shouldIgnoreLink(altModifier);
    return projectController_.executeCommand(std::make_unique<core::SlipClipCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.toStdString()},
        core::RationalTime{deltaFrames, seq->frameRate},
        opts));
}

bool TimelineController::slideClip(const QString& clipId,
                                   double deltaSeconds,
                                   bool altModifier) {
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

    core::SlideClipOptions opts;
    opts.ignoreLink = shouldIgnoreLink(altModifier);
    return projectController_.executeCommand(std::make_unique<core::SlideClipCommand>(
        projectController_.activeSequenceId(),
        core::ClipId{clipId.toStdString()},
        core::RationalTime{deltaFrames, seq->frameRate},
        opts));
}

bool TimelineController::beginTrimGesture(const QString& clipId,
                                          bool isInEdge,
                                          int toolOverride,
                                          bool altModifier) {
    if (activeGesture_.active) {
        endTrimGesture();
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (clipId.isEmpty() || seq == nullptr) {
        return false;
    }

    const core::ClipId cid{clipId.toStdString()};
    const auto locOpt = core::findClipInSequence(*seq, cid);
    if (!locOpt.has_value()) {
        return false;
    }

    const core::Track& track = seq->tracks[locOpt->trackIndex];
    if (track.locked) {
        return false;
    }
    const core::Clip& targetClip = track.clips[locOpt->clipIndex];

    const core::TrimToolMode mode =
        (toolOverride >= 0)
            ? static_cast<core::TrimToolMode>(std::clamp(toolOverride, 0, 4))
            : activeToolMode_;
    const bool ignoreLink = shouldIgnoreLink(altModifier);
    const core::Rational fps = seq->frameRate;
    const core::RationalTime zeroDelta{0, fps};

    ActiveGestureState next;
    next.active = true;
    next.mode = mode;
    next.edge = isInEdge ? core::TrimEdge::In : core::TrimEdge::Out;
    next.ignoreLink = ignoreLink;
    next.appliedCumulativeDelta = zeroDelta;
    next.mergeKey = "trim_drag_" + std::to_string(nextTrimGestureSeq_.fetch_add(1));

    const core::SequenceId seqId = projectController_.activeSequenceId();
    const core::Project& proj = projectController_.project();

    switch (mode) {
        case core::TrimToolMode::Roll: {
            if (isInEdge) {
                if (locOpt->clipIndex == 0) return false;
                const core::Clip& prev = track.clips[locOpt->clipIndex - 1U];
                if (prev.timelineRange().end() != targetClip.timelineStart) return false;
                next.primaryClipId = prev.id;
                next.secondaryClipId = targetClip.id;
                next.initialAnchorTime = targetClip.timelineStart;
            } else {
                if (locOpt->clipIndex + 1U >= track.clips.size()) return false;
                const core::Clip& right = track.clips[locOpt->clipIndex + 1U];
                if (targetClip.timelineRange().end() != right.timelineStart) return false;
                next.primaryClipId = targetClip.id;
                next.secondaryClipId = right.id;
                next.initialAnchorTime = right.timelineStart;
            }
            core::RollTrimOptions opts;
            opts.ignoreLink = ignoreLink;
            const auto bRes = core::computeRollTrimBounds(
                proj, seqId, next.primaryClipId, next.secondaryClipId, zeroDelta, opts);
            if (!bRes) return false;
            next.latestBounds = bRes.value();
            break;
        }

        case core::TrimToolMode::Slip: {
            next.primaryClipId = cid;
            next.initialAnchorTime = targetClip.timelineStart;
            core::SlipClipOptions opts;
            opts.ignoreLink = ignoreLink;
            const auto bRes = core::computeSlipClipBounds(proj, seqId, cid, zeroDelta, opts);
            if (!bRes) return false;
            next.latestBounds = bRes.value();
            break;
        }

        case core::TrimToolMode::Slide: {
            next.primaryClipId = cid;
            next.initialAnchorTime = targetClip.timelineStart;
            core::SlideClipOptions opts;
            opts.ignoreLink = ignoreLink;
            const auto bRes = core::computeSlideClipBounds(proj, seqId, cid, zeroDelta, opts);
            if (!bRes) return false;
            next.latestBounds = bRes.value();
            break;
        }

        case core::TrimToolMode::Ripple:
        case core::TrimToolMode::Select:
        default: {
            next.primaryClipId = cid;
            next.initialAnchorTime =
                isInEdge ? targetClip.timelineStart : targetClip.timelineRange().end();
            core::RippleTrimOptions rOpts;
            rOpts.ignoreLink = ignoreLink;
            rOpts.propagateSyncLock =
                (mode == core::TrimToolMode::Ripple) || track.magnetic;
            const auto bRes =
                core::computeRippleTrimBounds(proj, seqId, cid, next.edge, zeroDelta, rOpts);
            if (!bRes) return false;
            next.latestBounds = bRes.value();
            break;
        }
    }

    selectClip(clipId);
    activeGesture_ = std::move(next);
    Q_EMIT trimGestureChanged();
    publishTrimMonitorFromGesture();
    return true;
}

bool TimelineController::updateTrimGesture(double totalDeltaSeconds) {
    if (!activeGesture_.active) {
        return false;
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        endTrimGesture();
        return false;
    }

    const core::Rational fps = seq->frameRate;
    double effectiveTotalSec = totalDeltaSeconds;

    // Apply timeline snapping to edge/cut movement (`Select`, `Ripple`, `Roll`, `Slide`)
    if (snappingEnabled_ && activeGesture_.mode != core::TrimToolMode::Slip) {
        const double rawAnchorSec =
            activeGesture_.initialAnchorTime.toSecondsDouble() + totalDeltaSeconds;
        if (rawAnchorSec >= 0.0) {
            const double snappedAnchorSec = previewSnapSeconds(
                rawAnchorSec, QString::fromStdString(activeGesture_.primaryClipId.value()), 8.0);
            effectiveTotalSec =
                snappedAnchorSec - activeGesture_.initialAnchorTime.toSecondsDouble();
        }
    }

    const auto desiredFrames =
        static_cast<std::int64_t>(std::llround(effectiveTotalSec * fps.toDouble()));
    const core::RationalTime desiredCumulative{desiredFrames, fps};
    const core::RationalTime stepReq =
        (desiredCumulative - activeGesture_.appliedCumulativeDelta).rescaledTo(fps);

    const core::SequenceId seqId = projectController_.activeSequenceId();
    bool ok = true;

    switch (activeGesture_.mode) {
        case core::TrimToolMode::Ripple: {
            core::RippleTrimOptions opts;
            opts.ignoreLink = activeGesture_.ignoreLink;
            opts.propagateSyncLock = true;
            if (!stepReq.isZero()) {
                core::TrimToolResult stepOut{};
                auto cmd = std::make_unique<core::RippleTrimCommand>(
                    seqId,
                    activeGesture_.primaryClipId,
                    activeGesture_.edge,
                    stepReq,
                    opts,
                    activeGesture_.mergeKey,
                    &stepOut);
                if (projectController_.executeCommand(std::move(cmd))) {
                    activeGesture_.appliedCumulativeDelta =
                        (activeGesture_.appliedCumulativeDelta + stepOut.appliedDelta)
                            .rescaledTo(fps);
                    activeGesture_.latestBounds = stepOut.bounds;
                } else {
                    ok = false;
                }
            } else if (const auto bRes = core::computeRippleTrimBounds(
                           projectController_.project(),
                           seqId,
                           activeGesture_.primaryClipId,
                           activeGesture_.edge,
                           stepReq,
                           opts)) {
                activeGesture_.latestBounds = bRes.value();
            }
            break;
        }

        case core::TrimToolMode::Roll: {
            core::RollTrimOptions opts;
            opts.ignoreLink = activeGesture_.ignoreLink;
            if (!stepReq.isZero()) {
                core::TrimToolResult stepOut{};
                auto cmd = std::make_unique<core::RollTrimCommand>(
                    seqId,
                    activeGesture_.primaryClipId,
                    activeGesture_.secondaryClipId,
                    stepReq,
                    opts,
                    activeGesture_.mergeKey,
                    &stepOut);
                if (projectController_.executeCommand(std::move(cmd))) {
                    activeGesture_.appliedCumulativeDelta =
                        (activeGesture_.appliedCumulativeDelta + stepOut.appliedDelta)
                            .rescaledTo(fps);
                    activeGesture_.latestBounds = stepOut.bounds;
                } else {
                    ok = false;
                }
            } else if (const auto bRes = core::computeRollTrimBounds(
                           projectController_.project(),
                           seqId,
                           activeGesture_.primaryClipId,
                           activeGesture_.secondaryClipId,
                           stepReq,
                           opts)) {
                activeGesture_.latestBounds = bRes.value();
            }
            break;
        }

        case core::TrimToolMode::Slip: {
            core::SlipClipOptions opts;
            opts.ignoreLink = activeGesture_.ignoreLink;
            if (!stepReq.isZero()) {
                core::TrimToolResult stepOut{};
                auto cmd = std::make_unique<core::SlipClipCommand>(
                    seqId,
                    activeGesture_.primaryClipId,
                    stepReq,
                    opts,
                    activeGesture_.mergeKey,
                    &stepOut);
                if (projectController_.executeCommand(std::move(cmd))) {
                    activeGesture_.appliedCumulativeDelta =
                        (activeGesture_.appliedCumulativeDelta + stepOut.appliedDelta)
                            .rescaledTo(fps);
                    activeGesture_.latestBounds = stepOut.bounds;
                } else {
                    ok = false;
                }
            } else if (const auto bRes = core::computeSlipClipBounds(
                           projectController_.project(),
                           seqId,
                           activeGesture_.primaryClipId,
                           stepReq,
                           opts)) {
                activeGesture_.latestBounds = bRes.value();
            }
            break;
        }

        case core::TrimToolMode::Slide: {
            core::SlideClipOptions opts;
            opts.ignoreLink = activeGesture_.ignoreLink;
            if (!stepReq.isZero()) {
                core::TrimToolResult stepOut{};
                auto cmd = std::make_unique<core::SlideClipCommand>(
                    seqId,
                    activeGesture_.primaryClipId,
                    stepReq,
                    opts,
                    activeGesture_.mergeKey,
                    &stepOut);
                if (projectController_.executeCommand(std::move(cmd))) {
                    activeGesture_.appliedCumulativeDelta =
                        (activeGesture_.appliedCumulativeDelta + stepOut.appliedDelta)
                            .rescaledTo(fps);
                    activeGesture_.latestBounds = stepOut.bounds;
                } else {
                    ok = false;
                }
            } else if (const auto bRes = core::computeSlideClipBounds(
                           projectController_.project(),
                           seqId,
                           activeGesture_.primaryClipId,
                           stepReq,
                           opts)) {
                activeGesture_.latestBounds = bRes.value();
            }
            break;
        }

        case core::TrimToolMode::Select:
        default: {
            core::TrimClipOptions opts;
            opts.ignoreLink = activeGesture_.ignoreLink;
            opts.trimLinkedClips = !opts.ignoreLink;
            opts.ripplePolicy = core::RipplePolicy::AutoTrackMode;
            if (!stepReq.isZero()) {
                core::RationalTime appliedStep{0, fps};
                auto cmd = std::make_unique<core::TrimClipCommand>(
                    seqId,
                    activeGesture_.primaryClipId,
                    activeGesture_.edge,
                    stepReq,
                    opts,
                    activeGesture_.mergeKey,
                    &appliedStep);
                if (projectController_.executeCommand(std::move(cmd))) {
                    activeGesture_.appliedCumulativeDelta =
                        (activeGesture_.appliedCumulativeDelta + appliedStep).rescaledTo(fps);
                } else {
                    ok = false;
                }
            }
            core::RippleTrimOptions rProbe;
            rProbe.ignoreLink = activeGesture_.ignoreLink;
            rProbe.propagateSyncLock = false;
            if (const auto bRes = core::computeRippleTrimBounds(
                    projectController_.project(),
                    seqId,
                    activeGesture_.primaryClipId,
                    activeGesture_.edge,
                    stepReq,
                    rProbe)) {
                activeGesture_.latestBounds = bRes.value();
            }
            break;
        }
    }

    publishTrimMonitorFromGesture();
    return ok;
}

void TimelineController::endTrimGesture() {
    if (!activeGesture_.active) {
        return;
    }
    activeGesture_ = ActiveGestureState{};
    clearSnapGuide();
    if (trimMonitorSink_) {
        trimMonitorSink_(std::nullopt);
    }
    Q_EMIT trimGestureChanged();
}

bool TimelineController::deleteSelectedClip(bool ripple) {
    if (!selectedTransitionId_.isEmpty()) {
        return removeSelectedTransition();
    }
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
