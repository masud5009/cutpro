#include <cutpro/core/timeline/transcript_ops.h>

#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>

namespace cutpro::core {

namespace {

const Rational kMillis{1000, 1};
constexpr double kJoinGapSeconds = 0.35; // A shorter gap after a word belongs to the word

[[nodiscard]] bool isCut(const Clip& clip) noexcept {
    return std::holds_alternative<MediaClipSource>(clip.source) ||
           std::holds_alternative<SequenceClipSource>(clip.source);
}

[[nodiscard]] bool playsThroughCuts(const Track& track) noexcept {
    return track.type == TrackType::Audio &&
           (track.channelStrip.ducking.enabled || track.name.starts_with(kMusicTrackName));
}

// Where a time ends up once `range` is gone.
[[nodiscard]] RationalTime closed(const RationalTime& t, const TimeRange& range) {
    if (t <= range.start()) {
        return t;
    }
    return t >= range.end() ? t - range.duration() : range.start();
}

// Drops the words said inside `range` and moves the later ones up. False when no word is left.
[[nodiscard]] bool cutCaption(Clip& clip, const TimeRange& range) {
    auto& source = std::get<TextClipSource>(clip.source);
    const RationalTime oldStart = clip.timelineStart;
    const RationalTime newStart = closed(oldStart, range);
    if (!source.captionData.has_value() || source.captionData->words.empty()) {
        return true;
    }
    std::vector<TimedWord>& words = source.captionData->words;
    const std::vector<std::string_view> tokens = splitWords(source.text);
    const bool aligned = tokens.size() == words.size();
    std::vector<TimedWord> kept;
    std::string text;
    std::size_t gapStart = 0; // Start of the spacing in front of the current word
    for (std::size_t i = 0; i < words.size(); ++i) {
        TimedWord w = words[i];
        const RationalTime start = oldStart + w.startOffset;
        const RationalTime end = start + w.duration;
        const double middle = (start.toSecondsDouble() + end.toSecondsDouble()) * 0.5;
        const bool gone =
            middle >= range.start().toSecondsDouble() && middle < range.end().toSecondsDouble();
        const std::size_t tokenStart =
            aligned ? static_cast<std::size_t>(tokens[i].data() - source.text.data()) : 0;
        if (!gone) {
            const std::string_view spacing =
                aligned ? std::string_view(source.text).substr(gapStart, tokenStart - gapStart) : " ";
            text.append(text.empty() ? std::string_view{} : spacing).append(aligned ? tokens[i] : w.text);
            const RationalTime from = closed(start, range);
            w.startOffset = (from - newStart).rescaledTo(kMillis, RoundingMode::Nearest);
            w.duration = std::max((closed(end, range) - from).rescaledTo(kMillis, RoundingMode::Nearest),
                                  RationalTime{20, kMillis});
            kept.push_back(std::move(w));
        }
        gapStart = aligned ? tokenStart + tokens[i].size() : 0;
    }
    if (kept.empty()) {
        return false;
    }
    if (kept.size() != words.size()) {
        source.text = std::move(text);
        source.captionData->fullText = source.text;
        clip.name = source.text.size() <= 48 ? source.text : clip.name;
    }
    words = std::move(kept);
    return true;
}

// Splits every media clip of the affected tracks that plays across `time`.
[[nodiscard]] Result<void> splitAcross(Project& project,
                                       const SequenceId& sequenceId,
                                       const std::vector<TrackId>& tracks,
                                       const RationalTime& time) {
    for (const TrackId& trackId : tracks) {
        while (true) { // Every split changes the clip list
            const Sequence& seq = project.sequences.at(sequenceId);
            const auto track = std::find_if(seq.tracks.begin(), seq.tracks.end(), [&](const Track& t) {
                return t.id == trackId;
            });
            const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const Clip& c) {
                return isCut(c) && c.timelineStart < time && c.timelineRange().end() > time;
            });
            if (clip == track->clips.end() || playsThroughCuts(*track)) {
                break;
            }
            if (const auto split = splitClip(project, sequenceId, ClipId{clip->id}, time); !split) {
                return Err(split.error().code, split.error().message);
            }
        }
    }
    return Result<void>::ok();
}

