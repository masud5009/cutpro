#include "controllers/timeline_controller.h"

#include <cutpro/core/commands/command.h>
#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/commands/trim_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/snap_index.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <string_view>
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
      playheadProvider_(std::move(playheadTimeProvider)),
      layoutFile_(projectController.appDataRoot() / "timeline_layout.json") {
    layoutFile_.load([this](const QJsonObject& saved) {
        if (saved.contains(QStringLiteral("timelinePanelHeight"))) {
            const double val = saved.value(QStringLiteral("timelinePanelHeight")).toDouble(0.0);
            if (std::isfinite(val) && val >= 0.0 && std::abs(val - timelinePanelHeight_) > 0.5) {
                timelinePanelHeight_ = val;
                Q_EMIT timelinePanelHeightChanged();
            }
        }
    });
    connect(&projectController_, &ProjectController::snapshotPublished, this, &TimelineController::targetsChanged);
    connect(&projectController_, &ProjectController::projectReset, this, [this]() {
        targets_.clear();
        continueIds();
        endTrimGesture();
        clearSelection();
        clearSnapGuide();
        if (clipboardBundle_.has_value()) {
            clipboardBundle_.reset();
            Q_EMIT clipboardChanged();
        }
        Q_EMIT timelineMetricsChanged();
        Q_EMIT freezeAvailabilityChanged();
    });
    connect(&projectController_, &ProjectController::activeSequenceChanged, this, [this]() {
        endTrimGesture();
        clearSelection();
        clearSnapGuide();
        Q_EMIT timelineMetricsChanged();
        Q_EMIT freezeAvailabilityChanged();
    });
    connect(&projectController_, &ProjectController::projectMutated, this, [this]() {
        // The trimmed clip can disappear during the drag, for example with the Delete key
        const core::Sequence* seq = projectController_.activeSequence();
        if (activeGesture_.active &&
            (seq == nullptr || !core::findClipInSequence(*seq, activeGesture_.primaryClipId))) {
            endTrimGesture();
        }
        revalidateSelection();
        Q_EMIT selectionChanged();
        Q_EMIT timelineMetricsChanged();
        Q_EMIT freezeAvailabilityChanged();
    });
    connect(this, &TimelineController::selectionChanged, this, &TimelineController::freezeAvailabilityChanged);
}

TimelineController::~TimelineController() {
    shutdown();
}

void TimelineController::shutdown() {
    layoutFile_.finish();
}

void TimelineController::setTimelinePanelHeight(double height) {
    const double sanitized = (std::isfinite(height) && height > 0.0) ? height : 0.0;
    if (std::abs(sanitized - timelinePanelHeight_) <= 0.5) {
        return;
    }
    timelinePanelHeight_ = sanitized;
    layoutFile_.save(QJsonObject{
        {QStringLiteral("version"), 1},
        {QStringLiteral("timelinePanelHeight"), timelinePanelHeight_},
    });
    Q_EMIT timelinePanelHeightChanged();
}

void TimelineController::resetTimelinePanelHeight() {
    timelinePanelHeight_ = 0.0;
    layoutFile_.save(QJsonObject{
        {QStringLiteral("version"), 1},
        {QStringLiteral("timelinePanelHeight"), 0.0},
    });
    Q_EMIT timelinePanelHeightChanged();
}

