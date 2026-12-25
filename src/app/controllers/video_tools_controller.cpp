#include "controllers/video_tools_controller.h"

#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/clip_placement.h>
#include <cutpro/core/timeline/audio_ops.h>

#include <QColor>
#include <QMetaObject>
#include <QPointF>
#include <QPointer>
#include <QVariantMap>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace cutpro::app {

namespace {

constexpr float kSmallestBox = 0.03f;

[[nodiscard]] bool sameTiming(const core::Clip& a, const core::Clip& b) {
    return a.source == b.source && a.timelineStart == b.timelineStart && a.duration == b.duration &&
           a.sourceIn == b.sourceIn && a.timeRemap == b.timeRemap;
}

[[nodiscard]] core::RectF boundsOf(const std::array<core::Vec2, 4>& corners) {
    const auto [left, right] = std::minmax({corners[0].x, corners[1].x, corners[2].x, corners[3].x});
    const auto [top, bottom] = std::minmax({corners[0].y, corners[1].y, corners[2].y, corners[3].y});
    return {left, top, right - left, bottom - top};
}

template <typename Map>
[[nodiscard]] core::RectF mapped(const core::RectF& r, Map map) {
    return boundsOf({map(core::Vec2{r.x, r.y}), map(core::Vec2{r.x + r.width, r.y}),
                     map(core::Vec2{r.x + r.width, r.y + r.height}), map(core::Vec2{r.x, r.y + r.height})});
}

[[nodiscard]] core::RectF insidePicture(core::RectF r) {
    const float right = std::clamp(r.x + r.width, 0.0f, 1.0f);
    const float bottom = std::clamp(r.y + r.height, 0.0f, 1.0f);
    r.x = std::clamp(r.x, 0.0f, 1.0f);
    r.y = std::clamp(r.y, 0.0f, 1.0f);
    r.width = right - r.x;
    r.height = bottom - r.y;
    return r;
}

[[nodiscard]] core::Vec2 centerOf(const core::RectF& r) {
    return {r.x + r.width * 0.5f, r.y + r.height * 0.5f};
}

[[nodiscard]] QString messageOf(const core::Error& e) {
    return e.code == core::ErrorCode::Cancelled ? QStringLiteral("Stopped") : QString::fromStdString(e.message);
}

struct TrackedObject {
    std::vector<core::SimilarityDelta2D> samples; // Sorted by time
    std::size_t seen = 0;
};

// Tracks what is in `box` (stored picture) from `start` to both ends of `span`, in clip time.
[[nodiscard]] core::Result<TrackedObject> trackBothWays(ai::MotionTrackWorker& tracker,
                                                        ai::MotionTrackJobRequest request,
                                                        const core::TimeRange& span,
                                                        const std::function<void(double, bool)>& progress,
                                                        std::stop_token stop) {
    const core::RationalTime start = request.startClipLocalTime;
    const auto framesIn = [&](const core::RationalTime& length) {
        return static_cast<std::size_t>(std::max(0.0, std::ceil(length.toSecondsDouble() * request.sequenceFrameRate.toDouble() - 0.01)));
    };
    const std::size_t ahead = framesIn(span.end() - start);
    const std::size_t behind = framesIn(start - span.start());
    const double all = static_cast<double>(std::max<std::size_t>(1U, ahead + behind));

    TrackedObject out;
    for (const bool forward : {false, true}) {
        const std::size_t frames = forward ? ahead : behind;
        if (frames == 0U) {
            continue;
        }
        request.direction = forward ? ai::TrackDirection::Forward : ai::TrackDirection::Backward;
        request.maxFrames = frames;
        const double before = forward ? static_cast<double>(behind) / all : 0.0;
        auto part = tracker.run(
            request,
            [&](const ai::MotionTrackProgress& p) {
                progress(before + p.progress01 * static_cast<double>(frames) / all, p.pausedForPlayback);
            },
            stop);
        if (!part) {
            return core::Err(part.error().code, part.error().message);
        }
        for (core::SimilarityDelta2D& s : part->samples) {
            const bool known = std::any_of(out.samples.begin(), out.samples.end(),
                                           [&](const auto& o) { return o.clipLocalTime == s.clipLocalTime; });
            // Both parts hold the frame they start from
            if (!known || s.clipLocalTime != start) {
                out.seen += s.occluded ? 0U : 1U;
                out.samples.push_back(s);
            }
        }
    }
    std::sort(out.samples.begin(), out.samples.end(),
              [](const auto& a, const auto& b) { return a.clipLocalTime < b.clipLocalTime; });
    if (out.seen < 2U) {
        return core::Err(core::ErrorCode::NotFound, "The object could not be tracked. Mark something with clear edges.");
    }
    return out;
}

[[nodiscard]] QString seenText(const TrackedObject& track) {
    const double share = static_cast<double>(track.seen) / static_cast<double>(std::max<std::size_t>(1U, track.samples.size()));
    return share > 0.97 ? QString() : QStringLiteral(" It was out of sight for %1% of the time.").arg(std::max(1, static_cast<int>(std::lround((1.0 - share) * 100.0))));
}

} // namespace

VideoToolsController::VideoToolsController(ProjectController& projectController,
                                           MediaBinModel& mediaBinModel,
                                           PlaybackController& playbackController,
                                           TimelineController& timelineController,
                                           QObject* parent)
    : QObject(parent),
      projectController_(projectController),
      playbackController_(playbackController),
      timelineController_(timelineController),
      sourceResolver_(mediaBinModel.proxyDiskCache()),
      makeFaceFinder_([] { return ai::makeSystemFaceFinder(); }),
      objectRemovalCache_(std::make_shared<ai::ObjectRemovalCache>(
          projectController.appDataRoot() / "cache" / "object_removal",
          32ULL * 1024ULL * 1024ULL,
          384ULL * 1024ULL * 1024ULL)),
      objectRemover_(modelManager_, objectRemovalCache_) {
    cacheProbePool_.setMaxThreadCount(1);
    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this](bool playing) {
        analyzer_.setPlaybackActive(playing);
        tracker_.setPlaybackActive(playing);
        objectRemover_.setPlaybackActive(playing);
        faceAnalyzer_.setPlaybackActive(playing);
    });
    connect(&playbackController_, &PlaybackController::playheadChanged, this, [this] {
        if (marking_ != 0 && markedVideo().clip == nullptr) {
            setMarking(0);
        } else if (marking_ == 3) {
            syncObjectMarkOverlay();
        }
        if (showFollow() || isVideo()) {
            Q_EMIT stateChanged();
        }
    });
    connect(&timelineController_, &TimelineController::selectionChanged, this, &VideoToolsController::refresh);
    connect(&projectController_, &ProjectController::projectMutated, this, &VideoToolsController::refresh);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        discardResult_ = busy();
        cancel();
        lastFollow_.reset();
        faces_.reset();
        liveObjectStroke_.reset();
        cachedObjectStatus_ = {};
        setStatus({}, {}, false);
        refresh();
    });
    scheduleObjectCacheCheck();
}

VideoToolsController::~VideoToolsController() {
    shutdown();
}

void VideoToolsController::shutdown() {
    if (shutDown_) {
        return;
    }
    shutDown_ = true;
    if (worker_.joinable()) {
        worker_.request_stop();
        worker_.join();
    }
    cacheProbePool_.clear();
    cacheProbePool_.waitForDone();
}

void VideoToolsController::waitForCacheChecksForTesting() {
    cacheProbePool_.waitForDone();
}

void VideoToolsController::refresh() {
    const At at = selected();
    const core::ClipId id = at.clip != nullptr ? at.clip->id : core::ClipId{};
    if (id != shownClipId_) {
        shownClipId_ = id;
        setMarking(0);
        if (!busy()) {
            setStatus({}, {}, false);
        }
        if (at.clip != nullptr && !at.clip->reframe.samples.empty()) {
            cameraTarget_ = static_cast<int>(at.clip->reframe.target);
        }
        if (at.clip != nullptr && at.clip->follow.has_value()) {
            followOptions_.size = at.clip->follow->size;
            followOptions_.rotation = at.clip->follow->rotation;
        }
    } else if (marking_ != 0 && markedVideo().clip == nullptr) {
        setMarking(0);
    } else if (marking_ == 3) {
        syncObjectMarkOverlay();
    }
    scheduleObjectCacheCheck();
    Q_EMIT stateChanged();
}

// ---- Finding clips ------------------------------------------------------------------------------

VideoToolsController::At VideoToolsController::find(const core::SequenceId& sequenceId, const core::ClipId& clipId) const {
    const core::Project& project = projectController_.project();
    const auto seq = project.sequences.find(sequenceId);
    if (seq == project.sequences.end() || clipId.empty()) {
        return {};
    }
    for (const core::Track& t : seq->second.tracks) {
        for (const core::Clip& c : t.clips) {
            if (c.id == clipId) {
                At at{&seq->second, &t, &c, nullptr};
                if (const auto* media = std::get_if<core::MediaClipSource>(&c.source)) {
                    const auto asset = project.assets.find(media->assetId);
                    at.asset = asset != project.assets.end() ? &asset->second : nullptr;
                }
                return at;
            }
        }
    }
    return {};
}

VideoToolsController::At VideoToolsController::selected() const {
    return find(projectController_.activeSequenceId(), core::ClipId{timelineController_.selectedClipId().toStdString()});
}

bool VideoToolsController::isVideoClip(const At& at) const {
    return at.clip != nullptr && at.track->type != core::TrackType::Audio && at.asset != nullptr &&
           at.asset->video.has_value() &&
           (at.asset->kind == core::MediaKind::Video || at.asset->kind == core::MediaKind::VideoAudio) &&
           !at.asset->filePath.empty();
}

VideoToolsController::At VideoToolsController::selectedVideo() const {
    const At at = selected();
    return isVideoClip(at) ? at : At{};
}

VideoToolsController::At VideoToolsController::videoUnder(const At& overlay) const {
    if (overlay.clip == nullptr) {
        return {};
    }
    const core::RationalTime now = playbackController_.currentTime();
    At below;
    for (const core::Track& t : overlay.sequence->tracks) {
        if (&t == overlay.track) {
            break; // Tracks are listed from the bottom to the top
        }
        if (t.type == core::TrackType::Audio || !t.visible) {
            continue;
        }
        for (const core::Clip& c : t.clips) {
            if (c.enabled && c.timelineRange().contains(now)) {
                const At at = find(overlay.sequence->id, c.id);
                if (isVideoClip(at)) {
                    below = at;
                }
            }
        }
    }
    return below;
}

VideoToolsController::At VideoToolsController::markedVideo() const {
    if (marking_ == 1) {
        const At overlay = selected();
        return overlay.clip != nullptr && playheadIn(*overlay.clip).has_value() ? videoUnder(overlay) : At{};
    }
    const At video = selectedVideo();
    return (marking_ == 2 || marking_ == 3) && video.clip != nullptr && playheadIn(*video.clip).has_value() ? video : At{};
}

std::optional<core::RationalTime> VideoToolsController::playheadIn(const core::Clip& clip) const {
    const core::RationalTime now = playbackController_.currentTime();
    return clip.timelineRange().contains(now) ? std::optional(now - clip.timelineStart) : std::nullopt;
}

std::optional<VideoToolsController::Shot> VideoToolsController::shotOf(const At& video) const {
    if (!isVideoClip(video)) {
        return std::nullopt;
    }
    Shot shot;
    shot.sequenceId = video.sequence->id;
    shot.clip = *video.clip;
    shot.video = *video.asset->video;
    shot.frameRate = video.sequence->frameRate;
    shot.canvas = {static_cast<float>(video.sequence->width), static_cast<float>(video.sequence->height)};
    shot.fitMode = video.sequence->defaultScalingMode;
    shot.file = sourceResolver_.resolve(*video.asset, media::ResolveMode::Preview, playbackController_.proxiesEnabled()).path;
    shot.original = video.asset->filePath;
    return shot;
}

// ---- Marking an object --------------------------------------------------------------------------

void VideoToolsController::setMarking(int mode) {
    if (marking_ != mode) {
        marking_ = mode;
        faces_.reset();
        liveObjectStroke_.reset();
        playbackController_.setBypassObjectRemoval(mode == 3);
        if (mode == 3) {
            syncObjectMarkOverlay();
        }
        Q_EMIT markingChanged();
        Q_EMIT objectStrokesChanged();
    }
}

void VideoToolsController::setMarkBox(const QRectF& box) {
    QRectF b = box.normalized();
    b.setWidth(std::clamp<double>(b.width(), kSmallestBox, 1.0));
    b.setHeight(std::clamp<double>(b.height(), kSmallestBox, 1.0));
    b.moveLeft(std::clamp(b.left(), 0.0, 1.0 - b.width()));
    b.moveTop(std::clamp(b.top(), 0.0, 1.0 - b.height()));
    if (b != markBox_) {
        markBox_ = b;
        Q_EMIT markingChanged();
    }
}

bool VideoToolsController::markForFollow() {
    if (busy() || !canFollow()) {
        return false;
    }
    playbackController_.pause();
    setStatus({}, {}, false);
    setMarking(1);
    return true;
}