[[nodiscard]] Result<void> removeOne(Project& project,
                                     const SequenceId& sequenceId,
                                     const std::vector<TrackId>& tracks,
                                     const TimeRange& range) {
    for (const RationalTime& edge : {range.start(), range.end()}) {
        if (const auto split = splitAcross(project, sequenceId, tracks, edge); !split) {
            return split;
        }
    }
    // Clips that stay whole lose the time at their end
    for (const TrackId& trackId : tracks) {
        Sequence& seq = project.sequences.at(sequenceId);
        Track& track = *std::find_if(seq.tracks.begin(), seq.tracks.end(), [&](const Track& t) {
            return t.id == trackId;
        });
        const bool through = playsThroughCuts(track);
        std::vector<Clip> kept;
        for (Clip& clip : track.clips) {
            const TimeRange old = clip.timelineRange();
            const RationalTime start = closed(old.start(), range);
            const RationalTime length = closed(old.end(), range) - start;
            if (length.value() <= 0) {
                continue;
            }
            if (track.type == TrackType::Caption && std::holds_alternative<TextClipSource>(clip.source) &&
                old.overlaps(range) && !cutCaption(clip, range)) {
                continue;
            }
            const RationalTime shorter = length.rescaledTo(clip.duration.rate(), RoundingMode::Nearest);
            if (shorter < clip.duration && through && isCut(clip)) {
                // `trimClip` also updates speed changes and the media span
                const auto trimmed = trimClip(project,
                                              sequenceId,
                                              ClipId{clip.id},
                                              TrimEdge::Out,
                                              shorter - clip.duration,
                                              TrimClipOptions{.ripplePolicy = RipplePolicy::ForceFree,
                                                              .propagateSyncLock = false,
                                                              .trimLinkedClips = false});
                if (!trimmed) {
                    return Err(trimmed.error().code, trimmed.error().message);
                }
            } else if (shorter < clip.duration) {
                clip.duration = shorter;
            }
            clip.timelineStart = start.rescaledTo(clip.timelineStart.rate(), RoundingMode::Nearest);
            kept.push_back(clip);
        }
        track.clips = std::move(kept);
        sanitizeTrackTransitions(track);
        refreshCaptionTrack(track);
    }
    return Result<void>::ok();
}

} // namespace

