#include <cutpro/core/timeline/audio_ops.h>

#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <utility>

namespace cutpro::core {

namespace {

[[nodiscard]] Result<Sequence*> findSequence(Project& project, const SequenceId& id) {
    const auto it = project.sequences.find(id);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + id.value() + "' not found");
    }
    return &it->second;
}

struct ClipRef {
    Track* track = nullptr;
    Clip* clip = nullptr;
};

[[nodiscard]] Result<ClipRef> findEditableClip(Sequence& seq, const ClipId& clipId) {
    const auto loc = findClipInSequence(seq, clipId);
    if (!loc.has_value()) {
        return Err(ErrorCode::NotFound, "Clip '" + clipId.value() + "' not found");
    }
    Track& track = seq.tracks[loc->trackIndex];
    if (track.locked) {
        return Err(ErrorCode::InvalidState, "Track '" + track.name + "' is locked");
    }
    return ClipRef{&track, &track.clips[loc->clipIndex]};
}

[[nodiscard]] const MediaAsset* clipAsset(const Project& project, const Clip& clip) {
    const auto* media = std::get_if<MediaClipSource>(&clip.source);
    if (media == nullptr) {
        return nullptr;
    }
    const auto it = project.assets.find(media->assetId);
    return it != project.assets.end() ? &it->second : nullptr;
}

[[nodiscard]] bool hasRoom(const Track& track, const TimeRange& range) {
    return std::none_of(track.clips.begin(), track.clips.end(), [&](const Clip& c) {
        return c.timelineRange().overlaps(range);
    });
}

void insertSorted(Track& track, Clip clip) {
    const auto at = std::upper_bound(
        track.clips.begin(), track.clips.end(), clip, [](const Clip& a, const Clip& b) {
            return a.timelineStart < b.timelineStart;
        });
    track.clips.insert(at, std::move(clip));
}

// Drops a link group that is down to one member.
void cleanUpGroup(Sequence& seq, const LinkGroupId& group) {
    const auto members = findClipsInLinkGroup(seq, group);
    if (members.size() == 1) {
        seq.tracks[members[0].trackIndex].clips[members[0].clipIndex].linkGroupId.reset();
    }
}

[[nodiscard]] RationalTime framesFromSeconds(double seconds, const Rational& fps) {
    return RationalTime{static_cast<std::int64_t>(seconds * fps.toDouble() + 0.5), fps};
}

} // namespace

ClipId makeUniqueClipId(const Project& project, std::string_view prefix) {
    std::unordered_set<std::string> used;
    for (const auto& [_, seq] : project.sequences) {
        for (const Track& t : seq.tracks) {
            for (const Clip& c : t.clips) {
                used.insert(c.id.value());
            }
        }
    }
    for (std::size_t n = 1;; ++n) {
        std::string id = std::string(prefix) + std::to_string(n);
        if (!used.contains(id)) {
            return ClipId{std::move(id)};
        }
    }
}