bool VideoToolsController::markForCamera() {
    if (busy() || !canEditVideo()) {
        return false;
    }
    const At video = selectedVideo();
    if (!playheadIn(*video.clip).has_value()) {
        setStatus(QStringLiteral("camera"), QStringLiteral("Move the playhead onto the clip first"), true);
        return false;
    }
    playbackController_.pause();
    setStatus({}, {}, false);
    setMarking(2);
    return true;
}

void VideoToolsController::cancelMarking() {
    setMarking(0);
}

bool VideoToolsController::startMarked() {
    if (busy()) {
        return false;
    }
    if (marking_ == 3) {
        return startObjectRemoval();
    }
    return marking_ == 1 ? startFollowJob() : marking_ == 2 && startObjectCameraJob();
}

bool VideoToolsController::findFace() {
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (busy() || !shot) {
        return false;
    }
    const core::RationalTime local = *playheadIn(*video.clip);
    if (faces_ && faces_->clipId == shot->clip.id && faces_->time == local && !faces_->boxes.empty()) {
        setMarkBox(faces_->boxes[faces_->next++ % faces_->boxes.size()]);
        return true;
    }
    const QString about = marking_ == 1 ? QStringLiteral("follow") : QStringLiteral("camera");
    return runJob(QStringLiteral("face"), QStringLiteral("Looking for a face"), [this, shot, local, about](std::stop_token stop) -> Finish {
        auto finder = makeFaceFinder_();
        core::Result<std::vector<core::RectF>> found = core::Err(core::ErrorCode::NotFound, "This computer cannot find faces");
        if (finder != nullptr) {
            const auto frame = analyzer_.frameAt(shot->file, shot->clip.mapToSourceTime(local), stop);
            found = frame ? ai::facesInFrame(*finder, **frame, shot->video.rotationDegrees)
                          : core::Result<std::vector<core::RectF>>(core::Err(frame.error().code, frame.error().message));
        }
        std::vector<QRectF> boxes;
        if (found) {
            const core::ClipPlacement placed = core::evaluatePlacement(
                shot->clip, local, core::uprightSize(shot->video), shot->canvas, shot->fitMode);
            for (const core::RectF& face : *found) {
                const core::RectF r = mapped(face, [&](core::Vec2 p) { return core::pictureToCanvas(placed, shot->canvas, p); });
                const core::Vec2 c = centerOf(r);
                if (c.x > 0.0f && c.x < 1.0f && c.y > 0.0f && c.y < 1.0f) {
                    boxes.emplace_back(r.x, r.y, r.width, r.height);
                }
            }
        }
        const QString problem = !found ? messageOf(found.error())
                                       : boxes.empty() ? QStringLiteral("No face found in this frame") : QString();
        return [this, id = shot->clip.id, local, boxes, problem, about] {
            setStatus(about, problem, !problem.isEmpty());
            if (marking_ != 0 && !boxes.empty()) {
                faces_ = FoundFaces{id, local, boxes, 1U};
                setMarkBox(boxes.front());
            }
        };
    });
}

// ---- Following ----------------------------------------------------------------------------------

bool VideoToolsController::showFollow() const {
    const At at = selected();
    return at.clip != nullptr && at.track->type != core::TrackType::Audio &&
           !std::holds_alternative<core::AdjustmentLayerSource>(at.clip->source) &&
           (at.clip->follow.has_value() || !isVideoClip(at) || videoUnder(at).clip != nullptr);
}

bool VideoToolsController::canFollow() const {
    return showFollow() && followHint().isEmpty();
}

QString VideoToolsController::followHint() const {
    const At at = selected();
    if (at.clip == nullptr) {
        return QStringLiteral("Select a text or sticker");
    }
    if (at.track->locked) {
        return QStringLiteral("The track is locked");
    }
    if (!playheadIn(*at.clip).has_value()) {
        return QStringLiteral("Move the playhead onto this clip");
    }
    return videoUnder(at).clip == nullptr ? QStringLiteral("There is no video behind this clip here") : QString();
}

bool VideoToolsController::following() const {
    const At at = selected();
    return at.clip != nullptr && at.clip->follow.has_value() && at.clip->transform.positionX.isAnimated();
}

void VideoToolsController::setFollowSize(bool on) {
    if (followOptions_.size != on) {
        followOptions_.size = on;
        reapplyFollow();
    }
}

void VideoToolsController::setFollowRotation(bool on) {
    if (followOptions_.rotation != on) {
        followOptions_.rotation = on;
        reapplyFollow();
    }
}

void VideoToolsController::setFollowCentered(bool on) {
    if (followOptions_.centerOnObject != on) {
        followOptions_.centerOnObject = on;
        reapplyFollow();
    }
}

void VideoToolsController::setFollowSmoothness(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    if (std::abs(followOptions_.smoothness - v) > 1e-4f) {
        followOptions_.smoothness = v;
        reapplyFollow();
    }
}

// Options also change what was just tracked, as long as nobody has moved the clip since.
void VideoToolsController::reapplyFollow() {
    const At at = selected();
    if (lastFollow_ && at.clip != nullptr && at.sequence->id == lastFollow_->sequenceId && at.clip->id == lastFollow_->after.id &&
        at.clip->transform == lastFollow_->after.transform && sameTiming(*at.clip, lastFollow_->after) && !at.track->locked) {
        (void)applyFollow(*lastFollow_);
    }
    Q_EMIT stateChanged();
}

bool VideoToolsController::applyFollow(LastFollow follow) {
    follow.after = follow.before;
    const auto keys = core::followObject(follow.after, follow.videoClipId, follow.points, follow.referenceTime, follow.canvas, followOptions_);
    if (!keys) {
        setStatus(QStringLiteral("follow"), messageOf(keys.error()), true);
        return false;
    }
    const bool done = projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        follow.sequenceId, "Follow Object", [follow](core::Project& project) -> core::Result<void> {
            for (core::Track& t : project.sequences.at(follow.sequenceId).tracks) {
                for (core::Clip& c : t.clips) {
                    if (c.id == follow.after.id) {
                        c.transform = follow.after.transform;
                        c.follow = follow.after.follow;
                        return core::Result<void>{};
                    }
                }
            }
            return core::Err(core::ErrorCode::NotFound, "The clip is gone");
        }));
    if (done) {
        lastFollow_ = std::move(follow);
    }
    return done;
}

bool VideoToolsController::stopFollowing() {
    const At at = selected();
    if (at.clip == nullptr || at.track->locked || !at.clip->follow.has_value()) {
        return false;
    }
    const core::RationalTime now = playbackController_.currentTime();
    const core::RationalTime local = std::clamp(now - at.clip->timelineStart, core::RationalTime{0, at.clip->duration.rate()}, at.clip->duration);
    lastFollow_.reset();
    return projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        at.sequence->id, "Stop Following", [seq = at.sequence->id, id = at.clip->id, local](core::Project& project) -> core::Result<void> {
            for (core::Track& t : project.sequences.at(seq).tracks) {
                for (core::Clip& c : t.clips) {
                    if (c.id == id) {
                        core::stopFollowing(c, local);
                    }
                }
            }
            return core::Result<void>{};
        }));
}

namespace {

// The box on the canvas as a box in the stored picture.
[[nodiscard]] core::RectF storedBox(const core::Clip& clip, const core::VideoStreamInfo& video, const core::RationalTime& local,
                                    core::Vec2 canvas, core::CanvasFitMode mode, const QRectF& box) {
    const core::ClipPlacement placed = core::evaluatePlacement(clip, local, core::uprightSize(video), canvas, mode);
    return insidePicture(mapped(
        core::RectF{static_cast<float>(box.x()), static_cast<float>(box.y()), static_cast<float>(box.width()), static_cast<float>(box.height())},
        [&](core::Vec2 p) { return core::uprightToStored(core::canvasToPicture(placed, canvas, p), video.rotationDegrees); }));
}

} // namespace

bool VideoToolsController::startFollowJob() {
    const At overlay = selected();
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot || overlay.clip == nullptr || overlay.track->locked) {
        return false;
    }
    const core::RationalTime local = *playheadIn(*video.clip);
    const core::RectF box = storedBox(shot->clip, shot->video, local, shot->canvas, shot->fitMode, markBox_);
    if (box.width < 0.01f || box.height < 0.01f) {
        setStatus(QStringLiteral("follow"), QStringLiteral("Put the box on the video"), true);
        return false;
    }
    const core::RationalTime from = std::max(overlay.clip->timelineStart, video.clip->timelineStart) - video.clip->timelineStart;
    const core::RationalTime to = std::min(overlay.clip->timelineRange().end(), video.clip->timelineRange().end()) - video.clip->timelineStart;

    ai::MotionTrackJobRequest request;
    request.mediaPath = shot->file;
    request.sourceClip = shot->clip;
    request.sequenceFrameRate = shot->frameRate;
    request.startClipLocalTime = local;
    request.initialRoiNorm = box;
    LastFollow follow;
    follow.sequenceId = shot->sequenceId;
    follow.before = *overlay.clip;
    follow.videoClipId = shot->clip.id;
    follow.referenceTime = playbackController_.currentTime();
    follow.canvas = shot->canvas;

    const bool started = runJob(QStringLiteral("follow"), QStringLiteral("Following the object"),
                                [this, shot, request, follow, range = core::TimeRange{from, to - from}](std::stop_token stop) mutable -> Finish {
        auto track = trackBothWays(tracker_, request, range, [this](double p, bool paused) { report(p, paused); }, stop);
        if (!track) {
            return [this, text = messageOf(track.error()), stopped = track.error().code == core::ErrorCode::Cancelled] {
                setStatus(QStringLiteral("follow"), text, !stopped);
            };
        }
        follow.points = core::trackedPointsOnCanvas(shot->clip, track->samples, centerOf(request.initialRoiNorm), shot->video, shot->canvas, shot->fitMode);
        return [this, shot, follow = std::move(follow), note = seenText(*track)]() mutable {
            const At text = find(follow.sequenceId, follow.before.id);
            const At clip = find(follow.sequenceId, follow.videoClipId);
            const auto now = shotOf(clip);
            // The size and place of the video count as well
            const bool same = text.clip != nullptr && now && sameTiming(*text.clip, follow.before) && text.clip->transform == follow.before.transform &&
                              sameTiming(now->clip, shot->clip) && now->clip.transform == shot->clip.transform &&
                              now->clip.reframe == shot->clip.reframe && now->clip.stabilization == shot->clip.stabilization &&
                              now->canvas.x == shot->canvas.x && now->canvas.y == shot->canvas.y && now->fitMode == shot->fitMode;
            if (!same) {
                setStatus(QStringLiteral("follow"), QStringLiteral("The clips changed in the meantime. Please try again."), true);
                return;
            }
            follow.before = *text.clip;
            if (applyFollow(std::move(follow))) {
                setStatus(QStringLiteral("follow"), QStringLiteral("Following the object.") + note, false);
            }
        };
    });
    if (started) {
        setMarking(0);
    }
    return started;
}

// ---- Camera -------------------------------------------------------------------------------------

bool VideoToolsController::canEditVideo() const {
    const At at = selectedVideo();
    return at.clip != nullptr && !at.track->locked;
}

bool VideoToolsController::hasCamera() const {
    const At at = selectedVideo();
    return at.clip != nullptr && !at.clip->reframe.samples.empty();
}

bool VideoToolsController::cameraOn() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->reframe.active();
}

double VideoToolsController::cameraSmoothness() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->reframe.smoothness : 0.5;
}

double VideoToolsController::cameraZoom() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->reframe.zoom : 1.0;
}

bool VideoToolsController::cameraKeepSize() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->reframe.keepSize;
}

bool VideoToolsController::canKeepSize() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->reframe.referenceSize > 0.0f;
}

int VideoToolsController::videoClipCount() const {
    int count = 0;
    if (const core::Sequence* seq = projectController_.activeSequence()) {
        for (const core::Track& t : seq->tracks) {
            for (const core::Clip& c : t.clips) {
                count += !t.locked && isVideoClip(find(seq->id, c.id)) ? 1 : 0;
            }
        }
    }
    return count;
}

bool VideoToolsController::changeCamera(const char* what, const char* mergeKey,
                                        const std::function<void(core::ReframeSettings&)>& change) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked) {
        return false;
    }
    core::ReframeSettings next = at.clip->reframe;
    change(next);
    if (next == at.clip->reframe) {
        return false;
    }
    const std::string key = mergeKey[0] != '\0' ? std::string(mergeKey) + "." + std::to_string(adjustSerial_) : std::string();
    return projectController_.executeCommand(
        std::make_unique<core::SetClipSmartVideoCommand>(at.sequence->id, at.clip->id, std::move(next), key, what));
}

void VideoToolsController::setCameraOn(bool on) {
    if (on && !hasCamera()) {
        (void)startCamera();
        return;
    }
    (void)changeCamera(on ? "Turn On Auto Reframe" : "Turn Off Auto Reframe", "", [on](auto& r) { r.enabled = on; });
}

