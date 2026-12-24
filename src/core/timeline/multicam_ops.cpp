#include <cutpro/core/timeline/multicam_ops.h>

#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/clip_edit_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace cutpro::core {

namespace {

constexpr std::string_view kSoundTrackName = "Multicam Sound";

[[nodiscard]] const MediaAsset* angleAsset(const Project& project, const MulticamGroup& group, std::size_t angle) {
    if (angle >= group.angles.size()) {
        return nullptr;
    }
    const auto it = project.assets.find(group.angles[angle].assetId);
    return it != project.assets.end() ? &it->second : nullptr;
}

[[nodiscard]] bool isCamera(const MediaAsset* a) {
    return a != nullptr && a->kind != MediaKind::Image && a->duration.value() > 0 &&
           (a->video.has_value() || a->kind == MediaKind::Video || a->kind == MediaKind::VideoAudio);
}
[[nodiscard]] bool isRecorder(const MediaAsset* a) {
    return a != nullptr && a->duration.value() > 0 &&
           (a->audio.has_value() || a->kind == MediaKind::Audio || a->kind == MediaKind::VideoAudio);
}

// Frames of the shared clock that an angle covers: [first, last)
struct Coverage {
    std::int64_t first = 0;
    std::int64_t last = 0;
    [[nodiscard]] bool has(std::int64_t frame) const noexcept { return frame >= first && frame < last; }
};

[[nodiscard]] Coverage coverageOf(const MediaAsset& asset, const MulticamAngle& angle, const Rational& fps) {
    const std::int64_t first = angle.syncStart.rescaledTo(fps).value();
    return {first, first + asset.duration.rescaledTo(fps, RoundingMode::Floor).value()};
}

[[nodiscard]] TrackId uniqueTrackId(const Sequence& seq, const char* prefix) {
    for (std::size_t n = 1;; ++n) {
        const TrackId candidate{prefix + std::to_string(n)};
        if (std::none_of(seq.tracks.begin(), seq.tracks.end(), [&](const Track& t) { return t.id == candidate; })) {
            return candidate;
        }
    }
}

// The first unlocked video track with room in the whole range, or a new one on top.
[[nodiscard]] TrackId videoTrackWithRoom(Sequence& seq, const TimeRange& range) {
    std::size_t insertAt = 0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < seq.tracks.size(); ++i) {
        const Track& t = seq.tracks[i];
        if (t.type != TrackType::Video) {
            continue;
        }
        insertAt = i + 1U;
        ++count;
        if (!t.locked && std::none_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) {
                return c.timelineRange().overlaps(range);
            })) {
            return t.id;
        }
    }
    Track track;
    track.id = uniqueTrackId(seq, "v");
    track.name = "V" + std::to_string(count + 1U) + "  •  Multicam";
    track.type = TrackType::Video;
    const TrackId id = track.id;
    seq.tracks.insert(seq.tracks.begin() + static_cast<std::ptrdiff_t>(insertAt), std::move(track));
    return id;
}

[[nodiscard]] LinkGroupId uniqueLink(const Sequence& seq, std::size_t& counter) {
    for (;;) {
        LinkGroupId candidate{"link_mc_" + std::to_string(++counter)};
        if (findClipsInLinkGroup(seq, candidate).empty()) {
            return candidate;
        }
    }
}

// Points a clip at the same moment of another angle. The caller has checked the coverage.
void showAngle(Clip& c, const MulticamGroup& group, const MediaAsset& asset, std::uint32_t angle, const Rational& fps) {
    const std::int64_t shift = group.angles[c.multicam->angle].syncStart.rescaledTo(fps).value() -
                               group.angles[angle].syncStart.rescaledTo(fps).value();
    const RationalTime delta{shift, fps};
    c.source = MediaClipSource{asset.id};
    c.sourceIn = (c.sourceIn + delta).rescaledTo(fps);
    if (c.timeRemap.frozenSourceTime.has_value()) {
        c.timeRemap.frozenSourceTime = (*c.timeRemap.frozenSourceTime + delta).rescaledTo(fps);
    }
    c.multicam->angle = angle;
    c.name = group.angles[angle].name;
    (void)clearMediaMeasurements(c);
}