Result<TrackId> placeAudioClip(Project& project,
                               const SequenceId& sequenceId,
                               Clip clip,
                               std::string_view trackName) {
    const auto found = findSequence(project, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    Sequence& seq = **found;
    if (clip.duration.value() <= 0 || clip.timelineStart.isNegative()) {
        return Err(ErrorCode::InvalidArgument, "Audio clip needs a length and a valid start");
    }
    if (const auto ok = validateClipTrackCompatibility(
            project, sequenceId, TrackType::Audio, clip.source);
        !ok) {
        return Err(ok.error().code, ok.error().message);
    }

    for (Track& t : seq.tracks) {
        if (t.type == TrackType::Audio && !t.locked && t.name == trackName &&
            hasRoom(t, clip.timelineRange())) {
            insertSorted(t, std::move(clip));
            return t.id;
        }
    }
    // An unused track meant for this, such as "Music / SFX" of a new project, takes the name over
    for (Track& t : seq.tracks) {
        if (t.type == TrackType::Audio && !t.locked && t.clips.empty() &&
            t.name.find(trackName) != std::string::npos) {
            t.name = std::string(trackName);
            t.clips.push_back(std::move(clip));
            return t.id;
        }
    }

    Track track;
    for (std::size_t n = 1; track.id.empty(); ++n) {
        const TrackId candidate{"a" + std::to_string(n)};
        if (std::none_of(seq.tracks.begin(), seq.tracks.end(), [&](const Track& t) {
                return t.id == candidate;
            })) {
            track.id = candidate;
        }
    }
    track.name = std::string(trackName);
    track.type = TrackType::Audio;
    track.clips.push_back(std::move(clip));
    seq.tracks.push_back(std::move(track));
    return seq.tracks.back().id;
}

Result<std::vector<ClipId>> addBackgroundMusic(Project& project,
                                               const SequenceId& sequenceId,
                                               const AssetId& assetId,
                                               const BackgroundMusicOptions& options) {
    const auto found = findSequence(project, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    const auto assetIt = project.assets.find(assetId);
    if (assetIt == project.assets.end() || !assetIt->second.audio.has_value()) {
        return Err(ErrorCode::InvalidArgument, "Background music needs media with sound");
    }
    const MediaAsset asset = assetIt->second;
    const Rational fps = (*found)->frameRate;
    // Floor, so a repeat never plays past the end of the file
    const RationalTime length = asset.duration.rescaledTo(fps, RoundingMode::Floor);
    if (length.value() <= 0) {
        return Err(ErrorCode::InvalidArgument, "The music is shorter than one frame");
    }

    RationalTime end{0, fps};
    for (const Track& t : (*found)->tracks) {
        if (t.type != TrackType::Audio) {
            for (const Clip& c : t.clips) {
                end = std::max(end, c.timelineRange().end().rescaledTo(fps, RoundingMode::Ceil));
            }
        }
    }
    if (end.value() <= 0) {
        end = length; // Nothing to fit yet: lay it down once
    }
    constexpr std::int64_t kMaxRepeats = 500;
    if (end.value() / length.value() >= kMaxRepeats) {
        return Err(ErrorCode::InvalidArgument, "The music is too short to repeat over this video");
    }

    // One free stretch of track for all repeats, so they stay together
    Track* target = nullptr;
    for (Track& t : (*found)->tracks) {
        if (t.type == TrackType::Audio && !t.locked && t.name == kMusicTrackName &&
            hasRoom(t, TimeRange{RationalTime{0, fps}, end})) {
            target = &t;
            break;
        }
    }

    std::vector<ClipId> created;
    TrackId trackId = target != nullptr ? target->id : TrackId{};
    for (RationalTime at{0, fps}; at < end; at = at + length) {
        Clip clip;
        clip.id = makeUniqueClipId(project, "clip_music_");
        clip.name = asset.name;
        clip.source = MediaClipSource{assetId};
        clip.timelineStart = at;
        clip.duration = std::min(length, end - at);
        clip.sourceIn = RationalTime{0, fps};
        clip.audioSettings.gainDb.setStaticValue(static_cast<float>(options.gainDb));
        if (at.value() == 0) {
            clip.audioSettings.fadeInDuration =
                std::min(framesFromSeconds(options.fadeInSeconds, fps), clip.duration);
        }
        if (at + clip.duration >= end) {
            clip.audioSettings.fadeOutDuration =
                std::min(framesFromSeconds(options.fadeOutSeconds, fps), clip.duration);
        }
        created.push_back(clip.id);
        if (trackId.empty()) {
            // Ask for the whole stretch, so a half-full Music track is not picked
            Clip probe = clip;
            probe.duration = end;
            const auto placed = placeAudioClip(project, sequenceId, std::move(probe), kMusicTrackName);
            if (!placed) return Err(placed.error().code, placed.error().message);
            trackId = placed.value();
            const auto loc = findClipInSequence(**found, clip.id);
            (*found)->tracks[loc->trackIndex].clips[loc->clipIndex] = std::move(clip);
            continue;
        }
        for (Track& t : (*found)->tracks) {
            if (t.id == trackId) {
                insertSorted(t, std::move(clip));
                break;
            }
        }
    }
    for (Track& t : (*found)->tracks) {
        if (t.id == trackId && options.duckUnderVoice) {
            t.channelStrip.ducking.enabled = true;
        }
    }
    return created;
}

Result<ClipId> detachAudio(Project& project, const SequenceId& sequenceId, const ClipId& clipId) {
    const auto found = findSequence(project, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    Sequence& seq = **found;

    // Either half of a linked pair may be the selected one
    ClipId videoId;
    ClipId audioId;
    const auto targets = resolveTargetClips(seq, clipId, true);
    if (!targets) return Err(targets.error().code, targets.error().message);
    const auto primary = findEditableClip(seq, clipId);
    if (!primary) return Err(primary.error().code, primary.error().message);
    const ClipSource source = primary->clip->source;
    for (const ClipLocation& loc : targets.value()) {
        const Track& t = seq.tracks[loc.trackIndex];
        if (t.clips[loc.clipIndex].source != source) {
            continue; // Another clip of a bigger group
        }
        ClipId& slot = t.type == TrackType::Audio ? audioId : videoId;
        if (slot.empty()) {
            slot = loc.clipId;
        }
    }
    if (videoId.empty()) {
        return Err(ErrorCode::InvalidArgument, "Select a video clip to take the sound from");
    }

    const auto video = findEditableClip(seq, videoId);
    if (!video) return Err(video.error().code, video.error().message);
    const std::optional<LinkGroupId> group = video->clip->linkGroupId;
    if (!audioId.empty()) {
        const auto audio = findEditableClip(seq, audioId);
        if (!audio) return Err(audio.error().code, audio.error().message);
        audio->clip->linkGroupId.reset();
        video->clip->linkGroupId.reset();
        video->clip->audioSettings.muted = true;
        cleanUpGroup(seq, *group);
        return audioId;
    }

    const MediaAsset* asset = clipAsset(project, *video->clip);
    if (asset == nullptr || !asset->audio.has_value()) {
        return Err(ErrorCode::InvalidArgument, "This clip has no sound");
    }
    if (video->clip->timeRemap.isFreezeFrame()) {
        return Err(ErrorCode::InvalidArgument, "A freeze frame has no sound");
    }
    Clip sound;
    sound.id = makeUniqueClipId(project, "clip_audio_");
    sound.name = video->clip->name;
    sound.source = video->clip->source;
    sound.timelineStart = video->clip->timelineStart;
    sound.duration = video->clip->duration;
    sound.sourceIn = video->clip->sourceIn;
    sound.timeRemap = video->clip->timeRemap;
    sound.audioSettings = video->clip->audioSettings;
    sound.audioSettings.muted = false;
    video->clip->audioSettings.muted = true;
    ClipId id = sound.id;
    const auto placed =
        placeAudioClip(project, sequenceId, std::move(sound), kExtractedAudioTrackName);
    if (!placed) return Err(placed.error().code, placed.error().message);
    return id;
}

Result<ClipId> splitVocalsAndMusic(Project& project,
                                   const SequenceId& sequenceId,
                                   const ClipId& clipId) {
    const auto found = findSequence(project, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    const auto ref = findEditableClip(**found, clipId);
    if (!ref) return Err(ref.error().code, ref.error().message);
    if (ref->track->type != TrackType::Audio) {
        return Err(ErrorCode::InvalidArgument, "Select an audio clip, or detach the audio first");
    }
    if (const MediaAsset* asset = clipAsset(project, *ref->clip);
        asset == nullptr || !asset->audio.has_value()) {
        return Err(ErrorCode::InvalidArgument, "This clip has no recorded sound to split");
    }
    Clip music = *ref->clip;
    music.id = makeUniqueClipId(project, "clip_music_");
    music.linkGroupId.reset();
    music.name += " (Music)";
    music.audioSettings.stem.mode = StemMode::Background;
    ref->clip->name += " (Vocals)";
    ref->clip->audioSettings.stem.mode = StemMode::Vocals;
    ClipId id = music.id;
    const auto placed = placeAudioClip(project, sequenceId, std::move(music), kMusicTrackName);
    if (!placed) return Err(placed.error().code, placed.error().message);
    return id;
}

Result<void> replaceWithMergedAudio(Project& project,
                                    const SequenceId& sequenceId,
                                    const std::vector<ClipId>& clipIds,
                                    Clip mergedClip) {
    const auto found = findSequence(project, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    Sequence& seq = **found;
    if (clipIds.size() < 2) {
        return Err(ErrorCode::InvalidArgument, "Select at least two audio clips to merge");
    }

    TrackId homeId;
    RationalTime first{0, seq.frameRate};
    std::unordered_set<LinkGroupId> groups;
    for (const ClipId& id : clipIds) {
        const auto ref = findEditableClip(seq, id);
        if (!ref) return Err(ref.error().code, ref.error().message);
        if (ref->track->type != TrackType::Audio) {
            return Err(ErrorCode::InvalidArgument, "Only clips on audio tracks can be merged");
        }
        if (homeId.empty() || ref->clip->timelineStart < first) {
            homeId = ref->track->id;
            first = ref->clip->timelineStart;
        }
        if (ref->clip->linkGroupId.has_value()) {
            groups.insert(*ref->clip->linkGroupId);
            // Its picture must not start playing the sound that is now inside the merged clip
            for (const ClipLocation& loc : findClipsInLinkGroup(seq, *ref->clip->linkGroupId)) {
                Clip& partner = seq.tracks[loc.trackIndex].clips[loc.clipIndex];
                if (seq.tracks[loc.trackIndex].type != TrackType::Audio &&
                    partner.source == ref->clip->source) {
                    partner.audioSettings.muted = true;
                }
            }
        }
    }

    const std::unordered_set<ClipId> removed(clipIds.begin(), clipIds.end());
    for (Track& t : seq.tracks) {
        if (std::erase_if(t.clips, [&](const Clip& c) { return removed.contains(c.id); }) > 0) {
            sanitizeTrackTransitions(t);
        }
    }
    for (const LinkGroupId& g : groups) {
        cleanUpGroup(seq, g);
    }

    for (Track& t : seq.tracks) {
        if (t.id == homeId && hasRoom(t, mergedClip.timelineRange())) {
            insertSorted(t, std::move(mergedClip));
            return Result<void>::ok();
        }
    }
    const auto placed = placeAudioClip(project, sequenceId, std::move(mergedClip), "Merged Audio");
    return placed ? Result<void>::ok() : Result<void>(Err(placed.error().code, placed.error().message));
}

std::vector<RationalTime> clipBeatTimes(const Clip& clip, const MediaAsset& asset) {
    std::vector<RationalTime> out;
    if (!asset.beats.has_value() || clip.timeRemap.isFreezeFrame() || clip.duration.value() <= 0) {
        return out;
    }
    const std::vector<std::int64_t>& beats = asset.beats->beatSamples;
    const RationalTime end = clip.sourceIn + clip.timeRemap.effectiveSourceSpan(clip.duration);
    const auto lo = std::lower_bound(
        beats.begin(), beats.end(),
        clip.sourceIn.toSampleIndex(BeatGrid::kSampleRate, RoundingMode::Ceil));
    const auto hi = std::lower_bound(
        beats.begin(), beats.end(), end.toSampleIndex(BeatGrid::kSampleRate, RoundingMode::Floor));
    for (auto it = lo; it < hi; ++it) {
        const RationalTime local = clip.mapSourceTimeToClipTime(
            RationalTime::fromSamples(*it, BeatGrid::kSampleRate));
        if (!local.isNegative() && local < clip.duration) {
            out.push_back(clip.timelineStart + local);
        }
    }
    if (clip.timeRemap.reverse) {
        std::reverse(out.begin(), out.end());
    }
    return out;
}

std::vector<RationalTime> sequenceBeatTimes(const Project& project, const SequenceId& sequenceId) {
    std::vector<RationalTime> out;
    const auto it = project.sequences.find(sequenceId);
    if (it == project.sequences.end()) {
        return out;
    }
    for (const Track& t : it->second.tracks) {
        if (t.type == TrackType::Caption || t.muted) {
            continue;
        }
        for (const Clip& c : t.clips) {
            const MediaAsset* asset = clipAsset(project, c);
            if (!c.enabled || c.audioSettings.muted || asset == nullptr) {
                continue;
            }
            for (const RationalTime& beat : clipBeatTimes(c, *asset)) {
                out.push_back(beat.rescaledTo(it->second.frameRate, RoundingMode::Nearest));
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<RationalTime> everyNthBeat(const std::vector<RationalTime>& beats, int beatsPerCut) {
    std::vector<RationalTime> out;
    const auto step = static_cast<std::size_t>(std::max(1, beatsPerCut));
    for (std::size_t i = 0; i < beats.size(); i += step) {
        out.push_back(beats[i]);
    }
    return out;
}

Result<std::size_t> splitClipAtTimes(Project& project,
                                     const SequenceId& sequenceId,
                                     const ClipId& clipId,
                                     const std::vector<RationalTime>& times) {
    ClipId current = clipId;
    std::size_t cuts = 0;
    for (const RationalTime& t : times) {
        const auto found = findSequence(project, sequenceId);
        if (!found) return Err(found.error().code, found.error().message);
        const auto ref = findEditableClip(**found, current);
        if (!ref) return Err(ref.error().code, ref.error().message);
        const TimeRange range = ref->clip->timelineRange();
        if (t <= range.start() || t >= range.end()) {
            continue;
        }
        SplitClipOptions options;
        options.primaryRightClipId = makeUniqueClipId(project, clipId.value() + "_beat");
        const auto split = splitClip(project, sequenceId, current, t, options);
        if (!split) return Err(split.error().code, split.error().message);
        current = *options.primaryRightClipId;
        ++cuts;
    }
    return cuts;
}

Result<std::size_t> fitClipsToTimes(Project& project,
                                    const SequenceId& sequenceId,
                                    const std::vector<ClipId>& clipIds,
                                    const std::vector<RationalTime>& cutTimes) {
    const auto found = findSequence(project, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    const Rational fps = (*found)->frameRate;

    std::vector<Clip> clips; // Copies: the edits below move clips around
    TrackId trackId;
    for (const ClipId& id : clipIds) {
        const auto ref = findEditableClip(**found, id);
        if (!ref) return Err(ref.error().code, ref.error().message);
        if (!trackId.empty() && ref->track->id != trackId) {
            return Err(ErrorCode::InvalidArgument, "Select clips on one track");
        }
        trackId = ref->track->id;
        clips.push_back(*ref->clip);
    }
    if (clips.empty() || cutTimes.empty()) {
        return Err(ErrorCode::InvalidArgument, "Beat sync needs clips and detected beats");
    }
    std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) {
        return a.timelineStart < b.timelineStart;
    });

    // Moving and trimming drops transitions between clips that are apart for a moment
    std::vector<std::vector<Transition>> transitions;
    RationalTime farAway{0, fps};
    for (const Track& t : (*found)->tracks) {
        transitions.push_back(t.transitions);
        for (const Clip& c : t.clips) {
            farAway = std::max(farAway, c.timelineRange().end().rescaledTo(fps, RoundingMode::Ceil));
        }
    }

    // Park the clips past everything else with room between them, last one first
    const RationalTime gap = farAway + cutTimes.back() - cutTimes.front() +
                             RationalTime{fps.num * 3600 / fps.den, fps};
    for (std::size_t i = clips.size(); i-- > 0;) {
        const auto moved = moveClip(project, sequenceId, clips[i].id, trackId,
                                    farAway + RationalTime{gap.rescaledTo(fps).value() *
                                                               static_cast<std::int64_t>(i + 1),
                                                           fps});
        if (!moved) return Err(moved.error().code, moved.error().message);
    }

    // A start just before a beat would give a flash of a clip, so the next beat is used instead
    const RationalTime shortest{
        cutTimes.size() > 1 ? (cutTimes.back() - cutTimes.front()).rescaledTo(fps).value() /
                                  (3 * static_cast<std::int64_t>(cutTimes.size() - 1))
                            : 0,
        fps};
    RationalTime at = clips.front().timelineStart.rescaledTo(fps);
    std::size_t onBeat = 0;
    for (const Clip& original : clips) {
        const auto ref = findEditableClip(**found, original.id);
        if (!ref) return Err(ref.error().code, ref.error().message);
        const RationalTime now = ref->clip->duration;
        RationalTime length = now;
        const auto next = std::upper_bound(cutTimes.begin(), cutTimes.end(), at + shortest);
        if (next != cutTimes.end() && ref->clip->timeRemap.mode == TimeRemapMode::Constant) {
            const RationalTime wanted = *next - at;
            const auto trimmed = trimClip(project, sequenceId, original.id, TrimEdge::Out,
                                          wanted - now, TrimClipOptions{RipplePolicy::ForceFree, false});
            if (!trimmed) return Err(trimmed.error().code, trimmed.error().message);
            const auto after = findEditableClip(**found, original.id);
            if (!after) return Err(after.error().code, after.error().message);
            length = after->clip->duration;
            if (length == wanted) {
                ++onBeat;
            }
        }
        const auto moved = moveClip(project, sequenceId, original.id, trackId, at);
        if (!moved) return Err(moved.error().code, moved.error().message);
        at = at + length;
    }

    for (std::size_t i = 0; i < transitions.size(); ++i) {
        (*found)->tracks[i].transitions = std::move(transitions[i]);
        sanitizeTrackTransitions((*found)->tracks[i]);
    }
    return onBeat;
}

BeatGrid makeSteadyBeatGrid(double bpm, double firstBeatSeconds, double durationSeconds) {
    BeatGrid grid;
    grid.bpm = bpm;
    if (!(bpm > 0.0)) {
        return grid;
    }
    for (std::size_t n = 0; n < BeatGrid::kMaxBeats; ++n) {
        const double at = firstBeatSeconds + static_cast<double>(n) * 60.0 / bpm;
        if (at >= durationSeconds) {
            break;
        }
        grid.beatSamples.push_back(static_cast<std::int64_t>(
            std::llround(std::max(0.0, at) * static_cast<double>(BeatGrid::kSampleRate))));
    }
    return grid;
}

Result<BeatGrid> beatGridFromTaps(std::vector<double> taps, double durationSeconds) {
    std::sort(taps.begin(), taps.end());
    std::vector<double> gaps;
    for (std::size_t i = 1; i < taps.size(); ++i) {
        gaps.push_back(taps[i] - taps[i - 1]);
    }
    if (gaps.size() < 3) {
        return Err(ErrorCode::InvalidArgument, "Tap at least four times along with the music");
    }
    std::nth_element(gaps.begin(), gaps.begin() + static_cast<std::ptrdiff_t>(gaps.size() / 2), gaps.end());
    double beat = gaps[gaps.size() / 2];
    if (!(beat >= 0.2 && beat <= 2.0)) {
        return Err(ErrorCode::InvalidArgument, "The taps do not give a usable tempo");
    }
    // Number the taps in beats, then fit a straight line through them
    double n = 0.0;
    double sumN = 0.0;
    double sumT = 0.0;
    double sumNN = 0.0;
    double sumNT = 0.0;
    for (std::size_t i = 0; i < taps.size(); ++i) {
        if (i > 0) {
            n += std::max(1.0, std::round((taps[i] - taps[i - 1]) / beat));
        }
        sumN += n;
        sumT += taps[i];
        sumNN += n * n;
        sumNT += n * taps[i];
    }
    const auto count = static_cast<double>(taps.size());
    beat = (count * sumNT - sumN * sumT) / (count * sumNN - sumN * sumN);
    const double offset = (sumT - beat * sumN) / count;
    const double first = offset - std::floor(offset / beat + 0.05) * beat;
    return makeSteadyBeatGrid(std::round(600.0 / beat) / 10.0, first, durationSeconds);
}

Result<Project> isolateAudioClips(const Project& project,
                                  const SequenceId& sequenceId,
                                  const std::vector<ClipId>& clipIds,
                                  IsolatedClipUse use) {
    Project copy = project;
    const auto found = findSequence(copy, sequenceId);
    if (!found) return Err(found.error().code, found.error().message);
    Sequence& seq = **found;
    std::vector<Track> tracks;
    for (const ClipId& id : clipIds) {
        const auto loc = findClipInSequence(seq, id);
        if (!loc.has_value()) {
            return Err(ErrorCode::NotFound, "Clip '" + id.value() + "' not found");
        }
        Track track;
        track.id = TrackId{"solo_" + std::to_string(tracks.size() + 1)};
        track.type = TrackType::Audio;
        Clip clip = seq.tracks[loc->trackIndex].clips[loc->clipIndex];
        clip.linkGroupId.reset();
        if (use == IsolatedClipUse::Measure) {
            clip.timelineStart = RationalTime{0, seq.frameRate};
            AudioClipSettings& audio = clip.audioSettings;
            audio.muted = false;
            audio.gainDb = AnimatableProperty<float>{0.0f};
            audio.pan = AnimatableProperty<float>{0.0f};
            audio.fadeInDuration = RationalTime{0, seq.frameRate};
            audio.fadeOutDuration = RationalTime{0, seq.frameRate};
            audio.loudness = {};
        }
        track.clips.push_back(std::move(clip));
        tracks.push_back(std::move(track));
    }
    seq.tracks = std::move(tracks);
    seq.masterBus = {};
    return copy;
}

EditTracksCommand::EditTracksCommand(SequenceId sequenceId, std::string description, Edit edit)
    : sequenceId_(std::move(sequenceId)),
      description_(std::move(description)),
      edit_(std::move(edit)) {}

Result<EditTracksCommand::State> EditTracksCommand::capture(const Project& project) const {
    const auto seq = project.sequences.find(sequenceId_);
    if (seq == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId_.value() + "' not found");
    }
    return State{seq->second.tracks, project.multicams, project.templateManifest};
}

Result<void> EditTracksCommand::restore(Project& project, const State& state) const {
    const auto found = findSequence(project, sequenceId_);
    if (!found) return Err(found.error().code, found.error().message);
    (*found)->tracks = state.tracks;
    project.multicams = state.multicams;
    project.templateManifest = state.manifest;
    return Result<void>::ok();
}

Result<void> EditTracksCommand::execute(Project& project) {
    if (after_.has_value()) {
        return restore(project, *after_);
    }
    auto before = capture(project);
    if (!before) return Err(before.error().code, before.error().message);
    before_ = std::move(before.value());
    if (const auto done = edit_(project); !done) {
        const auto undone = restore(project, *before_);
        return undone ? done : undone;
    }
    auto after = capture(project);
    if (!after) return Err(after.error().code, after.error().message);
    after_ = std::move(after.value());
    edit_ = nullptr;
    return Result<void>::ok();
}

Result<void> EditTracksCommand::undo(Project& project) {
    if (!before_.has_value()) {
        return Err(ErrorCode::InvalidState, "Edit was not executed");
    }
    return restore(project, *before_);
}

SetAssetBeatsCommand::SetAssetBeatsCommand(AssetId assetId,
                                           std::optional<BeatGrid> beats,
                                           std::string description)
    : assetId_(std::move(assetId)), beats_(std::move(beats)), description_(std::move(description)) {}

Result<void> SetAssetBeatsCommand::execute(Project& project) {
    const auto it = project.assets.find(assetId_);
    if (it == project.assets.end()) {
        return Err(ErrorCode::NotFound, "Media '" + assetId_.value() + "' not found");
    }
    std::swap(it->second.beats, beats_);
    return Result<void>::ok();
}

Result<void> SetAssetBeatsCommand::undo(Project& project) {
    return execute(project);
}

SetAssetLicenseNoteCommand::SetAssetLicenseNoteCommand(AssetId assetId, std::string note)
    : assetId_(std::move(assetId)), note_(std::move(note)) {}

Result<void> SetAssetLicenseNoteCommand::execute(Project& project) {
    const auto it = project.assets.find(assetId_);
    if (it == project.assets.end()) {
        return Err(ErrorCode::NotFound, "Media '" + assetId_.value() + "' not found");
    }
    std::swap(it->second.licenseNote, note_);
    return Result<void>::ok();
}

Result<void> SetAssetLicenseNoteCommand::undo(Project& project) {
    return execute(project);
}

} // namespace cutpro::core