void VideoToolsController::setCameraTarget(int target) {
    const int t = std::clamp(target, 0, 2);
    if (t != cameraTarget_) {
        cameraTarget_ = t;
        if (marking_ == 2) {
            setMarking(0);
        }
        Q_EMIT stateChanged();
    }
}

void VideoToolsController::setCameraSmoothness(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeCamera("Camera Smoothness", "camera.smooth", [v](auto& r) { r.smoothness = v; });
}

void VideoToolsController::setCameraZoom(double value) {
    const auto v = static_cast<float>(std::clamp<double>(value, 1.0, core::ReframeSettings::kMaxZoom));
    (void)changeCamera("Camera Zoom", "camera.zoom", [v](auto& r) { r.zoom = v; });
}

void VideoToolsController::setCameraKeepSize(bool on) {
    (void)changeCamera("Keep Subject Size", "", [on](auto& r) { r.keepSize = on; });
}

bool VideoToolsController::removeCamera() {
    return changeCamera("Remove Auto Reframe", "", [](auto& r) { r = r.choicesOnly(); });
}

bool VideoToolsController::startCamera() {
    if (busy() || !canEditVideo()) {
        return false;
    }
    if (cameraTarget_ == static_cast<int>(core::ReframeTarget::Object)) {
        return markForCamera();
    }
    const auto shot = shotOf(selectedVideo());
    return shot.has_value() && startCameraJob({*shot});
}

bool VideoToolsController::startCameraOnAll() {
    const core::Sequence* seq = projectController_.activeSequence();
    if (busy() || seq == nullptr) {
        return false;
    }
    std::vector<Shot> shots;
    for (const core::Track& t : seq->tracks) {
        for (const core::Clip& c : t.clips) {
            if (const auto shot = t.locked ? std::nullopt : shotOf(find(seq->id, c.id))) {
                shots.push_back(*shot);
            }
        }
    }
    return !shots.empty() && startCameraJob(std::move(shots));
}

bool VideoToolsController::startCameraJob(std::vector<Shot> shots) {
    // A marked object belongs to one clip, so other clips are framed automatically
    const auto target = cameraTarget_ == 1 ? core::ReframeTarget::Face : core::ReframeTarget::Subject;
    setMarking(0);
    return runJob(QStringLiteral("camera"),
                  target == core::ReframeTarget::Face ? QStringLiteral("Following the face") : QStringLiteral("Finding the subject"),
                  [this, shots = std::move(shots), target](std::stop_token stop) -> Finish {
        const auto finder = makeFaceFinder_();
        std::vector<std::optional<core::ReframeSettings>> found(shots.size());
        QString problem;
        for (std::size_t i = 0; i < shots.size(); ++i) {
            const Shot& shot = shots[i];
            auto path = analyzer_.findCameraPath(
                shot.file, core::computeRequiredMatteSourceSpan(shot.clip), target, shot.video.rotationDegrees, finder.get(),
                [&](const ai::SmartVideoProgress& p) {
                    report((static_cast<double>(i) + p.progress01) / static_cast<double>(shots.size()), p.pausedForPlayback);
                },
                stop);
            if (path) {
                std::tie(path->sourceFileSizeSnapshot, path->sourceLastWriteTicksSnapshot) = core::captureMediaFileSignature(shot.original);
                found[i] = std::move(path.value());
            } else if (path.error().code == core::ErrorCode::Cancelled) {
                return [this] { setStatus(QStringLiteral("camera"), QStringLiteral("Stopped"), false); };
            } else {
                problem = messageOf(path.error());
            }
        }
        const auto good = std::count_if(found.begin(), found.end(), [](const auto& f) { return f.has_value(); });
        return [this, shots, found = std::move(found), good, problem] {
            if (good == 0) {
                setStatus(QStringLiteral("camera"), problem, true);
                return;
            }
            storeCameras(shots, found);
            const auto missed = static_cast<int>(shots.size()) - static_cast<int>(good);
            if (missed > 0 && !statusIsError_) {
                setStatus(QStringLiteral("camera"), QStringLiteral("%1 of %2 clips are framed. The rest: %3").arg(good).arg(shots.size()).arg(problem), true);
            }
        };
    });
}

bool VideoToolsController::startObjectCameraJob() {
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot || video.track->locked) {
        return false;
    }
    const core::RationalTime local = *playheadIn(*video.clip);
    const core::RectF box = storedBox(shot->clip, shot->video, local, shot->canvas, shot->fitMode, markBox_);
    if (box.width < 0.01f || box.height < 0.01f) {
        setStatus(QStringLiteral("camera"), QStringLiteral("Put the box on the video"), true);
        return false;
    }
    ai::MotionTrackJobRequest request;
    request.mediaPath = shot->file;
    request.sourceClip = shot->clip;
    request.sequenceFrameRate = shot->frameRate;
    request.startClipLocalTime = local;
    request.initialRoiNorm = box;
    const bool started = runJob(QStringLiteral("camera"), QStringLiteral("Following the object"), [this, shot, request, box](std::stop_token stop) -> Finish {
        const auto track = trackBothWays(tracker_, request, core::TimeRange{core::RationalTime{0, shot->clip.duration.rate()}, shot->clip.duration},
                                         [this](double p, bool paused) { report(p, paused); }, stop);
        if (!track) {
            return [this, text = messageOf(track.error()), stopped = track.error().code == core::ErrorCode::Cancelled] {
                setStatus(QStringLiteral("camera"), text, !stopped);
            };
        }
        core::ReframeSettings path = ai::cameraPathFromTrack(shot->clip, shot->video, track->samples, centerOf(box), {box.width, box.height});
        path.enabled = true;
        std::tie(path.sourceFileSizeSnapshot, path.sourceLastWriteTicksSnapshot) = core::captureMediaFileSignature(shot->original);
        return [this, shot, path = std::move(path), note = seenText(*track)] {
            storeCameras({*shot}, {path});
            if (!note.isEmpty() && !statusIsError_) {
                setStatus(QStringLiteral("camera"), statusText_ + note, false);
            }
        };
    });
    if (started) {
        setMarking(0);
    }
    return started;
}

void VideoToolsController::storeCameras(const std::vector<Shot>& shots, const std::vector<std::optional<core::ReframeSettings>>& found) {
    std::vector<std::pair<core::ClipId, core::ReframeSettings>> changes;
    for (std::size_t i = 0; i < shots.size(); ++i) {
        const At at = found[i] ? find(shots[i].sequenceId, shots[i].clip.id) : At{};
        // Samples carry media times, so only the media has to be the same
        if (at.clip == nullptr || at.track->locked || at.clip->source != shots[i].clip.source) {
            continue;
        }
        core::ReframeSettings next = *found[i];
        next.enabled = true;
        next.smoothness = at.clip->reframe.smoothness;
        next.zoom = at.clip->reframe.zoom;
        next.keepSize = at.clip->reframe.keepSize;
        // A picture in the shape of the canvas leaves the camera no room to move
        const core::Vec2 canvas{static_cast<float>(at.sequence->width), static_cast<float>(at.sequence->height)};
        const core::Vec2 cover = core::pictureBaseSize(core::uprightSize(shots[i].video), canvas, core::CanvasFitMode::Fill);
        if (std::max(cover.x, cover.y) < 1.15f && next.zoom < 1.01f) {
            next.zoom = 1.5f;
        }
        changes.emplace_back(at.clip->id, std::move(next));
    }
    if (changes.empty()) {
        setStatus(QStringLiteral("camera"), QStringLiteral("The clip changed in the meantime. Please try again."), true);
        return;
    }
    const std::size_t count = changes.size();
    const bool done = projectController_.executeCommand(std::make_unique<core::EditTracksCommand>(
        shots.front().sequenceId, "Auto Reframe",
        [seq = shots.front().sequenceId, changes = std::move(changes)](core::Project& project) -> core::Result<void> {
            for (core::Track& t : project.sequences.at(seq).tracks) {
                for (core::Clip& c : t.clips) {
                    for (const auto& [id, reframe] : changes) {
                        if (c.id == id) {
                            c.reframe = reframe;
                        }
                    }
                }
            }
            return core::Result<void>{};
        }));
    if (done) {
        setStatus(QStringLiteral("camera"), count == 1U ? QStringLiteral("The camera is following.") : QStringLiteral("%1 clips are framed.").arg(count), false);
    }
}

// ---- Flicker and noise --------------------------------------------------------------------------

bool VideoToolsController::changeCleanup(const char* what, const char* mergeKey,
                                         const std::function<void(core::VideoCleanupSettings&)>& change) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked) {
        return false;
    }
    core::VideoCleanupSettings next = at.clip->cleanup;
    change(next);
    if (next == at.clip->cleanup) {
        return false;
    }
    const std::string key = mergeKey[0] != '\0' ? std::string(mergeKey) + "." + std::to_string(adjustSerial_) : std::string();
    return projectController_.executeCommand(
        std::make_unique<core::SetClipSmartVideoCommand>(at.sequence->id, at.clip->id, std::move(next), key, what));
}

bool VideoToolsController::deflicker() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->cleanup.deflicker && at.clip->cleanup.hasFlickerCurve();
}

void VideoToolsController::setDeflicker(bool on) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked || on == deflicker()) {
        return;
    }
    if (on) {
        // Measured before, and still covering the clip after it was trimmed
        const core::TimeRange span = core::computeRequiredMatteSourceSpan(*at.clip);
        const auto& curve = at.clip->cleanup.flicker;
        const core::RationalTime slack{1, core::Rational{4, 1}};
        if (!at.clip->cleanup.hasFlickerCurve() || curve->samples.front().sourcePts > span.start() + slack ||
            curve->samples.back().sourcePts + slack < span.end()) {
            (void)startFlickerJob();
            return;
        }
    }
    (void)changeCleanup(on ? "Remove Flicker" : "Turn Off Flicker Removal", "", [on](auto& c) { c.deflicker = on; });
}

bool VideoToolsController::startFlickerJob() {
    const auto shot = shotOf(selectedVideo());
    if (busy() || !shot) {
        return false;
    }
    return runJob(QStringLiteral("flicker"), QStringLiteral("Measuring the light"), [this, shot](std::stop_token stop) -> Finish {
        auto curve = analyzer_.measureFlicker(
            shot->file, core::computeRequiredMatteSourceSpan(shot->clip),
            [this](const ai::SmartVideoProgress& p) { report(p.progress01, p.pausedForPlayback); }, stop);
        if (!curve) {
            return [this, text = messageOf(curve.error()), stopped = curve.error().code == core::ErrorCode::Cancelled] {
                setStatus(QStringLiteral("flicker"), text, !stopped);
            };
        }
        const auto signature = core::captureMediaFileSignature(shot->original);
        auto shared = std::make_shared<const core::FlickerCurve>(std::move(curve.value()));
        return [this, shot, signature, shared] {
            const At at = find(shot->sequenceId, shot->clip.id);
            if (at.clip == nullptr || at.track->locked || at.clip->source != shot->clip.source) {
                setStatus(QStringLiteral("flicker"), QStringLiteral("The clip changed in the meantime. Please try again."), true);
                return;
            }
            core::VideoCleanupSettings next = at.clip->cleanup;
            next.flicker = shared;
            next.deflicker = true;
            next.sourceFileSizeSnapshot = signature.first;
            next.sourceLastWriteTicksSnapshot = signature.second;
            if (projectController_.executeCommand(std::make_unique<core::SetClipSmartVideoCommand>(
                    shot->sequenceId, shot->clip.id, std::move(next), std::string(), "Remove Flicker"))) {
                setStatus(QStringLiteral("flicker"), QStringLiteral("The light is evened out."), false);
            }
        };
    });
}

double VideoToolsController::deflickerStrength() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->cleanup.deflickerStrength : 1.0;
}

void VideoToolsController::setDeflickerStrength(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeCleanup("Flicker Removal Strength", "flicker.strength", [v](auto& c) { c.deflickerStrength = v; });
}

double VideoToolsController::noiseReduction() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->cleanup.noiseReduction : 0.0;
}

void VideoToolsController::setNoiseReduction(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeCleanup("Reduce Video Noise", "noise", [v](auto& c) { c.noiseReduction = v; });
}

// ---- Remove Object ------------------------------------------------------------------------------