void TimelineController::setPixelsPerSecond(double pps) {
    // Allow zooming up to 1200 px/s so 60 fps timelines reach 20 px/frame (24 fps: 50 px/frame).
    const double clamped = std::clamp(pps, 10.0, 1200.0);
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

namespace {

[[nodiscard]] QString resolveBuiltInStickerSvgUrl(const std::string& svgName) {
    const QString rel = QStringLiteral("assets/stickers/") +
                        QString::fromStdString(svgName) + QStringLiteral(".svg");
    QStringList roots;
    if (QCoreApplication::instance() != nullptr) {
        const QString appDir = QCoreApplication::applicationDirPath();
        roots << appDir << (appDir + QStringLiteral("/.."))
              << (appDir + QStringLiteral("/../.."));
    }
    roots << QDir::currentPath();
    for (const QString& r : roots) {
        const QString candidate = QDir(r).filePath(rel);
        if (QFileInfo::exists(candidate)) {
            return QUrl::fromLocalFile(candidate).toString();
        }
    }
    return {};
}

} // namespace

QVariantList TimelineController::builtInStickers() const {
    return queryBuiltInStickers(QStringLiteral("All"));
}

QVariantList TimelineController::queryBuiltInStickers(const QString& categoryFilter, const QString& search) const {
    const std::string words = search.toStdString();
    const QString norm = categoryFilter.trimmed().toLower();
    QVariantList list;
    for (const auto& info : render::StickerCache::builtInStickers()) {
        const QString cat = QString::fromStdString(info.category);
        bool matches = true;
        if (!norm.isEmpty() && norm != QStringLiteral("all")) {
            if (norm == QStringLiteral("animated")) {
                matches = info.animated;
            } else {
                matches = (cat.toLower() == norm);
            }
        }
        const std::array<std::string_view, 3> fields{info.displayName, info.category, info.keywords};
        if (!matches || !core::matchesAllWords(words, fields)) {
            continue;
        }
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(info.stickerId));
        m.insert(QStringLiteral("name"), QString::fromStdString(info.displayName));
        m.insert(QStringLiteral("animated"), info.animated);
        m.insert(QStringLiteral("category"), cat);
        m.insert(QStringLiteral("svgUrl"), resolveBuiltInStickerSvgUrl(info.svgName));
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

QStringList TimelineController::stickerCategories() const {
    QStringList list{QStringLiteral("All"), QStringLiteral("Animated")};
    for (const auto& info : render::StickerCache::builtInStickers()) {
        const QString category = QString::fromStdString(info.category);
        if (!list.contains(category)) {
            list.push_back(category);
        }
    }
    return list;
}

QStringList TimelineController::filterCategories() const {
    QStringList list{QStringLiteral("All")};
    for (const auto& spec : core::FilterPresetCatalog::builtInPresets()) {
        const QString category = QString::fromStdString(core::FilterPresetCatalog::categoryName(spec.category));
        if (!list.contains(category)) {
            list.push_back(category);
        }
    }
    return list;
}

QVariantList TimelineController::builtInFilterPresets() const {
    return queryFilterPresets(QStringLiteral("All"));
}

QVariantList TimelineController::queryFilterPresets(const QString& category, const QString& search) const {
    const std::string wanted = category.trimmed().toStdString();
    const std::string words = search.toStdString();
    QVariantList list;
    for (const auto& spec : core::FilterPresetCatalog::builtInPresets()) {
        const std::string name = core::FilterPresetCatalog::categoryName(spec.category);
        const std::array<std::string_view, 2> fields{spec.displayName, name};
        if ((!wanted.empty() && wanted != "All" && wanted != name) || !core::matchesAllWords(words, fields)) {
            continue;
        }
        QVariantMap m;
        m.insert(QStringLiteral("id"), QString::fromStdString(spec.id));
        m.insert(QStringLiteral("name"), QString::fromStdString(spec.displayName));
        m.insert(QStringLiteral("category"), QString::fromStdString(name));
        list.push_back(std::move(m));
    }
    return list;
}

void TimelineController::selectClip(const QString& clipId) {
    QStringList list;
    if (!clipId.isEmpty()) {
        list.push_back(clipId);
    }
    selectClips(list);
}

void TimelineController::selectClips(const QStringList& clipIds) {
    QStringList cleaned;
    for (const QString& id : clipIds) {
        const QString tr = id.trimmed();
        if (!tr.isEmpty() && !cleaned.contains(tr)) {
            cleaned.push_back(tr);
        }
    }
    const QString primary = cleaned.isEmpty() ? QString() : cleaned.last();
    if (selectedClipId_ == primary && selectedClipIds_ == cleaned &&
        selectedTransitionId_.isEmpty()) {
        return;
    }
    selectedClipId_ = primary;
    selectedClipIds_ = std::move(cleaned);
    selectedTransitionId_.clear();
    trackModel_.setSelectedClipIds(selectedClipIds_);
    trackModel_.setSelectedTransitionId(QString());
    Q_EMIT selectionChanged();
}

void TimelineController::toggleClipSelection(const QString& clipId) {
    const QString trimmed = clipId.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    QStringList next = selectedClipIds_;
    if (next.contains(trimmed)) {
        next.removeAll(trimmed);
    } else {
        next.push_back(trimmed);
    }
    selectClips(next);
}

void TimelineController::selectTransition(const QString& transitionId) {
    if (selectedTransitionId_ == transitionId && selectedClipIds_.isEmpty()) {
        return;
    }
    selectedTransitionId_ = transitionId;
    selectedClipId_.clear();
    selectedClipIds_.clear();
    trackModel_.setSelectedClipIds({});
    trackModel_.setSelectedTransitionId(selectedTransitionId_);
    Q_EMIT selectionChanged();
}

void TimelineController::clearSelection() {
    if (selectedClipId_.isEmpty() && selectedClipIds_.isEmpty() &&
        selectedTransitionId_.isEmpty()) {
        return;
    }
    selectedClipId_.clear();
    selectedClipIds_.clear();
    selectedTransitionId_.clear();
    trackModel_.setSelectedClipIds({});
    trackModel_.setSelectedTransitionId(QString());
    Q_EMIT selectionChanged();
}

void TimelineController::revalidateSelection() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        clearSelection();
        return;
    }

    if (!selectedClipIds_.isEmpty()) {
        std::unordered_set<std::string> liveIds;
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                liveIds.insert(c.id.value());
            }
        }
        QStringList kept;
        for (const QString& qid : selectedClipIds_) {
            if (liveIds.contains(qid.toStdString())) {
                kept.push_back(qid);
            }
        }
        if (kept.isEmpty()) {
            clearSelection();
        } else if (kept != selectedClipIds_) {
            selectClips(kept);
        }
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
    const core::RationalTime frameAligned = secondsToSequenceFrames(clampedSec);
    if (!snappingEnabled_) {
        clearSnapGuide();
        return frameAligned.toSecondsDouble();
    }

    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return frameAligned.toSecondsDouble();
    }

    core::SnapBuildOptions opts;
    opts.includeOrigin = true;
    if (playheadProvider_) {
        opts.playheadTime = playheadProvider_();
    }
    std::unordered_set<core::ClipId> edited;
    if (!excludeClipId.isEmpty()) {
        edited.insert(core::ClipId{excludeClipId.toStdString()});
    }
    if (activeGesture_.active) {
        edited.insert(activeGesture_.neighborsAtEdit.begin(), activeGesture_.neighborsAtEdit.end());
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                const auto initial = activeGesture_.initialRanges.find(c.id);
                if (initial == activeGesture_.initialRanges.end() ||
                    initial->second != c.timelineRange()) {
                    edited.insert(c.id);
                }
            }
        }
    }
    opts.excludedClipIds = edited;
    // Also exclude linked sibling clips so a linked A/V pair never snaps against itself
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (edited.contains(c.id) && c.linkGroupId.has_value()) {
                for (const auto& ref : core::findClipsInLinkGroup(*seq, *c.linkGroupId)) {
                    opts.excludedClipIds.insert(ref.clipId);
                }
            }
        }
    }

    for (const core::RationalTime& beat :
         core::sequenceBeatTimes(projectController_.project(), projectController_.activeSequenceId())) {
        opts.customMarkers.push_back(
            {.time = beat, .kind = core::SnapPointKind::Marker, .trackId = {}, .clipId = {}, .label = "Beat"});
    }
    for (const core::TimelineMarker& marker : seq->markers) {
        opts.customMarkers.push_back(
            {.time = marker.time, .kind = core::SnapPointKind::Marker, .trackId = {}, .clipId = {}, .label = marker.name});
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
    return query.toSecondsDouble();
}