// Shows a piece `shift` frames later without moving it. Where its recording has no picture for the
// piece any more, the piece gets shorter and the one next to it fills the gap if it can. False if
// the piece does not play at normal speed, or nothing of it would be left.
[[nodiscard]] bool shiftPiece(const Project& project,
                              const MulticamGroup& group,
                              Track& track,
                              std::size_t index,
                              std::int64_t shift,
                              std::int64_t end,
                              const Rational& fps) {
    Clip& c = track.clips[index];
    const auto frames = [&](const RationalTime& t) { return t.rescaledTo(fps).value(); };
    const std::int64_t length = frames(c.duration);
    if (c.timeRemap.reverse || c.timeRemap.isFreezeFrame() ||
        frames(c.timeRemap.effectiveSourceSpan(c.duration)) != length) {
        return false;
    }
    const std::int64_t in = frames(c.sourceIn) - shift;
    const std::int64_t head = std::max<std::int64_t>(0, -in);
    const std::int64_t tail = std::max<std::int64_t>(0, in + length - end);
    if (length - head - tail < 1) {
        return false;
    }
    const std::int64_t start = frames(c.timelineStart);
    const auto isNeighbor = [&](const Clip& n) {
        return n.multicam.has_value() && n.multicam->groupId == group.id && !n.timeRemap.reverse &&
               !n.timeRemap.isFreezeFrame() &&
               frames(n.timeRemap.effectiveSourceSpan(n.duration)) == frames(n.duration);
    };
    if (head > 0 && index > 0) {
        Clip& n = track.clips[index - 1U];
        const MediaAsset* media = isNeighbor(n) ? angleAsset(project, group, n.multicam->angle) : nullptr;
        if (media != nullptr && frames(n.timelineStart) + frames(n.duration) == start &&
            frames(n.sourceIn) + frames(n.duration) + head <=
                media->duration.rescaledTo(fps, RoundingMode::Floor).value()) {
            n.duration = RationalTime{frames(n.duration) + head, fps};
        }
    }
    if (tail > 0 && index + 1U < track.clips.size()) {
        Clip& n = track.clips[index + 1U];
        if (isNeighbor(n) && frames(n.timelineStart) == start + length && frames(n.sourceIn) >= tail) {
            n.timelineStart = RationalTime{start + length - tail, fps};
            n.sourceIn = RationalTime{frames(n.sourceIn) - tail, fps};
            n.duration = RationalTime{frames(n.duration) + tail, fps};
        }
    }
    c.timelineStart = RationalTime{start + head, fps};
    c.sourceIn = RationalTime{in + head, fps};
    c.duration = RationalTime{length - head - tail, fps};
    return true;
}

} // namespace

const MulticamGroup* findMulticam(const Project& project, const MulticamId& id) noexcept {
    for (const MulticamGroup& g : project.multicams) {
        if (g.id == id) {
            return &g;
        }
    }
    return nullptr;
}