namespace {

constexpr double kMarkSnapToleranceSec = 0.004;

[[nodiscard]] QRectF canvasBoxOfStored(const core::Clip& clip,
                                       const core::VideoStreamInfo& video,
                                       const core::RationalTime& local,
                                       core::Vec2 canvas,
                                       core::CanvasFitMode mode,
                                       const core::RectF& storedRect) {
    const core::ClipPlacement placed =
        core::evaluatePlacement(clip, local, core::uprightSize(video), canvas, mode);
    const core::RectF r = insidePicture(mapped(storedRect, [&](core::Vec2 p) {
        return core::pictureToCanvas(placed, canvas, core::storedToUpright(p, video.rotationDegrees));
    }));
    const double w = std::clamp<double>(r.width, kSmallestBox, 1.0);
    const double h = std::clamp<double>(r.height, kSmallestBox, 1.0);
    const double x = std::clamp<double>(r.x, 0.0, 1.0 - w);
    const double y = std::clamp<double>(r.y, 0.0, 1.0 - h);
    return QRectF(x, y, w, h);
}

[[nodiscard]] core::TimeRange clampedRemovalSourceSpan(const core::Clip& clip,
                                                       const core::MediaAsset& asset) {
    core::TimeRange req = core::computeRequiredMatteSourceSpan(clip);
    const core::Rational rate = req.start().rate();
    const core::RationalTime zeroT{0, rate};
    core::RationalTime sStart = req.start() < zeroT ? zeroT : req.start();
    core::RationalTime sEnd = req.end();
    if (asset.duration.isValid() && asset.duration.value() > 0) {
        const core::RationalTime maxEnd = asset.duration.rescaledTo(rate, core::RoundingMode::Floor);
        if (maxEnd > zeroT && sEnd > maxEnd) {
            sEnd = maxEnd;
        }
        if (sStart >= sEnd) {
            sStart = (sEnd > core::RationalTime{1, rate})
                         ? (sEnd - core::RationalTime{1, rate})
                         : zeroT;
        }
    }
    const core::RationalTime sDur =
        (sEnd > sStart) ? (sEnd - sStart) : core::RationalTime{1, rate};
    return core::TimeRange{sStart, sDur};
}

[[nodiscard]] QString formatEtaText(double seconds) {
    if (!(seconds >= 0.5) || !std::isfinite(seconds)) {
        return {};
    }
    const int totalSec = std::max(1, static_cast<int>(std::llround(seconds)));
    if (totalSec < 60) {
        return QStringLiteral("About %1 s left").arg(totalSec);
    }
    const int mins = totalSec / 60;
    const int secs = totalSec % 60;
    return secs == 0
               ? QStringLiteral("About %1 min left").arg(mins)
               : QStringLiteral("About %1 min %2 s left").arg(mins).arg(secs);
}

} // namespace

void VideoToolsController::setObjectMarkTool(int tool) {
    const int clamped = std::clamp(tool, 0, 1);
    if (objectMarkTool_ != clamped) {
        objectMarkTool_ = clamped;
        liveObjectStroke_.reset();
        if (marking_ == 3) {
            syncObjectMarkOverlay();
        }
        Q_EMIT markingChanged();
        Q_EMIT objectStrokesChanged();
    }
}

void VideoToolsController::setObjectBrushSize(double size) {
    const double clamped = std::clamp(size, 0.005, 0.15);
    if (std::abs(objectBrushSize_ - clamped) > 1e-6) {
        objectBrushSize_ = clamped;
        Q_EMIT markingChanged();
        Q_EMIT objectStrokesChanged();
    }
}

bool VideoToolsController::changeObjectRemoval(
    const char* what,
    const char* mergeKey,
    const std::function<void(core::ObjectRemovalSettings&)>& change) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked) {
        return false;
    }
    core::ObjectRemovalSettings next = at.clip->objectRemoval;
    change(next);
    core::sanitizeObjectRemovalSettings(next);
    if (next == at.clip->objectRemoval) {
        return false;
    }
    const std::string key =
        mergeKey[0] != '\0' ? std::string(mergeKey) + "." + std::to_string(adjustSerial_) : std::string();
    return projectController_.executeCommand(
        std::make_unique<core::SetClipSmartVideoCommand>(at.sequence->id, at.clip->id, std::move(next), key, what));
}

bool VideoToolsController::hasObjectMarks() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->objectRemoval.hasMarks();
}

int VideoToolsController::objectMarkCount() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? static_cast<int>(at.clip->objectRemoval.marks.size()) : 0;
}

bool VideoToolsController::atObjectMarkKeyframe() const {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.clip->objectRemoval.marks.empty()) {
        return false;
    }
    const auto local = playheadIn(*at.clip);
    if (!local.has_value()) {
        return false;
    }
    const double sec = at.clip->mapToSourceTime(*local).toSecondsDouble();
    return std::any_of(at.clip->objectRemoval.marks.begin(),
                       at.clip->objectRemoval.marks.end(),
                       [sec](const core::ObjectMarkKeyframe& mk) {
                           return std::abs(mk.sourcePts.toSecondsDouble() - sec) <= kMarkSnapToleranceSec;
                       });
}

namespace {

// Maps a media `sourcePts` onto the timeline `[clip.timelineStart, clip.timelineStart + clip.duration]`
// using binary/linear search on `clip.mapToSourceTime` so speed changes, reverse & ramps work accurately!
[[nodiscard]] std::optional<core::RationalTime> findTimelineTimeForSourcePts(
    const core::Clip& clip, const core::Rational& seqFps, const core::RationalTime& targetSourcePts) {
    const std::int64_t frameCount =
        std::max<std::int64_t>(1, clip.duration.toFrameIndex(seqFps, core::RoundingMode::Ceil));
    const double targetSec = targetSourcePts.toSecondsDouble();
    double bestErr = 1e30;
    std::int64_t bestFrame = -1;
    for (std::int64_t f = 0; f <= frameCount; ++f) {
        const core::RationalTime local =
            std::min(clip.duration, core::RationalTime::fromFrames(f, seqFps));
        const double err = std::abs(clip.mapToSourceTime(local).toSecondsDouble() - targetSec);
        if (err < bestErr) {
            bestErr = err;
            bestFrame = f;
        }
    }
    if (bestFrame < 0 || bestErr > 0.08) {
        return std::nullopt;
    }
    const core::RationalTime local =
        std::min(clip.duration, core::RationalTime::fromFrames(bestFrame, seqFps));
    return clip.timelineStart + local;
}

} // namespace

bool VideoToolsController::hasPrevObjectMark() const {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.sequence == nullptr || at.clip->objectRemoval.marks.empty()) {
        return false;
    }
    const double nowSec = playbackController_.currentTime().toSecondsDouble();
    for (const auto& mk : at.clip->objectRemoval.marks) {
        const auto tl = findTimelineTimeForSourcePts(*at.clip, at.sequence->frameRate, mk.sourcePts);
        if (tl.has_value() && tl->toSecondsDouble() < nowSec - kMarkSnapToleranceSec) {
            return true;
        }
    }
    return false;
}

bool VideoToolsController::hasNextObjectMark() const {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.sequence == nullptr || at.clip->objectRemoval.marks.empty()) {
        return false;
    }
    const double nowSec = playbackController_.currentTime().toSecondsDouble();
    for (const auto& mk : at.clip->objectRemoval.marks) {
        const auto tl = findTimelineTimeForSourcePts(*at.clip, at.sequence->frameRate, mk.sourcePts);
        if (tl.has_value() && tl->toSecondsDouble() > nowSec + kMarkSnapToleranceSec) {
            return true;
        }
    }
    return false;
}

void VideoToolsController::seekPrevObjectMark() {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.sequence == nullptr) {
        return;
    }
    const double nowSec = playbackController_.currentTime().toSecondsDouble();
    std::optional<core::RationalTime> best;
    for (const auto& mk : at.clip->objectRemoval.marks) {
        const auto tl = findTimelineTimeForSourcePts(*at.clip, at.sequence->frameRate, mk.sourcePts);
        if (tl.has_value() && tl->toSecondsDouble() < nowSec - kMarkSnapToleranceSec) {
            if (!best.has_value() || *tl > *best) {
                best = *tl;
            }
        }
    }
    if (best.has_value()) {
        playbackController_.seekTime(*best);
    }
}

void VideoToolsController::seekNextObjectMark() {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.sequence == nullptr) {
        return;
    }
    const double nowSec = playbackController_.currentTime().toSecondsDouble();
    std::optional<core::RationalTime> best;
    for (const auto& mk : at.clip->objectRemoval.marks) {
        const auto tl = findTimelineTimeForSourcePts(*at.clip, at.sequence->frameRate, mk.sourcePts);
        if (tl.has_value() && tl->toSecondsDouble() > nowSec + kMarkSnapToleranceSec) {
            if (!best.has_value() || *tl < *best) {
                best = *tl;
            }
        }
    }
    if (best.has_value()) {
        playbackController_.seekTime(*best);
    }
}

bool VideoToolsController::objectTracked() const {
    const At at = selectedVideo();
    return at.clip != nullptr && !at.clip->objectRemoval.track.empty();
}

bool VideoToolsController::objectRemovalOn() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->objectRemoval.enabled && at.clip->objectRemoval.hasMarks();
}

void VideoToolsController::setObjectRemovalOn(bool on) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked) {
        return;
    }
    if (on && !at.clip->objectRemoval.hasMarks()) {
        (void)startMarkingObject();
        return;
    }
    if (changeObjectRemoval(on ? "Turn On Object Removal" : "Turn Off Object Removal", "", [on](auto& r) {
            r.enabled = on;
        })) {
        playbackController_.requestFrameRefresh();
    }
}

double VideoToolsController::objectEdgeBlend() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->objectRemoval.edgeBlend : 0.35;
}

void VideoToolsController::setObjectEdgeBlend(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    if (changeObjectRemoval("Object Edge Blend", "objrem.blend", [v](auto& r) { r.edgeBlend = v; })) {
        playbackController_.requestFrameRefresh();
    }
}

bool VideoToolsController::useLamaModel() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->objectRemoval.useLamaModel && lamaAvailable_;
}

void VideoToolsController::setUseLamaModel(bool on) {
    if (on && !lamaAvailable_) {
        return;
    }
    if (changeObjectRemoval(on ? "Use LaMa Model for Object Removal" : "Use Standard Inpainting", "", [on](auto& r) {
            r.useLamaModel = on;
        })) {
        playbackController_.requestFrameRefresh();
    }
}

bool VideoToolsController::hasObjectCache() const {
    const At at = selectedVideo();
    return at.clip != nullptr && cachedObjectStatus_.clipId == at.clip->id && cachedObjectStatus_.fullReady;
}

bool VideoToolsController::hasPreviewObjectCache() const {
    const At at = selectedVideo();
    return at.clip != nullptr && cachedObjectStatus_.clipId == at.clip->id && cachedObjectStatus_.previewReady;
}

bool VideoToolsController::hasPartialObjectCache() const {
    const At at = selectedVideo();
    return at.clip != nullptr && cachedObjectStatus_.clipId == at.clip->id &&
           cachedObjectStatus_.partialReady && !cachedObjectStatus_.fullReady;
}

bool VideoToolsController::objectCacheMissing() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->objectRemoval.active() &&
           cachedObjectStatus_.clipId == at.clip->id &&
           !cachedObjectStatus_.fullReady && !cachedObjectStatus_.previewReady &&
           !cachedObjectStatus_.partialReady;
}

void VideoToolsController::scheduleObjectCacheCheck() {
    if (shutDown_) {
        return;
    }
    const std::uint64_t gen = ++cacheCheckGeneration_;
    const std::filesystem::path appRoot = projectController_.appDataRoot();
    const At at = selectedVideo();

    std::optional<core::ClipId> clipId;
    std::filesystem::path origPath;
    core::ObjectRemovalSettings settings;
    core::TimeRange reqSpan;
    if (at.clip != nullptr && at.asset != nullptr && !at.asset->filePath.empty()) {
        clipId = at.clip->id;
        origPath = at.asset->filePath;
        settings = at.clip->objectRemoval;
        reqSpan = clampedRemovalSourceSpan(*at.clip, *at.asset);
    }

    QPointer<VideoToolsController> self(this);
    auto cache = objectRemovalCache_;
    cacheProbePool_.start([self, gen, appRoot, clipId, origPath, settings, reqSpan, cache]() {
        const std::filesystem::path lamaPath =
            appRoot.empty() ? std::filesystem::path{}
                            : ai::findImageModels(ai::imageModelsDirectory(appRoot)).removal;
        const bool lamaOk = !lamaPath.empty();

        CachedObjectStatus status;
        if (clipId.has_value()) {
            status.clipId = *clipId;
            if (cache != nullptr && settings.hasMarks() && !origPath.empty()) {
                const auto [srcSize, srcTicks] = core::captureMediaFileSignature(origPath);
                if (srcSize > 0) {
                    const std::filesystem::path emptyPath;
                    const std::filesystem::path& lamaRef =
                        (settings.useLamaModel && lamaOk) ? lamaPath : emptyPath;

                    const std::string fullKey = ai::ObjectRemovalCache::computeCacheKey(
                        origPath, srcSize, srcTicks, settings, /*maxWorkingHeight=*/0, lamaRef);
                    const auto fullCov = cache->inspectCoverage(fullKey, srcSize, srcTicks, reqSpan);
                    status.fullReady = fullCov.coversRange;
                    status.partialReady = !fullCov.coversRange && fullCov.totalCachedFrames > 0;

                    const std::string prevKey = ai::ObjectRemovalCache::computeCacheKey(
                        origPath, srcSize, srcTicks, settings, /*maxWorkingHeight=*/720, lamaRef);
                    const auto prevCov = cache->inspectCoverage(prevKey, srcSize, srcTicks, reqSpan);
                    status.previewReady = prevCov.totalCachedFrames > 0;
                }
            }
        }

        QMetaObject::invokeMethod(
            self,
            [self, gen, lamaOk, lamaPath, status]() {
                if (!self || self->shutDown_ || gen != self->cacheCheckGeneration_) {
                    return;
                }
                const bool changed =
                    self->lamaAvailable_ != lamaOk ||
                    self->installedLamaPath_ != lamaPath ||
                    self->cachedObjectStatus_.clipId != status.clipId ||
                    self->cachedObjectStatus_.fullReady != status.fullReady ||
                    self->cachedObjectStatus_.partialReady != status.partialReady ||
                    self->cachedObjectStatus_.previewReady != status.previewReady;
                self->lamaAvailable_ = lamaOk;
                self->installedLamaPath_ = lamaPath;
                self->cachedObjectStatus_ = status;
                if (changed) {
                    Q_EMIT self->stateChanged();
                }
            },
            Qt::QueuedConnection);
    });
}

