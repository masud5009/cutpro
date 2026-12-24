#include "controllers/video_tools_controller.h"

#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/clip_placement.h>
#include <cutpro/core/timeline/audio_ops.h>

#include <QMetaObject>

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
      makeFaceFinder_([] { return ai::makeSystemFaceFinder(); }) {
    connect(&playbackController_, &PlaybackController::playbackStateChanged, this, [this](bool playing) {
        analyzer_.setPlaybackActive(playing);
        tracker_.setPlaybackActive(playing);
    });
    connect(&playbackController_, &PlaybackController::playheadChanged, this, [this] {
        if (marking_ != 0 && markedVideo().clip == nullptr) {
            setMarking(0);
        }
        if (showFollow()) {
            Q_EMIT stateChanged(); // Whether there is a video behind it
        }
    });
    connect(&timelineController_, &TimelineController::selectionChanged, this, &VideoToolsController::refresh);
    connect(&projectController_, &ProjectController::projectMutated, this, &VideoToolsController::refresh);
    connect(&projectController_, &ProjectController::projectReset, this, [this] {
        discardResult_ = busy();
        cancel();
        lastFollow_.reset();
        faces_.reset();
        setStatus({}, {}, false);
        refresh();
    });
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
    }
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
    return marking_ == 2 && video.clip != nullptr && playheadIn(*video.clip).has_value() ? video : At{};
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
        Q_EMIT markingChanged();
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

// ---- The worker ---------------------------------------------------------------------------------

bool VideoToolsController::runJob(const QString& name, const QString& text, std::function<Finish(std::stop_token)> work) {
    if (busy() || shutDown_) {
        return false;
    }
    job_ = name;
    jobText_ = text;
    progress_ = 0.0;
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