Result<CreateMulticamOutcome> createMulticam(Project& project,
                                             const SequenceId& sequenceId,
                                             CreateMulticamRequest request) {
    const auto seqIt = project.sequences.find(sequenceId);
    if (seqIt == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    Sequence& seq = seqIt->second;
    const Rational fps = seq.frameRate;

    MulticamGroup group;
    group.name = request.name.empty() ? "Multicam" : std::move(request.name);
    group.angles = std::move(request.angles);
    if (group.angles.size() > MulticamGroup::kMaxAngles) {
        return Err(ErrorCode::InvalidArgument,
                   "A multi-camera clip has up to " + std::to_string(MulticamGroup::kMaxAngles) + " angles");
    }
    std::vector<Coverage> covers;
    std::vector<bool> cameras;
    std::vector<bool> recorders;
    std::set<AssetId> seen;
    RationalTime earliest = group.angles.empty() ? RationalTime{0, fps} : group.angles.front().syncStart;
    for (const MulticamAngle& a : group.angles) {
        earliest = std::min(earliest, a.syncStart);
    }
    for (std::size_t i = 0; i < group.angles.size(); ++i) {
        MulticamAngle& a = group.angles[i];
        const MediaAsset* asset = angleAsset(project, group, i);
        if (asset == nullptr) {
            return Err(ErrorCode::NotFound, "Media '" + a.assetId.value() + "' is not in the project");
        }
        if (!isCamera(asset) && !isRecorder(asset)) {
            return Err(ErrorCode::InvalidArgument, "'" + asset->name + "' is not a recording");
        }
        if (!seen.insert(a.assetId).second) {
            return Err(ErrorCode::InvalidArgument, "'" + asset->name + "' is in the list twice");
        }
        a.syncStart = a.syncStart - earliest;
        if (a.name.empty()) {
            a.name = asset->name;
        }
        covers.push_back(coverageOf(*asset, a, fps));
        cameras.push_back(isCamera(asset));
        recorders.push_back(isRecorder(asset));
    }
    if (std::count(cameras.begin(), cameras.end(), true) < 2) {
        return Err(ErrorCode::InvalidArgument, "Choose at least two videos");
    }

    RationalTime start = request.timelineStart.rescaledTo(fps);
    if (!request.replaces.empty()) {
        bool first = true;
        for (const ClipId& id : request.replaces) {
            const auto at = findClipInSequence(seq, id);
            if (!at.has_value()) {
                continue; // Went away with a clip it was linked to
            }
            const RationalTime from = seq.tracks[at->trackIndex].clips[at->clipIndex].timelineStart.rescaledTo(fps);
            start = first ? from : std::min(start, from);
            first = false;
            DeleteClipOptions remove;
            remove.ripplePolicy = RipplePolicy::ForceFree;
            if (const auto done = deleteClip(project, sequenceId, id, remove); !done) {
                return Err(done.error().code, done.error().message);
            }
        }
    }
    if (start.isNegative()) {
        start = RationalTime{0, fps};
    }

    for (std::size_t n = 1; group.id.empty(); ++n) {
        const MulticamId candidate{"multicam_" + std::to_string(n)};
        if (findMulticam(project, candidate) == nullptr) {
            group.id = candidate;
        }
    }

    // Pieces between the moments where some recording starts or stops
    struct Piece {
        std::int64_t from;
        std::int64_t to;
        std::optional<std::uint32_t> picture;
        std::optional<std::uint32_t> sound;
    };
    std::set<std::int64_t> edges;
    for (const Coverage& c : covers) {
        edges.insert(c.first);
        edges.insert(c.last);
    }
    const auto pick = [&](const std::vector<bool>& usable, std::size_t wish, std::int64_t frame) -> std::optional<std::uint32_t> {
        if (wish < usable.size() && usable[wish] && covers[wish].has(frame)) {
            return static_cast<std::uint32_t>(wish);
        }
        for (std::size_t i = 0; i < usable.size(); ++i) {
            if (usable[i] && covers[i].has(frame)) {
                return static_cast<std::uint32_t>(i);
            }
        }
        return std::nullopt;
    };
    std::vector<Piece> pieces;
    for (auto it = edges.begin(); it != edges.end() && std::next(it) != edges.end(); ++it) {
        Piece p{*it, *std::next(it), pick(cameras, 0, *it), pick(recorders, request.soundAngle, *it)};
        if (!p.picture.has_value()) {
            continue; // Only a sound recorder was running
        }
        if (!pieces.empty() && pieces.back().to == p.from && pieces.back().picture == p.picture &&
            pieces.back().sound == p.sound) {
            pieces.back().to = p.to;
        } else {
            pieces.push_back(p);
        }
    }
    const std::int64_t origin = pieces.front().from;

    CreateMulticamOutcome outcome;
    outcome.groupId = group.id;
    const TimeRange whole{start, RationalTime{pieces.back().to - origin, fps}};
    const TrackId videoTrack = videoTrackWithRoom(seq, whole);
    std::size_t linkCounter = 0;
    for (const Piece& p : pieces) {
        const auto makeClip = [&](std::uint32_t angle, const char* prefix) {
            Clip c;
            c.id = makeUniqueClipId(project, prefix);
            c.name = group.angles[angle].name;
            c.source = MediaClipSource{group.angles[angle].assetId};
            c.timelineStart = (start + RationalTime{p.from - origin, fps}).rescaledTo(fps);
            c.duration = RationalTime{p.to - p.from, fps};
            c.sourceIn = RationalTime{p.from - covers[angle].first, fps};
            c.multicam = MulticamClipRef{group.id, angle};
            return c;
        };
        Clip picture = makeClip(*p.picture, "clip_mc_");
        picture.audioSettings.muted = true; // Its sound is the linked clip
        if (p.sound.has_value()) {
            picture.linkGroupId = uniqueLink(seq, linkCounter);
        }
        const std::optional<LinkGroupId> link = picture.linkGroupId;
        outcome.videoClips.push_back(picture.id);
        for (Track& t : seq.tracks) {
            if (t.id == videoTrack) {
                t.clips.push_back(std::move(picture));
                std::stable_sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) {
                    return a.timelineStart < b.timelineStart;
                });
            }
        }
        if (p.sound.has_value()) {
            Clip sound = makeClip(*p.sound, "clip_mcs_");
            sound.linkGroupId = link;
            if (const auto placed = placeAudioClip(project, sequenceId, std::move(sound), kSoundTrackName); !placed) {
                return Err(placed.error().code, placed.error().message);
            }
        }
    }
    project.multicams.push_back(std::move(group));
    return outcome;
}