void VideoToolsController::syncObjectMarkOverlay() {
    if (marking_ != 3 || syncingObjectMarkBox_) {
        return;
    }
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot) {
        return;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return;
    }
    const core::RationalTime srcPts = video.clip->mapToSourceTime(*local);
    const core::EvaluatedObjectMark eval = core::evaluateObjectMark(video.clip->objectRemoval, srcPts);
    syncingObjectMarkBox_ = true;
    if (eval.valid) {
        const core::RectF storedRect = eval.box.has_value() ? *eval.box : eval.bounds;
        setMarkBox(canvasBoxOfStored(shot->clip, shot->video, *local, shot->canvas, shot->fitMode, storedRect));
    }
    syncingObjectMarkBox_ = false;
    Q_EMIT objectStrokesChanged();
}

bool VideoToolsController::startMarkingObject(int tool) {
    if (busy() || !canEditVideo()) {
        return false;
    }
    const At video = selectedVideo();
    if (video.clip == nullptr) {
        return false;
    }
    playbackController_.pause();
    if (!playheadIn(*video.clip).has_value()) {
        playbackController_.seekTime(video.clip->timelineStart);
    }
    if (!playheadIn(*video.clip).has_value()) {
        setStatus(QStringLiteral("remove"), QStringLiteral("Move the playhead onto the clip first"), true);
        return false;
    }
    if (tool == 0 || tool == 1) {
        objectMarkTool_ = tool;
    }
    setStatus({}, {}, false);
    if (!video.clip->objectRemoval.hasMarks()) {
        markBox_ = QRectF(0.38, 0.34, 0.24, 0.32);
    }
    setMarking(3);
    syncObjectMarkOverlay();
    Q_EMIT markingChanged();
    return true;
}

bool VideoToolsController::commitObjectBoxMark() {
    if (busy() || !canEditVideo()) {
        return false;
    }
    const At video = selectedVideo();
    const auto shot = shotOf(video);
    if (!shot) {
        return false;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return false;
    }
    const core::RectF box = storedBox(shot->clip, shot->video, *local, shot->canvas, shot->fitMode, markBox_);
    if (box.width < 0.005f || box.height < 0.005f) {
        setStatus(QStringLiteral("remove"), QStringLiteral("Put the box on the video"), true);
        return false;
    }
    const core::RationalTime srcPts = video.clip->mapToSourceTime(*local);
    const double targetSec = srcPts.toSecondsDouble();
    return changeObjectRemoval("Mark Object to Remove", "", [&](core::ObjectRemovalSettings& r) {
        for (core::ObjectMarkKeyframe& mk : r.marks) {
            if (std::abs(mk.sourcePts.toSecondsDouble() - targetSec) <= kMarkSnapToleranceSec) {
                mk.box = box;
                return;
            }
        }
        core::ObjectMarkKeyframe added;
        added.sourcePts = srcPts;
        added.box = box;
        r.marks.push_back(std::move(added));
    });
}

bool VideoToolsController::setObjectBoxAtPlayhead(const QRectF& canvasBox) {
    setMarkBox(canvasBox);
    return commitObjectBoxMark();
}

double VideoToolsController::objectBrushRadiusPx(double canvasW, double canvasH) const {
    if (canvasW < 8.0 || canvasH < 8.0) {
        return 0.0;
    }
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot) {
        return objectBrushSize_ * std::max(canvasW, canvasH);
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return 0.0;
    }
    const core::ClipPlacement placed =
        core::evaluatePlacement(shot->clip, *local, core::uprightSize(shot->video), shot->canvas, shot->fitMode);
    auto mapPt = [&](float sx, float sy) {
        const core::Vec2 c =
            core::pictureToCanvas(placed, shot->canvas, core::storedToUpright(core::Vec2{sx, sy}, shot->video.rotationDegrees));
        return QPointF(c.x * canvasW, c.y * canvasH);
    };
    const QPointF p0 = mapPt(0.5f, 0.5f);
    const QPointF px = mapPt(0.6f, 0.5f);
    const QPointF py = mapPt(0.5f, 0.6f);
    const double unitPx = 10.0 * std::max(std::hypot(px.x() - p0.x(), px.y() - p0.y()),
                                          std::hypot(py.x() - p0.x(), py.y() - p0.y()));
    return std::max(2.0, objectBrushSize_ * unitPx);
}

bool VideoToolsController::objectStrokeBegin(double normCanvasX, double normCanvasY) {
    if (busy() || marking_ != 3 || objectMarkTool_ != 1 || !canEditVideo()) {
        return false;
    }
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot) {
        return false;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return false;
    }
    const core::ClipPlacement placed =
        core::evaluatePlacement(shot->clip, *local, core::uprightSize(shot->video), shot->canvas, shot->fitMode);
    const core::Vec2 up = core::canvasToPicture(
        placed, shot->canvas, core::Vec2{static_cast<float>(normCanvasX), static_cast<float>(normCanvasY)});
    const core::Vec2 st = core::uprightToStored(up, shot->video.rotationDegrees);
    if (!std::isfinite(st.x) || !std::isfinite(st.y)) {
        return false;
    }
    const core::Vec2 clampedPt{std::clamp(st.x, 0.0f, 1.0f), std::clamp(st.y, 0.0f, 1.0f)};
    liveObjectStroke_ = core::ImageStroke{{clampedPt}, static_cast<float>(objectBrushSize_)};
    Q_EMIT objectStrokesChanged();
    return true;
}

void VideoToolsController::objectStrokeMove(double normCanvasX, double normCanvasY) {
    if (!liveObjectStroke_.has_value() ||
        liveObjectStroke_->points.size() >= core::ImageStroke::kMaxPoints) {
        return;
    }
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot) {
        return;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return;
    }
    const core::ClipPlacement placed =
        core::evaluatePlacement(shot->clip, *local, core::uprightSize(shot->video), shot->canvas, shot->fitMode);
    const core::Vec2 up = core::canvasToPicture(
        placed, shot->canvas, core::Vec2{static_cast<float>(normCanvasX), static_cast<float>(normCanvasY)});
    const core::Vec2 st = core::uprightToStored(up, shot->video.rotationDegrees);
    if (!std::isfinite(st.x) || !std::isfinite(st.y)) {
        return;
    }
    const core::Vec2 clampedPt{std::clamp(st.x, 0.0f, 1.0f), std::clamp(st.y, 0.0f, 1.0f)};
    const core::Vec2 last = liveObjectStroke_->points.back();
    if (std::hypot(clampedPt.x - last.x, clampedPt.y - last.y) < 0.15f * liveObjectStroke_->radius) {
        return;
    }
    liveObjectStroke_->points.push_back(clampedPt);
    Q_EMIT objectStrokesChanged();
}

bool VideoToolsController::objectStrokeEnd() {
    if (!liveObjectStroke_.has_value()) {
        return false;
    }
    const core::ImageStroke done = *std::exchange(liveObjectStroke_, std::nullopt);
    const At video = selectedVideo();
    if (video.clip == nullptr || video.track->locked) {
        Q_EMIT objectStrokesChanged();
        return false;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        Q_EMIT objectStrokesChanged();
        return false;
    }
    const core::RationalTime srcPts = video.clip->mapToSourceTime(*local);
    const double targetSec = srcPts.toSecondsDouble();
    const bool committed = changeObjectRemoval("Brush Object to Remove", "", [&](core::ObjectRemovalSettings& r) {
        for (core::ObjectMarkKeyframe& mk : r.marks) {
            if (std::abs(mk.sourcePts.toSecondsDouble() - targetSec) <= kMarkSnapToleranceSec) {
                if (mk.strokes.size() < core::ObjectMarkKeyframe::kMaxStrokes) {
                    mk.strokes.push_back(done);
                }
                return;
            }
        }
        core::ObjectMarkKeyframe added;
        added.sourcePts = srcPts;
        added.strokes.push_back(done);
        r.marks.push_back(std::move(added));
    });
    Q_EMIT objectStrokesChanged();
    return committed;
}

void VideoToolsController::objectStrokeCancel() {
    if (liveObjectStroke_.has_value()) {
        liveObjectStroke_.reset();
        Q_EMIT objectStrokesChanged();
    }
}

QVariantList VideoToolsController::canvasObjectStrokes(double canvasW, double canvasH) const {
    QVariantList out;
    if (marking_ != 3 || canvasW < 8.0 || canvasH < 8.0) {
        return out;
    }
    const At video = markedVideo();
    const auto shot = shotOf(video);
    if (!shot) {
        return out;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return out;
    }

    const core::ClipPlacement placed =
        core::evaluatePlacement(shot->clip, *local, core::uprightSize(shot->video), shot->canvas, shot->fitMode);
    auto mapPt = [&](core::Vec2 sp) {
        const core::Vec2 c =
            core::pictureToCanvas(placed, shot->canvas, core::storedToUpright(sp, shot->video.rotationDegrees));
        return QPointF(c.x * canvasW, c.y * canvasH);
    };
    const QPointF p0 = mapPt(core::Vec2{0.5f, 0.5f});
    const QPointF px = mapPt(core::Vec2{0.6f, 0.5f});
    const QPointF py = mapPt(core::Vec2{0.5f, 0.6f});
    const double unitPx = 10.0 * std::max(std::hypot(px.x() - p0.x(), px.y() - p0.y()),
                                          std::hypot(py.x() - p0.x(), py.y() - p0.y()));

    auto appendStroke = [&](const core::ImageStroke& s, bool isLive) {
        if (s.points.empty()) {
            return;
        }
        QVariantList pts;
        pts.reserve(static_cast<qsizetype>(s.points.size() * 2U));
        for (const core::Vec2& p : s.points) {
            const QPointF v = mapPt(p);
            pts.push_back(v.x());
            pts.push_back(v.y());
        }
        out.push_back(QVariantMap{
            {QStringLiteral("radius"), std::max(2.0, static_cast<double>(s.radius) * unitPx)},
            {QStringLiteral("live"), isLive},
            {QStringLiteral("points"), std::move(pts)},
        });
    };

    const core::RationalTime srcPts = video.clip->mapToSourceTime(*local);
    const core::EvaluatedObjectMark eval = core::evaluateObjectMark(video.clip->objectRemoval, srcPts);
    if (eval.valid) {
        for (const core::ImageStroke& s : eval.strokes) {
            appendStroke(s, false);
        }
    }
    if (liveObjectStroke_.has_value()) {
        appendStroke(*liveObjectStroke_, true);
    }
    return out;
}

bool VideoToolsController::removeObjectMarkAtPlayhead() {
    if (busy() || !canEditVideo()) {
        return false;
    }
    const At video = selectedVideo();
    if (video.clip == nullptr) {
        return false;
    }
    const auto local = playheadIn(*video.clip);
    if (!local.has_value()) {
        return false;
    }
    const double targetSec = video.clip->mapToSourceTime(*local).toSecondsDouble();
    return changeObjectRemoval("Remove Object Mark on Frame", "", [targetSec](core::ObjectRemovalSettings& r) {
        std::erase_if(r.marks, [targetSec](const core::ObjectMarkKeyframe& mk) {
            return std::abs(mk.sourcePts.toSecondsDouble() - targetSec) <= kMarkSnapToleranceSec;
        });
        if (r.marks.empty()) {
            r.track.clear();
            r.enabled = false;
        }
    });
}

bool VideoToolsController::clearObjectRemoval() {
    if (busy() || !canEditVideo()) {
        return false;
    }
    if (marking_ == 3) {
        setMarking(0);
    }
    const bool done = changeObjectRemoval("Clear Object Removal", "", [](core::ObjectRemovalSettings& r) {
        r = core::ObjectRemovalSettings{};
    });
    if (done) {
        setStatus({}, {}, false);
        playbackController_.requestFrameRefresh();
    }
    return done;
}