void TimelineController::clearSnapGuide() {
    if (activeSnapGuideSec_ >= 0.0) {
        activeSnapGuideSec_ = -1.0;
        Q_EMIT snapGuideChanged();
    }
}

void TimelineController::continueIds() {
    std::uint64_t highest = 0;
    std::uint64_t highestTrack = 0;
    const auto see = [](std::uint64_t& highest, const std::string& id) {
        const std::size_t digits = id.find_last_not_of("0123456789") + 1U; // npos + 1 = 0
        if (digits < id.size() && id.size() - digits < 10U) {
            highest = std::max<std::uint64_t>(highest, std::stoull(id.substr(digits)));
        }
    };
    for (const auto& [_, seq] : projectController_.project().sequences) {
        for (const core::Track& t : seq.tracks) {
            see(highestTrack, t.id.value());
            for (const core::Transition& tr : t.transitions) {
                see(highest, tr.id.value());
            }
            for (const core::Clip& c : t.clips) {
                see(highest, c.id.value());
                if (c.linkGroupId.has_value()) {
                    see(highest, c.linkGroupId->value());
                }
            }
        }
    }
    for (std::atomic<std::uint64_t>* next : {&nextClipSeq_, &nextLinkSeq_, &nextTransitionSeq_}) {
        next->store(std::max(next->load(), highest + 1U));
    }
    nextTrackSeq_.store(std::max(nextTrackSeq_.load(), highestTrack + 1U));
}