std::vector<TranscriptWord> transcriptWords(const Sequence& sequence) {
    std::vector<TranscriptWord> out;
    for (const Track& track : sequence.tracks) {
        if (track.type != TrackType::Caption) {
            continue;
        }
        for (const Clip& clip : track.clips) {
            const auto* source = std::get_if<TextClipSource>(&clip.source);
            if (source == nullptr) {
                continue;
            }
            const std::vector<TimedWord> words =
                source->captionData.has_value() && !source->captionData->words.empty()
                    ? source->captionData->words
                    : SubtitleIo::buildProportionalTimedWords(source->text, clip.duration);
            for (std::size_t i = 0; i < words.size(); ++i) {
                const RationalTime start = clip.timelineStart + words[i].startOffset;
                out.push_back(TranscriptWord{CaptionWordRef{clip.id, i},
                                             words[i].text,
                                             start,
                                             start + words[i].duration,
                                             words[i].emphasized,
                                             isFillerWord(words[i].text)});
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const TranscriptWord& a, const TranscriptWord& b) {
        return a.start < b.start;
    });
    return out;
}

bool isFillerWord(std::string_view word) {
    std::string n = normalizedWord(word);
    n.erase(std::unique(n.begin(), n.end()), n.end()); // "ummm" is "um"
    for (const std::string_view filler : {"um", "uh", "uhm", "erm", "er", "hm", "ehm", "mhm", "\xC3\xA4h", "\xC3\xA4hm"}) {
        if (n == filler) {
            return true;
        }
    }
    return n == "m";
}

std::vector<TimeRange> timeOfWords(const std::vector<TranscriptWord>& transcript,
                                   const std::vector<CaptionWordRef>& words) {
    std::vector<TimeRange> out;
    bool joined = false; // The word before is selected too
    for (std::size_t i = 0; i < transcript.size(); ++i) {
        if (std::find(words.begin(), words.end(), transcript[i].ref) == words.end()) {
            joined = false;
            continue;
        }
        RationalTime start = transcript[i].start;
        RationalTime end = transcript[i].end;
        if (i > 0 && transcript[i - 1].end > start) {
            start = std::min(end, transcript[i - 1].end);
        }
        if (i + 1 < transcript.size() &&
            (transcript[i + 1].start - end).toSecondsDouble() < kJoinGapSeconds) {
            end = std::max(start, transcript[i + 1].start);
        }
        if (joined && (start - out.back().end()).toSecondsDouble() < 1.0) {
            start = out.back().start();
            out.pop_back();
        }
        if (end > start) {
            out.emplace_back(start, end - start);
            joined = true;
        }
    }
    return out;
}

std::vector<TimeRange> pausesBetweenWords(const std::vector<TranscriptWord>& transcript,
                                          double minSeconds,
                                          double keepSeconds) {
    std::vector<TimeRange> out;
    const RationalTime half{static_cast<std::int64_t>(std::max(0.0, keepSeconds) * 500.0), kMillis};
    for (std::size_t i = 1; i < transcript.size(); ++i) {
        const RationalTime from = transcript[i - 1].end + half;
        const RationalTime to = transcript[i].start - half;
        if ((transcript[i].start - transcript[i - 1].end).toSecondsDouble() >= minSeconds && to > from) {
            out.emplace_back(from, to - from);
        }
    }
    return out;
}

Result<RationalTime> removeTimeRanges(Project& project,
                                      const SequenceId& sequenceId,
                                      const std::vector<TimeRange>& ranges) {
    const auto it = project.sequences.find(sequenceId);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + sequenceId.value() + "' not found");
    }
    const Rational fps = it->second.frameRate;
    std::vector<std::pair<RationalTime, RationalTime>> cuts;
    for (const TimeRange& r : ranges) {
        const RationalTime start =
            std::max(r.start().rescaledTo(fps, RoundingMode::Nearest), RationalTime{0, fps});
        const RationalTime end = r.end().rescaledTo(fps, RoundingMode::Nearest);
        if (end > start) {
            cuts.emplace_back(start, end);
        }
    }
    std::sort(cuts.begin(), cuts.end());
    std::vector<std::pair<RationalTime, RationalTime>> merged;
    for (const auto& cut : cuts) {
        if (!merged.empty() && cut.first <= merged.back().second) {
            merged.back().second = std::max(merged.back().second, cut.second);
        } else {
            merged.push_back(cut);
        }
    }
    if (merged.empty()) {
        return Err(ErrorCode::InvalidArgument, "There is nothing to cut");
    }

    std::vector<TrackId> tracks;
    for (Track& track : it->second.tracks) {
        if (!track.locked && track.syncLock) {
            tracks.push_back(track.id);
        }
    }
    Project candidate = project; // A cut that fails halfway changes nothing
    RationalTime removed{0, fps};
    for (auto cut = merged.rbegin(); cut != merged.rend(); ++cut) { // Earlier times stay valid
        const TimeRange range{cut->first, cut->second - cut->first};
        if (const auto done = removeOne(candidate, sequenceId, tracks, range); !done) {
            return Err(done.error().code, done.error().message);
        }
        removed = removed + range.duration();
    }
    project.sequences.at(sequenceId).tracks = std::move(candidate.sequences.at(sequenceId).tracks);
    return removed;
}

} // namespace cutpro::core