bool VideoToolsController::followObjectMarks() {
    if (busy() || !canEditVideo()) {
        return false;
    }
    if (marking_ == 3 && objectMarkTool_ == 0 && !hasObjectMarks()) {
        if (!commitObjectBoxMark()) {
            return false;
        }
    }
    const At video = selectedVideo();
    const auto shot = shotOf(video);
    if (!shot || video.asset == nullptr || !video.clip->objectRemoval.hasMarks()) {
        setStatus(QStringLiteral("remove"), QStringLiteral("Mark the unwanted object with a box or brush first"), true);
        return false;
    }

    const core::TimeRange reqSpan = clampedRemovalSourceSpan(*video.clip, *video.asset);
    const core::ObjectRemovalSettings settingsSnap = video.clip->objectRemoval;
    const std::filesystem::path mediaPath = shot->original;

    return runJob(
        QStringLiteral("remove-track"),
        QStringLiteral("Following the marked object"),
        [this, shot, mediaPath, reqSpan, settingsSnap](std::stop_token stop) -> Finish {
            auto trackRes = objectRemover_.trackMarks(
                mediaPath,
                reqSpan,
                settingsSnap,
                [this](const ai::ObjectRemovalProgress& p) { reportRemovalProgress(p); },
                stop);
            if (!trackRes) {
                return [this, text = messageOf(trackRes.error()), stopped = trackRes.error().code == core::ErrorCode::Cancelled] {
                    setStatus(QStringLiteral("remove"), text, !stopped);
                };
            }
            const auto sig = core::captureMediaFileSignature(mediaPath);
            return [this, shot, settingsSnap, track = std::move(trackRes.value()), sig]() mutable {
                const At at = find(shot->sequenceId, shot->clip.id);
                if (at.clip == nullptr || at.track->locked || at.clip->source != shot->clip.source ||
                    at.clip->objectRemoval.marks != settingsSnap.marks) {
                    setStatus(QStringLiteral("remove"), QStringLiteral("The clip or marks changed in the meantime. Please try again."), true);
                    return;
                }
                core::ObjectRemovalSettings next = at.clip->objectRemoval;
                next.track = std::move(track);
                next.sourceFileSizeSnapshot = sig.first;
                next.sourceLastWriteTicksSnapshot = sig.second;
                if (projectController_.executeCommand(std::make_unique<core::SetClipSmartVideoCommand>(
                        shot->sequenceId, shot->clip.id, std::move(next), std::string(), "Follow Marked Object"))) {
                    syncObjectMarkOverlay();
                    setStatus(QStringLiteral("remove"),
                              QStringLiteral("Mark followed across the clip. Scrub any frame to inspect or adjust."),
                              false);
                }
            };
        });
}

bool VideoToolsController::previewObjectRemoval(double windowSeconds) {
    return runObjectRemovalInternal(/*previewOnly=*/true, std::clamp(windowSeconds, 0.4, 5.0));
}

bool VideoToolsController::startObjectRemoval() {
    return runObjectRemovalInternal(/*previewOnly=*/false, 0.0);
}

bool VideoToolsController::runObjectRemovalInternal(bool previewOnly, double previewWindowSec) {
    if (busy() || !canEditVideo()) {
        return false;
    }
    if (marking_ == 3 && objectMarkTool_ == 0 && !hasObjectMarks()) {
        if (!commitObjectBoxMark()) {
            return false;
        }
    }
    const At video = selectedVideo();
    const auto shot = shotOf(video);
    if (!shot || video.asset == nullptr || !video.clip->objectRemoval.hasMarks()) {
        setStatus(QStringLiteral("remove"), QStringLiteral("Mark the unwanted object with a box or brush first"), true);
        return false;
    }

    const core::TimeRange fullSpan = clampedRemovalSourceSpan(*video.clip, *video.asset);
    core::TimeRange targetSpan = fullSpan;
    if (previewOnly) {
        const auto localOpt = playheadIn(*video.clip);
        const core::RationalTime centerPts =
            localOpt.has_value() ? video.clip->mapToSourceTime(*localOpt) : fullSpan.start();
        const core::Rational microRate{1000000, 1};
        const double halfWin = previewWindowSec * 0.5;
        const double minSec = fullSpan.start().toSecondsDouble();
        const double maxSec = fullSpan.end().toSecondsDouble();
        const double cSec = std::clamp(centerPts.toSecondsDouble(), minSec, maxSec);
        double s0 = std::max(minSec, cSec - halfWin);
        double s1 = std::min(maxSec, s0 + previewWindowSec);
        s0 = std::max(minSec, s1 - previewWindowSec);
        const core::RationalTime pStart{
            static_cast<std::int64_t>(std::llround(s0 * 1000000.0)), microRate};
        const core::RationalTime pEnd{
            static_cast<std::int64_t>(std::llround(std::max(s0 + 0.04, s1) * 1000000.0)), microRate};
        targetSpan = core::TimeRange{pStart, pEnd - pStart};
    }

    const core::ObjectRemovalSettings initialSettings = video.clip->objectRemoval;
    const std::filesystem::path origPath = shot->original;
    const std::filesystem::path appRoot = projectController_.appDataRoot();
    const std::size_t pieceFrames = objectPieceFrames_;
    setMarking(0);

    const QString jobKey = previewOnly ? QStringLiteral("remove-preview") : QStringLiteral("remove");
    const QString startLabel =
        previewOnly ? QStringLiteral("Building quick preview") : QStringLiteral("Removing object");

    return runJob(
        jobKey,
        startLabel,
        [this, shot, origPath, appRoot, fullSpan, targetSpan, initialSettings, previewOnly, pieceFrames](
            std::stop_token stop) -> Finish {
            core::ObjectRemovalSettings working = initialSettings;
            core::sanitizeObjectRemovalSettings(working);

            bool newlyTracked = false;
            if (working.track.empty()) {
                auto trRes = objectRemover_.trackMarks(
                    origPath,
                    fullSpan,
                    working,
                    [this](const ai::ObjectRemovalProgress& p) {
                        ai::ObjectRemovalProgress scaled = p;
                        scaled.progress01 *= 0.15;
                        reportRemovalProgress(scaled);
                    },
                    stop);
                if (!trRes) {
                    return [this, text = messageOf(trRes.error()), stopped = trRes.error().code == core::ErrorCode::Cancelled] {
                        setStatus(QStringLiteral("remove"), text, !stopped);
                    };
                }
                working.track = std::move(trRes.value());
                newlyTracked = true;
            }

            const std::filesystem::path lamaPath =
                (working.useLamaModel && !appRoot.empty())
                    ? ai::findImageModels(ai::imageModelsDirectory(appRoot)).removal
                    : std::filesystem::path{};

            ai::ObjectRemovalJobRequest req;
            req.sourceMediaPath = origPath;
            req.sourceRange = targetSpan;
            req.settings = working;
            req.lamaModelPath = lamaPath;
            req.maxWorkingHeight = previewOnly ? 720U : 0U;
            req.pieceFrameCount = pieceFrames;

            auto remRes = objectRemover_.run(
                req,
                [this, newlyTracked](const ai::ObjectRemovalProgress& p) {
                    ai::ObjectRemovalProgress scaled = p;
                    if (newlyTracked) {
                        scaled.progress01 = 0.15 + 0.85 * p.progress01;
                    }
                    reportRemovalProgress(scaled);
                },
                stop);

            const auto [srcSize, srcTicks] = core::captureMediaFileSignature(origPath);
            if (!remRes) {
                const bool wasCancelled = remRes.error().code == core::ErrorCode::Cancelled;
                std::size_t savedFrames = 0;
                if (wasCancelled && objectRemovalCache_ && srcSize > 0) {
                    const std::string key = ai::ObjectRemovalCache::computeCacheKey(
                        origPath, srcSize, srcTicks, working, req.maxWorkingHeight, lamaPath);
                    savedFrames =
                        objectRemovalCache_->inspectCoverage(key, srcSize, srcTicks, targetSpan).framesInRange;
                }
                return [this,
                        shot,
                        initialSettings,
                        working,
                        newlyTracked,
                        srcSize,
                        srcTicks,
                        savedFrames,
                        wasCancelled,
                        errText = messageOf(remRes.error())]() mutable {
                    if (wasCancelled && (newlyTracked || savedFrames > 0)) {
                        const At at = find(shot->sequenceId, shot->clip.id);
                        if (at.clip != nullptr && !at.track->locked &&
                            at.clip->source == shot->clip.source &&
                            at.clip->objectRemoval.marks == initialSettings.marks) {
                            core::ObjectRemovalSettings next = at.clip->objectRemoval;
                            next.track = std::move(working.track);
                            if (savedFrames > 0) {
                                next.enabled = true;
                            }
                            next.sourceFileSizeSnapshot = srcSize;
                            next.sourceLastWriteTicksSnapshot = srcTicks;
                            (void)projectController_.executeCommand(
                                std::make_unique<core::SetClipSmartVideoCommand>(
                                    shot->sequenceId,
                                    shot->clip.id,
                                    std::move(next),
                                    std::string(),
                                    "Partial Object Removal"));
                        }
                        playbackController_.requestFrameRefresh();
                        scheduleObjectCacheCheck();
                        setStatus(QStringLiteral("remove"),
                                  savedFrames > 0
                                      ? QStringLiteral("Paused after %1 frames. Click Continue to finish.")
                                            .arg(savedFrames)
                                      : QStringLiteral("Stopped"),
                                  false);
                        return;
                    }
                    scheduleObjectCacheCheck();
                    setStatus(QStringLiteral("remove"), errText, !wasCancelled);
                };
            }

            return [this,
                    shot,
                    initialSettings,
                    done = std::move(remRes.value()),
                    previewOnly]() mutable {
                const At at = find(shot->sequenceId, shot->clip.id);
                if (at.clip == nullptr || at.track->locked || at.clip->source != shot->clip.source ||
                    at.clip->objectRemoval.marks != initialSettings.marks) {
                    setStatus(QStringLiteral("remove"),
                              QStringLiteral("The clip changed in the meantime. Please try again."),
                              true);
                    return;
                }
                core::ObjectRemovalSettings next = at.clip->objectRemoval;
                next.enabled = true;
                next.track = std::move(done.resolvedTrack);
                next.sourceFileSizeSnapshot = done.sourceFileSize;
                next.sourceLastWriteTicksSnapshot = done.sourceLastWriteTicks;
                if (!projectController_.executeCommand(
                        std::make_unique<core::SetClipSmartVideoCommand>(
                            shot->sequenceId,
                            shot->clip.id,
                            std::move(next),
                            std::string(),
                            previewOnly ? "Preview Object Removal" : "Remove Object"))) {
                    playbackController_.requestFrameRefresh();
                } else {
                    playbackController_.requestFrameRefresh();
                }
                scheduleObjectCacheCheck();
                if (previewOnly) {
                    setStatus(QStringLiteral("remove"),
                              QStringLiteral("Quick preview ready (%1 frames). Run Remove Object for the full clip.")
                                  .arg(done.totalFrames),
                              false);
                } else if (done.resumedFromCacheFrames > 0 && done.newlyProcessedFrames > 0) {
                    setStatus(QStringLiteral("remove"),
                              QStringLiteral("Object removed (%1 frames reused, %2 finished).")
                                  .arg(done.resumedFromCacheFrames)
                                  .arg(done.newlyProcessedFrames),
                              false);
                } else {
                    setStatus(QStringLiteral("remove"),
                              QStringLiteral("Object removed (%1 frames).").arg(done.totalFrames),
                              false);
                }
            };
        });
}

void VideoToolsController::reportRemovalProgress(const ai::ObjectRemovalProgress& prog) {
    QMetaObject::invokeMethod(
        this,
        [this, prog] {
            if (!busy() || discardResult_) {
                return;
            }
            progress_ = std::clamp(prog.progress01, 0.0, 1.0);
            remainingTimeText_ = prog.pausedForPlayback ? QString() : formatEtaText(prog.remainingSeconds);
            if (prog.pausedForPlayback) {
                statusText_ = QStringLiteral("Waiting while the timeline plays");
            } else if (prog.totalFrames > 0 && prog.completedFrames > 0) {
                statusText_ = QStringLiteral("%1 (%2 / %3 frames)")
                                  .arg(jobText_)
                                  .arg(prog.completedFrames)
                                  .arg(prog.totalFrames);
            } else {
                statusText_ = QStringLiteral("%1 (%2%)")
                                  .arg(jobText_)
                                  .arg(static_cast<int>(progress_ * 100.0));
            }
            Q_EMIT statusChanged();
        },
        Qt::QueuedConnection);
}

// ---- Face retouch, body retouch & makeup --------------------------------------------------------

namespace {

[[nodiscard]] QString colorToHex(core::ColorRGBA c) {
    const QColor qc = QColor::fromRgbF(std::clamp(c.r, 0.0f, 1.0f),
                                       std::clamp(c.g, 0.0f, 1.0f),
                                       std::clamp(c.b, 0.0f, 1.0f));
    return qc.name(QColor::HexRgb).toUpper();
}

[[nodiscard]] std::optional<core::ColorRGBA> hexToColor(const QString& hex) {
    const QColor qc(hex);
    if (!qc.isValid()) {
        return std::nullopt;
    }
    return core::ColorRGBA{
        static_cast<float>(qc.redF()),
        static_cast<float>(qc.greenF()),
        static_cast<float>(qc.blueF()),
        1.0f,
    };
}

} // namespace