// ---- Target tracks ----

core::TrackId TimelineController::targetTrack(core::TrackType type) const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }
    if (const auto it = targets_.find(seq->id); it != targets_.end()) {
        const auto& chosen = type == core::TrackType::Video ? it->second.video : it->second.audio;
        if (chosen.has_value()) {
            const bool exists = std::any_of(seq->tracks.begin(), seq->tracks.end(),
                                            [&](const core::Track& t) { return t.id == *chosen && t.type == type; });
            if (exists || chosen->empty()) {
                return *chosen;
            }
        }
    }
    const core::Track* first = nullptr;
    for (const core::Track& t : seq->tracks) {
        if (t.type == type) {
            if (!t.locked) {
                return t.id;
            }
            first = first == nullptr ? &t : first;
        }
    }
    return first != nullptr ? first->id : core::TrackId{};
}

QString TimelineController::targetVideoTrackId() const {
    return QString::fromStdString(targetTrack(core::TrackType::Video).value());
}

QString TimelineController::targetAudioTrackId() const {
    return QString::fromStdString(targetTrack(core::TrackType::Audio).value());
}

void TimelineController::toggleTrackTarget(const QString& trackId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return;
    }
    const core::TrackId id{trackId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id == id && (t.type == core::TrackType::Video || t.type == core::TrackType::Audio)) {
            const bool wasTarget = targetTrack(t.type) == id;
            Targets& targets = targets_[seq->id];
            (t.type == core::TrackType::Video ? targets.video : targets.audio) = wasTarget ? core::TrackId{} : id;
            Q_EMIT targetsChanged();
            return;
        }
    }
}