Result<ClipId> switchAngle(Project& project,
                           const SequenceId& sequenceId,
                           const ClipId& clipId,
                           const RationalTime& time,
                           std::uint32_t angle,
                           const SwitchAngleOptions& options) {
    const auto seqIt = project.sequences.find(sequenceId);
    const auto at = seqIt != project.sequences.end() ? findClipInSequence(seqIt->second, clipId) : std::nullopt;
    if (!at.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId.value() + "' not found");
    }
    Sequence& seq = seqIt->second;
    const Rational fps = seq.frameRate;
    const auto clipOf = [&seq](const ClipId& id) -> Clip& {
        const ClipLocation loc = *findClipInSequence(seq, id);
        return seq.tracks[loc.trackIndex].clips[loc.clipIndex];
    };
    const Track& track = seq.tracks[at->trackIndex];
    const Clip clip = clipOf(clipId);
    const MulticamGroup* group = clip.multicam.has_value() ? findMulticam(project, clip.multicam->groupId) : nullptr;
    const MediaAsset* asset = group != nullptr ? angleAsset(project, *group, angle) : nullptr;
    if (group == nullptr || asset == nullptr || clip.multicam->angle >= group->angles.size()) {
        return Err(ErrorCode::InvalidArgument, "This clip has no such camera");
    }
    if (track.locked) {
        return Err(ErrorCode::InvalidState, "Track '" + track.name + "' is locked");
    }
    const std::string& name = group->angles[angle].name;
    if (track.type == TrackType::Video ? !isCamera(asset) : !isRecorder(asset)) {
        return Err(ErrorCode::InvalidArgument,
                   "'" + name + (track.type == TrackType::Video ? "' has no picture" : "' has no sound"));
    }

    const RationalTime cutAt = time.rescaledTo(fps);
    const bool cutting = options.cut && cutAt > clip.timelineStart && cutAt < clip.timelineRange().end();
    // Checks in source frames of the current angle, before anything is changed
    const Coverage now = coverageOf(*angleAsset(project, *group, clip.multicam->angle), group->angles[clip.multicam->angle], fps);
    const Coverage wanted = coverageOf(*asset, group->angles[angle], fps);
    const auto clockAt = [&](const RationalTime& local) {
        return now.first + clip.mapToSourceTime(local).rescaledTo(fps, RoundingMode::Floor).value();
    };
    const RationalTime localStart = cutting ? (cutAt - clip.timelineStart).rescaledTo(fps) : RationalTime{0, fps};
    const RationalTime localLast = (clip.duration - RationalTime{1, fps}).rescaledTo(fps);
    if (!wanted.has(clockAt(localStart))) {
        return Err(ErrorCode::OutOfRange, "'" + name + "' was not recording at this moment");
    }
    std::optional<RationalTime> stopsAt; // Clip time where the new camera ends before the clip does
    if (!wanted.has(clockAt(localLast))) {
        // Time runs one way through a clip, so the last covered frame can be searched for
        std::int64_t good = localStart.value();
        std::int64_t bad = localLast.value();
        while (bad - good > 1) {
            const std::int64_t mid = good + (bad - good) / 2;
            (wanted.has(clockAt(RationalTime{mid, fps})) ? good : bad) = mid;
        }
        stopsAt = RationalTime{bad, fps};
    }

    if (stopsAt.has_value()) {
        if (const auto split = splitClip(project, sequenceId, clipId, (clip.timelineStart + *stopsAt).rescaledTo(fps)); !split) {
            return Err(split.error().code, split.error().message);
        }
    }
    ClipId target = clipId;
    if (cutting) {
        const auto split = splitClip(project, sequenceId, clipId, cutAt);
        if (!split) return Err(split.error().code, split.error().message);
        target = split->createdRightClipIds.front();
    }
    Clip& changed = clipOf(target);
    showAngle(changed, *group, *asset, angle, fps);
    const TimeRange range = changed.timelineRange();
    const std::optional<LinkGroupId> link = changed.linkGroupId;

    if (options.sound && track.type == TrackType::Video && isRecorder(asset) && link.has_value()) {
        for (const ClipLocation& member : findClipsInLinkGroup(seq, *link)) {
            Clip& c = seq.tracks[member.trackIndex].clips[member.clipIndex];
            const Track& t = seq.tracks[member.trackIndex];
            if (t.type != TrackType::Audio || t.locked || !c.multicam.has_value() ||
                c.multicam->groupId != group->id || c.multicam->angle >= group->angles.size() ||
                !c.timelineRange().overlaps(range)) {
                continue;
            }
            const std::int64_t first = group->angles[c.multicam->angle].syncStart.rescaledTo(fps).value() +
                                       c.sourceIn.rescaledTo(fps).value();
            const std::int64_t last = first + c.timeRemap.effectiveSourceSpan(c.duration).rescaledTo(fps).value() - 1;
            if (wanted.has(first) && wanted.has(last)) {
                showAngle(c, *group, *asset, angle, fps);
            }
        }
    }
    for (Track& t : seq.tracks) {
        sanitizeTrackTransitions(t);
    }
    return target;
}