bool VideoToolsController::changeBeauty(const char* what,
                                        const char* mergeKey,
                                        const std::function<void(core::VideoBeautySettings&)>& change) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked) {
        return false;
    }
    core::VideoBeautySettings next = at.clip->beauty;
    change(next);
    core::sanitizeVideoBeautySettings(next);
    if (next == at.clip->beauty) {
        return false;
    }
    const std::string key = (mergeKey != nullptr && mergeKey[0] != '\0')
                                ? std::string(mergeKey) + "." + std::to_string(adjustSerial_)
                                : std::string();
    const bool ok = projectController_.executeCommand(
        std::make_unique<core::SetClipSmartVideoCommand>(
            at.sequence->id, at.clip->id, std::move(next), key, what));
    if (ok) {
        playbackController_.requestFrameRefresh();
    }
    return ok;
}

bool VideoToolsController::beautyEnabled() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->beauty.enabled;
}

void VideoToolsController::setBeautyEnabled(bool on) {
    (void)changeBeauty(on ? "Enable Retouch & Makeup" : "Disable Retouch & Makeup",
                       "",
                       [on](auto& b) { b.enabled = on; });
}

bool VideoToolsController::beautyHasTracks() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->beauty.hasTracks();
}

bool VideoToolsController::beautyIsIdentity() const {
    const At at = selectedVideo();
    return at.clip == nullptr || at.clip->beauty.isIdentity();
}

QVariantList VideoToolsController::beautyFaceOptions() const {
    QVariantList out;
    out.push_back(QVariantMap{{QStringLiteral("id"), -1}, {QStringLiteral("label"), QStringLiteral("All Faces")}});
    const At at = selectedVideo();
    if (at.clip == nullptr) {
        return out;
    }
    for (const core::TrackedFaceTrack& track : at.clip->beauty.tracks) {
        if (track.samples.empty()) {
            continue;
        }
        const QString label = track.label.empty()
                                  ? QStringLiteral("Face %1").arg(track.id + 1)
                                  : QString::fromStdString(track.label);
        out.push_back(QVariantMap{{QStringLiteral("id"), track.id}, {QStringLiteral("label"), label}});
    }
    return out;
}

int VideoToolsController::beautyTargetFaceId() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.targetFaceId : -1;
}

void VideoToolsController::setBeautyTargetFaceId(int faceId) {
    (void)changeBeauty("Choose Retouch Face",
                       "",
                       [faceId](auto& b) { b.targetFaceId = faceId < 0 ? -1 : faceId; });
}

bool VideoToolsController::beautyBodyAvailable() const {
    const At at = selectedVideo();
    return at.clip == nullptr || at.clip->beauty.bodyAvailable;
}

QString VideoToolsController::beautyBodyUnavailableReason() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? QString::fromStdString(at.clip->beauty.bodyUnavailableReason) : QString();
}

double VideoToolsController::faceSmooth() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.smooth : 0.0;
}
void VideoToolsController::setFaceSmooth(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Smooth Skin", "beauty.face.smooth", [v](auto& b) { b.face.smooth = v; });
}

double VideoToolsController::faceEvenTone() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.evenTone : 0.0;
}
void VideoToolsController::setFaceEvenTone(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Even Skin Tone", "beauty.face.evenTone", [v](auto& b) { b.face.evenTone = v; });
}

double VideoToolsController::faceBrighten() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.brighten : 0.0;
}
void VideoToolsController::setFaceBrighten(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Brighten Skin", "beauty.face.brighten", [v](auto& b) { b.face.brighten = v; });
}

double VideoToolsController::faceDarkCircles() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.darkCircles : 0.0;
}
void VideoToolsController::setFaceDarkCircles(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Reduce Dark Circles", "beauty.face.darkCircles", [v](auto& b) { b.darkCircles = v; });
}

double VideoToolsController::faceBrightenEyes() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.brightenEyes : 0.0;
}
void VideoToolsController::setFaceBrightenEyes(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Brighten Eyes", "beauty.face.brightenEyes", [v](auto& b) { b.face.brightenEyes = v; });
}

double VideoToolsController::faceWhitenTeeth() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.whitenTeeth : 0.0;
}
void VideoToolsController::setFaceWhitenTeeth(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Whiten Teeth", "beauty.face.whitenTeeth", [v](auto& b) { b.face.whitenTeeth = v; });
}

double VideoToolsController::faceSlimFace() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.slimFace : 0.0;
}
void VideoToolsController::setFaceSlimFace(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Slim Face", "beauty.face.slimFace", [v](auto& b) { b.face.slimFace = v; });
}

double VideoToolsController::faceEnlargeEyes() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.face.enlargeEyes : 0.0;
}
void VideoToolsController::setFaceEnlargeEyes(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Eye Size", "beauty.face.enlargeEyes", [v](auto& b) { b.face.enlargeEyes = v; });
}

double VideoToolsController::faceNoseSize() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.noseSize : 0.0;
}
void VideoToolsController::setFaceNoseSize(double value) {
    const auto v = static_cast<float>(std::clamp(value, -1.0, 1.0));
    (void)changeBeauty("Nose Size", "beauty.face.noseSize", [v](auto& b) { b.noseSize = v; });
}

QVariantList VideoToolsController::makeupPresets() const {
    QVariantList out;
    for (const core::MakeupPresetSpec& p : core::builtInMakeupPresets()) {
        out.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromUtf8(p.id)},
            {QStringLiteral("name"), QString::fromUtf8(p.name)},
        });
    }
    return out;
}

QString VideoToolsController::makeupPresetId() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? QString::fromStdString(at.clip->beauty.makeup.presetId) : QString();
}

bool VideoToolsController::applyMakeupPreset(const QString& presetId) {
    const core::MakeupPresetSpec* preset = core::findMakeupPreset(presetId.toStdString());
    if (preset == nullptr) {
        return false;
    }
    return changeBeauty("Apply Makeup Look", "", [preset](auto& b) {
        b.makeup = preset->settings;
    });
}

QString VideoToolsController::lipstickColor() const {
    const At at = selectedVideo();
    return colorToHex(at.clip != nullptr ? at.clip->beauty.makeup.lipstickColor
                                         : core::VideoMakeupSettings{}.lipstickColor);
}
void VideoToolsController::setLipstickColor(const QString& hex) {
    const auto c = hexToColor(hex);
    if (!c) return;
    (void)changeBeauty("Lipstick Color", "beauty.makeup.lipColor", [c](auto& b) {
        b.makeup.lipstickColor = *c;
        b.makeup.presetId.clear();
    });
}
double VideoToolsController::lipstickStrength() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.makeup.lipstickStrength : 0.0;
}
void VideoToolsController::setLipstickStrength(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Lipstick", "beauty.makeup.lip", [v](auto& b) {
        b.makeup.lipstickStrength = v;
        b.makeup.presetId.clear();
    });
}

QString VideoToolsController::blushColor() const {
    const At at = selectedVideo();
    return colorToHex(at.clip != nullptr ? at.clip->beauty.makeup.blushColor
                                         : core::VideoMakeupSettings{}.blushColor);
}
void VideoToolsController::setBlushColor(const QString& hex) {
    const auto c = hexToColor(hex);
    if (!c) return;
    (void)changeBeauty("Blush Color", "beauty.makeup.blushColor", [c](auto& b) {
        b.makeup.blushColor = *c;
        b.makeup.presetId.clear();
    });
}
double VideoToolsController::blushStrength() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.makeup.blushStrength : 0.0;
}
void VideoToolsController::setBlushStrength(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Blush", "beauty.makeup.blush", [v](auto& b) {
        b.makeup.blushStrength = v;
        b.makeup.presetId.clear();
    });
}

QString VideoToolsController::eyeShadowColor() const {
    const At at = selectedVideo();
    return colorToHex(at.clip != nullptr ? at.clip->beauty.makeup.eyeShadowColor
                                         : core::VideoMakeupSettings{}.eyeShadowColor);
}
void VideoToolsController::setEyeShadowColor(const QString& hex) {
    const auto c = hexToColor(hex);
    if (!c) return;
    (void)changeBeauty("Eye Shadow Color", "beauty.makeup.shadowColor", [c](auto& b) {
        b.makeup.eyeShadowColor = *c;
        b.makeup.presetId.clear();
    });
}
double VideoToolsController::eyeShadowStrength() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.makeup.eyeShadowStrength : 0.0;
}
void VideoToolsController::setEyeShadowStrength(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Eye Shadow", "beauty.makeup.shadow", [v](auto& b) {
        b.makeup.eyeShadowStrength = v;
        b.makeup.presetId.clear();
    });
}

QString VideoToolsController::eyebrowColor() const {
    const At at = selectedVideo();
    return colorToHex(at.clip != nullptr ? at.clip->beauty.makeup.eyebrowColor
                                         : core::VideoMakeupSettings{}.eyebrowColor);
}
void VideoToolsController::setEyebrowColor(const QString& hex) {
    const auto c = hexToColor(hex);
    if (!c) return;
    (void)changeBeauty("Eyebrow Color", "beauty.makeup.browColor", [c](auto& b) {
        b.makeup.eyebrowColor = *c;
        b.makeup.presetId.clear();
    });
}
double VideoToolsController::eyebrowStrength() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.makeup.eyebrowStrength : 0.0;
}
void VideoToolsController::setEyebrowStrength(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeBeauty("Eyebrows", "beauty.makeup.brow", [v](auto& b) {
        b.makeup.eyebrowStrength = v;
        b.makeup.presetId.clear();
    });
}

double VideoToolsController::bodySlim() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.body.slim : 0.0;
}
void VideoToolsController::setBodySlim(double value) {
    const auto v = static_cast<float>(std::clamp(value, -1.0, 1.0));
    (void)changeBeauty("Slim Body", "beauty.body.slim", [v](auto& b) { b.body.slim = v; });
}

double VideoToolsController::bodyWaist() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.body.waist : 0.0;
}
void VideoToolsController::setBodyWaist(double value) {
    const auto v = static_cast<float>(std::clamp(value, -1.0, 1.0));
    (void)changeBeauty("Slim Waist", "beauty.body.waist", [v](auto& b) { b.body.waist = v; });
}

double VideoToolsController::bodyLegs() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.body.legs : 0.0;
}
void VideoToolsController::setBodyLegs(double value) {
    const auto v = static_cast<float>(std::clamp(value, -1.0, 1.0));
    (void)changeBeauty("Longer Legs", "beauty.body.legs", [v](auto& b) { b.body.legs = v; });
}

double VideoToolsController::bodyShoulders() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->beauty.body.shoulders : 0.0;
}
void VideoToolsController::setBodyShoulders(double value) {
    const auto v = static_cast<float>(std::clamp(value, -1.0, 1.0));
    (void)changeBeauty("Shoulders", "beauty.body.shoulders", [v](auto& b) { b.body.shoulders = v; });
}

bool VideoToolsController::analyzeFacesForBeauty() {
    const At video = selectedVideo();
    const auto shot = shotOf(video);
    if (busy() || !shot || video.asset == nullptr) {
        return false;
    }
    const core::TimeRange span = clampedRemovalSourceSpan(*video.clip, *video.asset);
    const int rot = shot->video.rotationDegrees;
    const std::filesystem::path file = shot->file;
    const std::filesystem::path original = shot->original;
    return runJob(
        QStringLiteral("beauty"),
        QStringLiteral("Finding and following faces"),
        [this, shot, file, original, span, rot](std::stop_token stop) -> Finish {
            std::unique_ptr<ai::IFaceFinder> finder = makeFaceFinder_ ? makeFaceFinder_() : nullptr;
            if (!finder) {
                return [this] {
                    setStatus(QStringLiteral("beauty"),
                              QStringLiteral("No face detector is available on this system."),
                              true);
                };
            }
            auto res = faceAnalyzer_.analyzeClip(
                file,
                span,
                rot,
                finder.get(),
                [this](const ai::SmartVideoProgress& p) { report(p.progress01, p.pausedForPlayback); },
                stop);
            if (!res) {
                return [this,
                        text = messageOf(res.error()),
                        stopped = res.error().code == core::ErrorCode::Cancelled] {
                    setStatus(QStringLiteral("beauty"), text, !stopped);
                };
            }
            const auto sig = core::captureMediaFileSignature(original);
            return [this, shot, out = std::move(res.value()), sig]() mutable {
                const At at = find(shot->sequenceId, shot->clip.id);
                if (at.clip == nullptr || at.track->locked || at.clip->source != shot->clip.source) {
                    setStatus(QStringLiteral("beauty"),
                              QStringLiteral("The clip changed in the meantime. Please try again."),
                              true);
                    return;
                }
                core::VideoBeautySettings next = at.clip->beauty;
                next.tracks = std::move(out.tracks);
                next.bodyAvailable = out.bodyAvailable;
                next.bodyUnavailableReason = std::move(out.bodyUnavailableReason);
                next.sourceFileSizeSnapshot = sig.first;
                next.sourceLastWriteTicksSnapshot = sig.second;
                if (next.targetFaceId >= 0) {
                    const bool exists = std::any_of(
                        next.tracks.begin(), next.tracks.end(), [&](const auto& t) {
                            return t.id == next.targetFaceId;
                        });
                    if (!exists) {
                        next.targetFaceId = -1;
                    }
                }
                const std::size_t count = next.tracks.size();
                if (projectController_.executeCommand(std::make_unique<core::SetClipSmartVideoCommand>(
                        shot->sequenceId,
                        shot->clip.id,
                        std::move(next),
                        std::string(),
                        "Find & Follow Faces"))) {
                    playbackController_.requestFrameRefresh();
                    setStatus(QStringLiteral("beauty"),
                              count == 1U
                                  ? QStringLiteral("1 face followed across the clip.")
                                  : QStringLiteral("%1 faces followed across the clip.").arg(count),
                              false);
                }
            };
        });
}