std::optional<core::RationalTime> TimelineController::placeSourceAt(const core::AssetId& assetId,
                                                                   core::SourceEditMode mode,
                                                                   const core::RationalTime& at) {
    const core::Project& project = projectController_.project();
    const auto assetIt = project.assets.find(assetId);
    const core::Sequence* seq = projectController_.activeSequence();
    if (assetIt == project.assets.end() || seq == nullptr) {
        return std::nullopt;
    }
    const core::MediaAsset& asset = assetIt->second;
    const bool hasPicture = asset.video.has_value() || asset.kind == core::MediaKind::Image;
    const core::TrackId pictureTrack = hasPicture ? targetTrack(core::TrackType::Video) : core::TrackId{};
    const core::TrackId soundTrack = asset.audio.has_value() ? targetTrack(core::TrackType::Audio) : core::TrackId{};
    if (pictureTrack.empty() && soundTrack.empty()) {
        projectController_.setStatusMessage(QStringLiteral("Choose a target track first, with the button at its name"));
        return std::nullopt;
    }

    const core::Rational fps = seq->frameRate;
    const core::TimeRange part = core::markedRange(asset);
    core::Clip clip;
    clip.name = asset.name;
    clip.source = core::MediaClipSource{assetId};
    clip.timelineStart = at.rescaledTo(fps, core::RoundingMode::Nearest);
    clip.sourceIn = part.start();
    clip.duration = part.duration().rescaledTo(fps, core::RoundingMode::Nearest);
    if (part.start() + clip.duration > core::sourceLength(asset)) {
        clip.duration = part.duration().rescaledTo(fps, core::RoundingMode::Floor); // The file ends within the last frame
    }
    if (clip.duration.value() < 1) {
        clip.duration = core::RationalTime{1, fps};
    }
    if (!pictureTrack.empty() && !soundTrack.empty()) {
        clip.linkGroupId = core::LinkGroupId{"link_" + std::to_string(nextLinkSeq_.fetch_add(1))};
    }

    const auto taken = [&](const core::ClipId& id) {
        return std::any_of(seq->tracks.begin(), seq->tracks.end(), [&](const core::Track& t) {
            return std::any_of(t.clips.begin(), t.clips.end(), [&](const core::Clip& c) { return c.id == id; });
        });
    };
    std::vector<core::SourcePlacement> placements;
    const auto place = [&](const core::TrackId& track, const char* prefix) {
        if (!track.empty()) {
            do {
                clip.id = core::ClipId{prefix + std::to_string(nextClipSeq_.fetch_add(1))};
            } while (taken(clip.id));
            placements.push_back({track, clip});
        }
    };
    place(pictureTrack, "clip_v_");
    place(soundTrack, "clip_a_");
    const QString placed = QString::fromStdString(placements.front().clip.id.value());

    const core::RationalTime end = clip.timelineStart + clip.duration;
    if (!projectController_.executeCommand(
            std::make_unique<core::PlaceSourceCommand>(seq->id, mode, std::move(placements)))) {
        return std::nullopt;
    }
    selectClip(placed);
    return end;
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
        const core::TrackId target = targetTrack(desiredType);
        core::TrackId first;
        for (const core::Track& t : seq->tracks) {
            if (t.type == desiredType && !t.locked) {
                if (t.id == target) {
                    return t.id;
                }
                first = first.empty() ? t.id : first;
            }
        }
        return first;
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

bool TimelineController::addTextPresetClip(const core::TextPreset& preset, double atSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const double startSec =
        atSeconds >= 0.0
            ? atSeconds
            : (playheadProvider_ ? std::max(0.0, playheadProvider_().toSecondsDouble()) : 0.0);
    const core::Vec2 size = render::sharedTextRasterizer().measureNormalizedSize(
        preset.source, seq->width, seq->height);
    return placeOverlayClipAbovePrimary(
        core::makeClipFromTextPreset(
            preset,
            core::ClipId{"clip_txt_" + std::to_string(nextClipSeq_.fetch_add(1))},
            secondsToSequenceFrames(startSec),
            seq->frameRate,
            size.x),
        "Add " + preset.name);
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

    return commitTransitionOnTarget({trackId, fromClipId, toClipId}, std::move(tr));
}

std::optional<TimelineController::TransitionTarget> TimelineController::resolveTransitionTarget()
    const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return std::nullopt;
    }
    const auto makeTarget = [](const core::Track& t, const core::ClipId& from, const core::ClipId& to) {
        return TransitionTarget{QString::fromStdString(t.id.value()),
                                QString::fromStdString(from.value()),
                                QString::fromStdString(to.value())};
    };

    // 1. A selected transition is replaced in place
    if (!selectedTransitionId_.isEmpty()) {
        const core::TransitionId selTr{selectedTransitionId_.toStdString()};
        for (const core::Track& t : seq->tracks) {
            for (const core::Transition& ex : t.transitions) {
                if (ex.id == selTr) {
                    return makeTarget(t, ex.fromClipId, ex.toClipId);
                }
            }
        }
    }

    // 2. If a visual clip is selected, prefer an adjacent touching cut; else single-clip In/Out
    if (selectedClipId_.isEmpty()) {
        return std::nullopt;
    }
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

            const double playSec = playheadProvider_ ? playheadProvider_().toSecondsDouble() : 0.0;
            const double distStart = std::abs(playSec - cur.timelineStart.toSecondsDouble());
            const double distEnd = std::abs(playSec - cur.timelineRange().end().toSecondsDouble());

            if (touchesLeft && (!touchesRight || distStart < distEnd)) {
                return makeTarget(t, t.clips[i - 1U].id, cur.id);
            }
            if (touchesRight) {
                return makeTarget(t, cur.id, t.clips[i + 1U].id);
            }
            // Standalone clip: Out when the playhead is nearer its end, else In
            return (distEnd < distStart) ? makeTarget(t, cur.id, core::ClipId{})
                                         : makeTarget(t, core::ClipId{}, cur.id);
        }
    }
    return std::nullopt;
}

bool TimelineController::applyTransitionToSelection(const QString& transitionId,
                                                    double durationSeconds) {
    const auto target = resolveTransitionTarget();
    return target.has_value() && applyTransitionOnTrack(target->trackId,
                                                        target->fromClipId,
                                                        target->toClipId,
                                                        transitionId,
                                                        durationSeconds);
}