Result<void> nudgeAngle(Project& project,
                        const SequenceId& sequenceId,
                        const MulticamId& groupId,
                        std::uint32_t angle,
                        std::int64_t frames) {
    const auto seqIt = project.sequences.find(sequenceId);
    const auto group = std::find_if(project.multicams.begin(), project.multicams.end(),
                                    [&](const MulticamGroup& g) { return g.id == groupId; });
    const MediaAsset* asset = group != project.multicams.end() ? angleAsset(project, *group, angle) : nullptr;
    if (seqIt == project.sequences.end() || asset == nullptr) {
        return Err(ErrorCode::NotFound, "This camera was not found");
    }
    Sequence& seq = seqIt->second;
    const Rational fps = seq.frameRate;
    const RationalTime shift{frames, fps};
    const RationalTime end = asset->duration.rescaledTo(fps, RoundingMode::Floor);

    const RationalTime moved = group->angles[angle].syncStart + shift;
    if (moved.isNegative()) {
        for (std::size_t i = 0; i < group->angles.size(); ++i) {
            if (i != angle) {
                group->angles[i].syncStart = group->angles[i].syncStart - moved;
            }
        }
        group->angles[angle].syncStart = RationalTime{0, moved.rate()};
    } else {
        group->angles[angle].syncStart = moved;
    }
    for (Track& t : seq.tracks) {
        for (std::size_t at = 0; at < t.clips.size(); ++at) {
            Clip& c = t.clips[at];
            if (c.multicam != MulticamClipRef{groupId, angle}) {
                continue;
            }
            if (t.locked) {
                return Err(ErrorCode::InvalidState, "Track '" + t.name + "' is locked");
            }
            if (shiftPiece(project, *group, t, at, shift.value(), end.value(), fps)) {
                continue;
            }
            // A piece with changed speed holds still at the edge of its recording
            const RationalTime span = c.timeRemap.effectiveSourceSpan(c.duration);
            const RationalTime latest = std::max(RationalTime{0, fps}, (end - span).rescaledTo(fps));
            c.sourceIn = std::clamp((c.sourceIn - shift).rescaledTo(fps), RationalTime{0, fps}, latest);
            if (c.timeRemap.frozenSourceTime.has_value()) {
                c.timeRemap.frozenSourceTime = std::clamp((*c.timeRemap.frozenSourceTime - shift).rescaledTo(fps),
                                                          RationalTime{0, fps},
                                                          std::max(RationalTime{0, fps}, (end - RationalTime{1, fps}).rescaledTo(fps)));
            }
        }
    }
    return Result<void>::ok();
}