bool VideoToolsController::resetBeauty() {
    return changeBeauty("Reset Retouch & Makeup", "", [](auto& b) {
        b.face = core::FaceRetouch{};
        b.darkCircles = 0.0f;
        b.noseSize = 0.0f;
        b.makeup = core::VideoMakeupSettings{};
        b.body = core::BodyRetouch{};
    });
}

bool VideoToolsController::clearBeautyTracks() {
    return changeBeauty("Clear Face Tracks", "", [](auto& b) {
        b.tracks.clear();
        b.targetFaceId = -1;
        b.bodyAvailable = true;
        b.bodyUnavailableReason.clear();
        b.sourceFileSizeSnapshot = 0;
        b.sourceLastWriteTicksSnapshot = 0;
    });
}

// ---- GPU Relighting -----------------------------------------------------------------------------

namespace {

constexpr double kRelightKfSnapSec = 0.005;

template <typename T>
[[nodiscard]] bool hasKeyframeNear(const core::AnimatableProperty<T>& prop,
                                   const core::RationalTime& localTime) {
    const double target = localTime.toSecondsDouble();
    for (const auto& kf : prop.keyframes()) {
        if (std::abs(kf.time.toSecondsDouble() - target) <= kRelightKfSnapSec) {
            return true;
        }
    }
    return false;
}

template <typename T>
void setAnimatableValueAt(core::AnimatableProperty<T>& prop,
                          const core::RationalTime& localTime,
                          T value) {
    if (!prop.isAnimated()) {
        prop.setStaticValue(std::move(value));
        return;
    }
    const double target = localTime.toSecondsDouble();
    std::vector<core::Keyframe<T>> kfs = prop.keyframes();
    for (auto& kf : kfs) {
        if (std::abs(kf.time.toSecondsDouble() - target) <= kRelightKfSnapSec) {
            kf.value = std::move(value);
            prop.setKeyframes(std::move(kfs));
            return;
        }
    }
    core::Keyframe<T> created;
    created.time = localTime;
    created.value = std::move(value);
    created.interpolation = core::InterpolationMode::Linear;
    prop.upsertKeyframe(std::move(created));
}

template <typename T>
void toggleKeyframeAt(core::AnimatableProperty<T>& prop,
                      const core::RationalTime& localTime) {
    const double target = localTime.toSecondsDouble();
    std::vector<core::Keyframe<T>> kfs = prop.keyframes();
    const auto it = std::find_if(kfs.begin(), kfs.end(), [&](const auto& kf) {
        return std::abs(kf.time.toSecondsDouble() - target) <= kRelightKfSnapSec;
    });
    if (it != kfs.end()) {
        const T fallback = it->value;
        kfs.erase(it);
        prop.setKeyframes(std::move(kfs));
        if (!prop.isAnimated()) {
            prop.setStaticValue(fallback);
        }
        return;
    }
    core::Keyframe<T> created;
    created.time = localTime;
    created.value = prop.evaluate(localTime);
    created.interpolation = core::InterpolationMode::Linear;
    prop.upsertKeyframe(std::move(created));
}

} // namespace

bool VideoToolsController::changeRelight(
    const char* what,
    const char* mergeKey,
    const std::function<void(core::VideoRelightSettings&, const core::RationalTime&)>& change) {
    const At at = selectedVideo();
    if (at.clip == nullptr || at.track->locked) {
        return false;
    }
    const core::RationalTime local = playheadIn(*at.clip).value_or(core::RationalTime{0, at.clip->duration.rate()});
    core::VideoRelightSettings next = at.clip->relight;
    change(next, local);
    core::sanitizeVideoRelightSettings(next);
    if (next == at.clip->relight) {
        return false;
    }
    const std::string key = (mergeKey != nullptr && mergeKey[0] != '\0')
                                ? std::string(mergeKey) + "." + std::to_string(adjustSerial_)
                                : std::string();
    const bool ok = projectController_.executeCommand(
        std::make_unique<core::SetClipSmartVideoCommand>(
            at.sequence->id, at.clip->id, std::move(next), key, what));
    if (ok) {
        playbackController_.requestFrameRefresh();
    }
    return ok;
}

bool VideoToolsController::relightEnabled() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->relight.enabled;
}
void VideoToolsController::setRelightEnabled(bool on) {
    (void)changeRelight(on ? "Enable Relight" : "Disable Relight", "", [on](auto& r, const auto&) {
        r.enabled = on;
    });
}

bool VideoToolsController::relightIsIdentity() const {
    const At at = selectedVideo();
    return at.clip == nullptr || at.clip->relight.isIdentity();
}

bool VideoToolsController::relightHasMatte() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->backgroundRemoval.enabled &&
           !at.clip->backgroundRemoval.matteCacheKey.empty();
}

double VideoToolsController::relightStrength() const {
    const At at = selectedVideo();
    if (at.clip == nullptr) return 0.0;
    const core::RationalTime local = playheadIn(*at.clip).value_or(core::RationalTime{0, at.clip->duration.rate()});
    return at.clip->relight.strength.evaluate(local);
}
void VideoToolsController::setRelightStrength(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeRelight("Relight Strength", "relight.strength", [v](auto& r, const auto& t) {
        setAnimatableValueAt(r.strength, t, v);
    });
}
bool VideoToolsController::relightHasStrengthKeyframes() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->relight.strength.isAnimated();
}
bool VideoToolsController::relightAtStrengthKeyframe() const {
    const At at = selectedVideo();
    if (at.clip == nullptr) return false;
    const auto local = playheadIn(*at.clip);
    return local.has_value() && hasKeyframeNear(at.clip->relight.strength, *local);
}
bool VideoToolsController::toggleRelightStrengthKeyframe() {
    return changeRelight("Toggle Relight Strength Keyframe", "", [](auto& r, const auto& t) {
        toggleKeyframeAt(r.strength, t);
    });
}

double VideoToolsController::relightPosX() const {
    const At at = selectedVideo();
    if (at.clip == nullptr) return 0.5;
    const core::RationalTime local = playheadIn(*at.clip).value_or(core::RationalTime{0, at.clip->duration.rate()});
    return at.clip->relight.position.evaluate(local).x;
}
void VideoToolsController::setRelightPosX(double value) {
    const auto x = static_cast<float>(std::clamp(value, -0.5, 1.5));
    (void)changeRelight("Relight Position", "relight.pos", [x](auto& r, const auto& t) {
        core::Vec2 cur = r.position.evaluate(t);
        cur.x = x;
        setAnimatableValueAt(r.position, t, cur);
    });
}
double VideoToolsController::relightPosY() const {
    const At at = selectedVideo();
    if (at.clip == nullptr) return 0.3;
    const core::RationalTime local = playheadIn(*at.clip).value_or(core::RationalTime{0, at.clip->duration.rate()});
    return at.clip->relight.position.evaluate(local).y;
}
void VideoToolsController::setRelightPosY(double value) {
    const auto y = static_cast<float>(std::clamp(value, -0.5, 1.5));
    (void)changeRelight("Relight Position", "relight.pos", [y](auto& r, const auto& t) {
        core::Vec2 cur = r.position.evaluate(t);
        cur.y = y;
        setAnimatableValueAt(r.position, t, cur);
    });
}
void VideoToolsController::setRelightPosition(double x, double y) {
    const core::Vec2 p{
        static_cast<float>(std::clamp(x, -0.5, 1.5)),
        static_cast<float>(std::clamp(y, -0.5, 1.5)),
    };
    (void)changeRelight("Relight Position", "relight.pos", [p](auto& r, const auto& t) {
        setAnimatableValueAt(r.position, t, p);
    });
}
bool VideoToolsController::relightHasPositionKeyframes() const {
    const At at = selectedVideo();
    return at.clip != nullptr && at.clip->relight.position.isAnimated();
}
bool VideoToolsController::relightAtPositionKeyframe() const {
    const At at = selectedVideo();
    if (at.clip == nullptr) return false;
    const auto local = playheadIn(*at.clip);
    return local.has_value() && hasKeyframeNear(at.clip->relight.position, *local);
}
bool VideoToolsController::toggleRelightPositionKeyframe() {
    return changeRelight("Toggle Relight Position Keyframe", "", [](auto& r, const auto& t) {
        toggleKeyframeAt(r.position, t);
    });
}

QString VideoToolsController::relightColor() const {
    const At at = selectedVideo();
    return colorToHex(at.clip != nullptr ? at.clip->relight.color
                                         : core::VideoRelightSettings{}.color);
}
void VideoToolsController::setRelightColor(const QString& hex) {
    const auto c = hexToColor(hex);
    if (!c) return;
    (void)changeRelight("Relight Color", "relight.color", [c](auto& r, const auto&) {
        r.color = *c;
    });
}

double VideoToolsController::relightSize() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->relight.size : 0.45;
}
void VideoToolsController::setRelightSize(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.05, 2.0));
    (void)changeRelight("Relight Size", "relight.size", [v](auto& r, const auto&) {
        r.size = v;
    });
}

double VideoToolsController::relightSoftness() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->relight.softness : 0.65;
}
void VideoToolsController::setRelightSoftness(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeRelight("Relight Softness", "relight.softness", [v](auto& r, const auto&) {
        r.softness = v;
    });
}

double VideoToolsController::relightAmbient() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->relight.ambient : 0.65;
}
void VideoToolsController::setRelightAmbient(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.5));
    (void)changeRelight("Relight Ambient", "relight.ambient", [v](auto& r, const auto&) {
        r.ambient = v;
    });
}

double VideoToolsController::relightSubjectBoost() const {
    const At at = selectedVideo();
    return at.clip != nullptr ? at.clip->relight.subjectBoost : 0.70;
}
void VideoToolsController::setRelightSubjectBoost(double value) {
    const auto v = static_cast<float>(std::clamp(value, 0.0, 1.0));
    (void)changeRelight("Relight Subject Priority", "relight.subjectBoost", [v](auto& r, const auto&) {
        r.subjectBoost = v;
    });
}

bool VideoToolsController::resetRelight() {
    return changeRelight("Reset Relight", "", [](auto& r, const auto&) {
        r = core::VideoRelightSettings{};
    });
}

// ---- The worker ---------------------------------------------------------------------------------

bool VideoToolsController::runJob(const QString& name, const QString& text, std::function<Finish(std::stop_token)> work) {
    if (busy() || shutDown_) {
        return false;
    }
    job_ = name;
    jobText_ = text;
    progress_ = 0.0;
    remainingTimeText_.clear();
    statusText_ = text;
    statusFor_ = name;
    statusIsError_ = false;
    Q_EMIT statusChanged();
    Q_EMIT stateChanged();
    // The previous thread has handed over its result, so this does not wait for work.
    // `shutdown` joins the thread, so `this` outlives it.
    worker_ = std::jthread([this, work = std::move(work)](std::stop_token stop) {
        Finish finish = work(stop);
        QMetaObject::invokeMethod(
            this,
            [this, finish = std::move(finish)]() mutable {
                if (shutDown_) {
                    return;
                }
                job_.clear();
                remainingTimeText_.clear();
                if (std::exchange(discardResult_, false)) { // It belongs to a project that was closed
                    setStatus({}, {}, false);
                } else {
                    finish();
                }
                Q_EMIT statusChanged();
                Q_EMIT stateChanged();
            },
            Qt::QueuedConnection);
    });
    return true;
}

void VideoToolsController::report(double progress, bool paused) {
    QMetaObject::invokeMethod(
        this,
        [this, progress, paused] {
            if (!busy() || discardResult_) {
                return;
            }
            progress_ = std::clamp(progress, 0.0, 1.0);
            statusText_ = paused ? QStringLiteral("Waiting while the timeline plays")
                                 : QStringLiteral("%1 (%2%)").arg(jobText_).arg(static_cast<int>(progress_ * 100.0));
            Q_EMIT statusChanged();
        },
        Qt::QueuedConnection);
}

void VideoToolsController::cancel() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void VideoToolsController::setStatus(const QString& what, const QString& text, bool isError) {
    if (statusFor_ != what || statusText_ != text || statusIsError_ != isError) {
        statusFor_ = what;
        statusText_ = text;
        statusIsError_ = isError;
        Q_EMIT statusChanged();
    }
}

} // namespace cutpro::app