bool TimelineController::commitTransitionOnTarget(const TransitionTarget& target,
                                                  core::Transition tr) {
    const QString qTrId = QString::fromStdString(tr.id.value());
    if (projectController_.executeCommand(std::make_unique<core::SetTransitionCommand>(
            projectController_.activeSequenceId(),
            core::TrackId{target.trackId.toStdString()},
            std::move(tr)))) {
        selectTransition(qTrId);
        return true;
    }
    return false;
}

bool TimelineController::applyTransitionPresetToSelection(
    const core::CustomTransitionPreset& preset) {
    const core::Sequence* seq = projectController_.activeSequence();
    const auto target = resolveTransitionTarget();
    if (seq == nullptr || !target.has_value()) {
        return false;
    }
    core::Transition tr;
    tr.id = core::TransitionId{"tr_" + std::to_string(nextTransitionSeq_.fetch_add(1))};
    tr.fromClipId = core::ClipId{target->fromClipId.toStdString()};
    tr.toClipId = core::ClipId{target->toClipId.toStdString()};
    for (const core::Track& t : seq->tracks) {
        if (t.id.value() == target->trackId.toStdString()) {
            for (const core::Transition& ex : t.transitions) {
                if (ex.fromClipId == tr.fromClipId && ex.toClipId == tr.toClipId) {
                    tr.id = ex.id;
                }
            }
        }
    }
    if (!core::applyPresetToTransition(preset, tr, seq->frameRate)) {
        return false;
    }
    return commitTransitionOnTarget(*target, std::move(tr));
}

const core::Transition* TimelineController::selectedTransition() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || selectedTransitionId_.isEmpty()) {
        return nullptr;
    }
    const core::TransitionId id{selectedTransitionId_.toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Transition& tr : t.transitions) {
            if (tr.id == id) {
                return &tr;
            }
        }
    }
    return nullptr;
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

    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            next.initialRanges.emplace(c.id, c.timelineRange());
        }
    }
    if (mode != core::TrimToolMode::Select) {
        for (const core::Clip& c : track.clips) {
            if (c.timelineStart == next.initialAnchorTime ||
                c.timelineRange().end() == next.initialAnchorTime) {
                next.neighborsAtEdit.insert(c.id);
            }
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

QString TimelineController::insertAdjustmentLayer(double atSeconds, double durationSeconds) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return {};
    }
    const core::Rational fps = seq->frameRate;
    const core::RationalTime startPos =
        (atSeconds >= 0.0)
            ? secondsToSequenceFrames(atSeconds)
            : (playheadProvider_ ? playheadProvider_().rescaledTo(fps)
                                 : core::RationalTime{0, fps});
    const auto durFrames = std::max<std::int64_t>(
        1,
        static_cast<std::int64_t>(std::llround(std::max(0.1, durationSeconds) * fps.toDouble())));
    const core::RationalTime dur{durFrames, fps};

    core::ClipId createdId;
    core::InsertAdjustmentLayerOptions opts;
    opts.clipName = "Adjustment Layer";
    if (!projectController_.executeCommand(std::make_unique<core::InsertAdjustmentLayerCommand>(
            projectController_.activeSequenceId(), startPos, dur, opts, &createdId))) {
        return {};
    }

    const QString qId = QString::fromStdString(createdId.value());
    selectClip(qId);
    projectController_.setStatusMessage(QStringLiteral("Inserted Adjustment Layer"));
    return qId;
}

QString TimelineController::nestSelectedClips(const QString& name) {
    return nestClips(selectedClipIds_, name);
}