std::optional<MulticamPosition> multicamAt(const SequenceSnapshot& snapshot,
                                           const Project& project,
                                           const RationalTime& time) {
    const auto& tracks = snapshot.tracks();
    for (auto t = tracks.rbegin(); t != tracks.rend(); ++t) {
        const Clip* c = t->type() == TrackType::Video && t->visible() ? t->clipAt(time) : nullptr;
        if (c == nullptr || !c->enabled || !c->multicam.has_value()) {
            continue;
        }
        const MulticamGroup* group = findMulticam(project, c->multicam->groupId);
        if (group != nullptr && c->multicam->angle < group->angles.size()) {
            return MulticamPosition{
                &*t, c, group->angles[c->multicam->angle].syncStart + c->mapToSourceTime(time - c->timelineStart)};
        }
    }
    return std::nullopt;
}

std::optional<RationalTime> multicamTimeAt(const SequenceSnapshot& snapshot,
                                           const MulticamGroup& group,
                                           const RationalTime& time) {
    Project only;
    only.multicams.push_back(group);
    const auto found = multicamAt(snapshot, only, time);
    return found.has_value() ? std::optional{found->groupTime} : std::nullopt;
}

bool angleCovers(const Project& project,
                 const MulticamGroup& group,
                 std::uint32_t angle,
                 const RationalTime& groupTime) {
    const MediaAsset* asset = angleAsset(project, group, angle);
    if (asset == nullptr) {
        return false;
    }
    const RationalTime from = group.angles[angle].syncStart;
    return groupTime >= from && groupTime < from + asset->duration;
}

GridCell multicamGridCell(std::size_t index, std::size_t count) noexcept {
    std::size_t columns = 1;
    while (columns * columns < count) {
        ++columns;
    }
    const std::size_t rows = (count + columns - 1U) / columns;
    const float size = 1.0f / static_cast<float>(columns);
    const float top = (1.0f - size * static_cast<float>(rows)) * 0.5f;
    return {static_cast<float>(index % columns) * size, top + static_cast<float>(index / columns) * size, size};
}

std::vector<std::uint32_t> multicamCameras(const Project& project, const MulticamGroup& group) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < group.angles.size(); ++i) {
        if (isCamera(angleAsset(project, group, i))) {
            out.push_back(static_cast<std::uint32_t>(i));
        }
    }
    return out;
}

Project makeMulticamMonitor(const Project& project, const MulticamGroup& group, const Sequence& like) {
    Project out;
    Sequence seq;
    seq.id = SequenceId{"multicam_monitor"};
    seq.frameRate = like.frameRate;
    seq.width = like.width;
    seq.height = like.height;
    seq.sampleRate = like.sampleRate;
    seq.colorSpace = like.colorSpace;
    const std::vector<std::uint32_t> cameras = multicamCameras(project, group);
    for (std::size_t i = 0; i < cameras.size(); ++i) {
        const MediaAsset& asset = *angleAsset(project, group, cameras[i]);
        const GridCell cell = multicamGridCell(i, cameras.size());
        const float size = cell.size * 0.98f; // Leaves a thin line between the pictures
        Clip c;
        c.id = ClipId{"angle_" + std::to_string(i)};
        c.source = MediaClipSource{asset.id};
        c.timelineStart = group.angles[cameras[i]].syncStart.rescaledTo(seq.frameRate);
        c.duration = asset.duration.rescaledTo(seq.frameRate, RoundingMode::Floor);
        c.sourceIn = RationalTime{0, seq.frameRate};
        c.transform.scale.setStaticValue(Vec2{size, size});
        c.transform.position.setStaticValue(
            Vec2{cell.x + cell.size * 0.5f - 0.5f, cell.y + cell.size * 0.5f - 0.5f});
        Track t;
        t.id = TrackId{"v" + std::to_string(i)};
        t.type = TrackType::Video;
        if (c.duration.value() > 0) {
            t.clips.push_back(std::move(c));
        }
        seq.tracks.push_back(std::move(t));
        out.assets.emplace(asset.id, asset);
    }
    out.activeSequenceId = seq.id;
    out.sequences.emplace(seq.id, std::move(seq));
    return out;
}

} // namespace cutpro::core