QString TimelineController::nestClips(const QStringList& clipIds, const QString& name) {
    std::vector<core::ClipId> targetIds;
    targetIds.reserve(static_cast<std::size_t>(clipIds.size()));
    for (const QString& qid : clipIds) {
        const std::string s = qid.trimmed().toStdString();
        if (!s.empty()) {
            targetIds.emplace_back(s);
        }
    }
    if (targetIds.empty()) {
        return {};
    }

    core::NestClipsOptions opts;
    opts.includeLinkedClips = linkedSelectionEnabled_;
    const std::string trimmedName = name.trimmed().toStdString();
    opts.nestedSequenceName =
        trimmedName.empty()
            ? ("Nested Sequence " + std::to_string(nextNestSeq_.fetch_add(1)))
            : trimmedName;

    core::SequenceId createdSeqId;
    core::ClipId createdClipId;
    if (!projectController_.executeCommand(std::make_unique<core::NestClipsIntoSequenceCommand>(
            projectController_.activeSequenceId(),
            std::move(targetIds),
            opts,
            &createdSeqId,
            &createdClipId))) {
        return {};
    }

    const QString qSeqId = QString::fromStdString(createdSeqId.value());
    const QString qClipId = QString::fromStdString(createdClipId.value());
    (void)projectController_.openSequenceTab(qSeqId, /*makeActive=*/false);
    if (!qClipId.isEmpty()) {
        selectClip(qClipId);
    }
    projectController_.setStatusMessage(
        QStringLiteral("Nested selection into ") +
        QString::fromStdString(opts.nestedSequenceName));
    return qSeqId;
}

bool TimelineController::openNestedClipSequence(const QString& clipId) {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || clipId.trimmed().isEmpty()) {
        return false;
    }
    const core::ClipId target{clipId.trimmed().toStdString()};
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == target) {
                if (const auto* seqSrc = std::get_if<core::SequenceClipSource>(&c.source)) {
                    return projectController_.openSequenceTab(
                        QString::fromStdString(seqSrc->sequenceId.value()),
                        /*makeActive=*/true);
                }
                return false;
            }
        }
    }
    return false;
}

bool TimelineController::canGroupSelection() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || selectedClipIds_.size() < 2) {
        return false;
    }

    std::unordered_set<core::ClipId> expanded;
    std::optional<core::LinkGroupId> commonGroup;
    bool allSameExistingGroup = true;

    for (const QString& qid : selectedClipIds_) {
        const core::ClipId cid{qid.trimmed().toStdString()};
        const auto resolved = core::resolveTargetClips(*seq, cid, /*includeLinked=*/true);
        if (!resolved.hasValue()) {
            return false;
        }
        for (const core::ClipLocation& loc : resolved.value()) {
            if (seq->tracks[loc.trackIndex].locked) {
                return false;
            }
            expanded.insert(loc.clipId);
            const auto& grp = seq->tracks[loc.trackIndex].clips[loc.clipIndex].linkGroupId;
            if (!grp.has_value()) {
                allSameExistingGroup = false;
            } else if (!commonGroup.has_value()) {
                commonGroup = *grp;
            } else if (*commonGroup != *grp) {
                allSameExistingGroup = false;
            }
        }
    }

    return expanded.size() >= 2 && !allSameExistingGroup;
}

bool TimelineController::canUngroupSelection() const {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr || selectedClipIds_.isEmpty()) {
        return false;
    }

    for (const QString& qid : selectedClipIds_) {
        const core::ClipId cid{qid.trimmed().toStdString()};
        const auto loc = core::findClipInSequence(*seq, cid);
        if (!loc.has_value()) {
            continue;
        }
        if (seq->tracks[loc->trackIndex].locked) {
            return false;
        }
        if (seq->tracks[loc->trackIndex].clips[loc->clipIndex].linkGroupId.has_value()) {
            return true;
        }
    }
    return false;
}

bool TimelineController::copySelectedClips() {
    if (selectedClipIds_.isEmpty()) {
        return false;
    }
    std::vector<core::ClipId> ids;
    ids.reserve(static_cast<std::size_t>(selectedClipIds_.size()));
    for (const QString& qid : selectedClipIds_) {
        const std::string s = qid.trimmed().toStdString();
        if (!s.empty()) {
            ids.emplace_back(s);
        }
    }
    const auto bundleRes = core::copyClipsToClipboard(
        projectController_.project(),
        projectController_.activeSequenceId(),
        ids,
        linkedSelectionEnabled_);
    if (!bundleRes.hasValue()) {
        projectController_.setStatusMessage(
            QStringLiteral("Copy failed: ") + QString::fromStdString(bundleRes.error().message));
        return false;
    }

    clipboardBundle_ = bundleRes.value();
    Q_EMIT clipboardChanged();
    projectController_.setStatusMessage(
        QStringLiteral("Copied %1 clip(s) to clipboard")
            .arg(static_cast<int>(clipboardBundle_->entries.size())));
    return true;
}

bool TimelineController::pasteClipsAtPlayhead() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (seq == nullptr) {
        return false;
    }
    const double sec = playheadProvider_ ? playheadProvider_().toSecondsDouble() : 0.0;
    return pasteClipsAtSeconds(std::max(0.0, sec));
}

bool TimelineController::pasteClipsAtSeconds(double timelineSeconds) {
    if (!clipboardBundle_.has_value() || clipboardBundle_->empty()) {
        projectController_.setStatusMessage(QStringLiteral("Clipboard is empty"));
        return false;
    }
    const core::RationalTime pasteStart = secondsToSequenceFrames(std::max(0.0, timelineSeconds));
    std::vector<core::ClipId> pastedIds;
    core::PasteClipsOptions opts;
    opts.createNewTracksIfOccupied = true;

    if (!projectController_.executeCommand(std::make_unique<core::PasteClipsCommand>(
            projectController_.activeSequenceId(),
            *clipboardBundle_,
            pasteStart,
            opts,
            &pastedIds))) {
        return false;
    }

    QStringList qIds;
    for (const core::ClipId& cid : pastedIds) {
        qIds.push_back(QString::fromStdString(cid.value()));
    }
    if (!qIds.isEmpty()) {
        selectClips(qIds);
    }
    projectController_.setStatusMessage(
        QStringLiteral("Pasted %1 clip(s)").arg(static_cast<int>(pastedIds.size())));
    return true;
}

bool TimelineController::duplicateSelectedClips() {
    if (selectedClipIds_.isEmpty()) {
        return false;
    }
    std::vector<core::ClipId> ids;
    ids.reserve(static_cast<std::size_t>(selectedClipIds_.size()));
    for (const QString& qid : selectedClipIds_) {
        const std::string s = qid.trimmed().toStdString();
        if (!s.empty()) {
            ids.emplace_back(s);
        }
    }

    std::vector<core::ClipId> duplicatedIds;
    if (!projectController_.executeCommand(std::make_unique<core::DuplicateClipsCommand>(
            projectController_.activeSequenceId(),
            std::move(ids),
            linkedSelectionEnabled_,
            &duplicatedIds))) {
        return false;
    }

    QStringList qIds;
    for (const core::ClipId& cid : duplicatedIds) {
        qIds.push_back(QString::fromStdString(cid.value()));
    }
    if (!qIds.isEmpty()) {
        selectClips(qIds);
    }
    projectController_.setStatusMessage(
        QStringLiteral("Duplicated %1 clip(s)").arg(static_cast<int>(duplicatedIds.size())));
    return true;
}

bool TimelineController::groupSelectedClips() {
    if (selectedClipIds_.size() < 2) {
        return false;
    }
    std::vector<core::ClipId> ids;
    ids.reserve(static_cast<std::size_t>(selectedClipIds_.size()));
    for (const QString& qid : selectedClipIds_) {
        const std::string s = qid.trimmed().toStdString();
        if (!s.empty()) {
            ids.emplace_back(s);
        }
    }

    core::LinkGroupId newGrpId;
    if (!projectController_.executeCommand(std::make_unique<core::GroupClipsCommand>(
            projectController_.activeSequenceId(),
            std::move(ids),
            /*expandExistingLinks=*/true,
            &newGrpId))) {
        return false;
    }

    Q_EMIT selectionChanged();
    projectController_.setStatusMessage(QStringLiteral("Grouped selected clips"));
    return true;
}

bool TimelineController::ungroupSelectedClips() {
    if (selectedClipIds_.isEmpty()) {
        return false;
    }
    std::vector<core::ClipId> ids;
    ids.reserve(static_cast<std::size_t>(selectedClipIds_.size()));
    for (const QString& qid : selectedClipIds_) {
        const std::string s = qid.trimmed().toStdString();
        if (!s.empty()) {
            ids.emplace_back(s);
        }
    }

    if (!projectController_.executeCommand(std::make_unique<core::UngroupClipsCommand>(
            projectController_.activeSequenceId(),
            std::move(ids),
            /*ungroupEntireGroup=*/true))) {
        return false;
    }

    Q_EMIT selectionChanged();
    projectController_.setStatusMessage(QStringLiteral("Ungrouped clips"));
    return true;
}

} // namespace cutpro::app
