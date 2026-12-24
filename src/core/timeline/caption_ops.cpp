#include <cutpro/core/timeline/caption_ops.h>

#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/timeline/audio_ops.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace cutpro::core {

namespace {

const Rational kMillis{1000, 1};
constexpr std::string_view kCuePrefix = "cap_cue_";

[[nodiscard]] Result<Sequence*> findSequence(Project& project, const SequenceId& id) {
    const auto it = project.sequences.find(id);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence '" + id.value() + "' not found");
    }
    return &it->second;
}

struct CueRef {
    Track* track = nullptr;
    std::size_t index = 0;

    [[nodiscard]] Clip& clip() const { return track->clips[index]; }
    [[nodiscard]] TextClipSource& text() const { return std::get<TextClipSource>(clip().source); }
    [[nodiscard]] CaptionSegment& segment() const { return *text().captionData; }
};

// Text clips on caption tracks that were not made as captions get their word data here.
void ensureSegment(Clip& clip) {
    auto& source = std::get<TextClipSource>(clip.source);
    if (!source.captionData.has_value()) {
        CaptionSegment seg;
        seg.fullText = source.text;
        seg.style = source.style;
        source.captionData = std::move(seg);
    }
    if (source.captionData->words.empty()) {
        source.captionData->words = SubtitleIo::buildProportionalTimedWords(source.text, clip.duration);
    }
}

[[nodiscard]] Result<CueRef> findCue(Project& project, const SequenceId& sequenceId, const ClipId& cueId) {
    const auto seq = findSequence(project, sequenceId);
    if (!seq) return Err(seq.error().code, seq.error().message);
    for (Track& track : (*seq)->tracks) {
        if (track.type != TrackType::Caption) {
            continue;
        }
        for (std::size_t i = 0; i < track.clips.size(); ++i) {
            if (track.clips[i].id != cueId) {
                continue;
            }
            if (track.locked) {
                return Err(ErrorCode::InvalidState, "The caption track is locked");
            }
            if (!std::holds_alternative<TextClipSource>(track.clips[i].source)) {
                return Err(ErrorCode::InvalidArgument, "This clip is not a caption");
            }
            refreshCaptionTrack(track); // Puts the neighbours in order
            const auto it = std::find_if(track.clips.begin(), track.clips.end(), [&](const Clip& c) {
                return c.id == cueId;
            });
            ensureSegment(*it);
            return CueRef{&track, static_cast<std::size_t>(it - track.clips.begin())};
        }
    }
    return Err(ErrorCode::NotFound, "Caption '" + cueId.value() + "' not found");
}

// All cues on unlocked caption tracks. Fails when there are none.
[[nodiscard]] Result<std::vector<CueRef>> allCues(Project& project, const SequenceId& sequenceId) {
    const auto seq = findSequence(project, sequenceId);
    if (!seq) return Err(seq.error().code, seq.error().message);
    std::vector<CueRef> out;
    bool locked = false;
    for (Track& track : (*seq)->tracks) {
        if (track.type != TrackType::Caption) {
            continue;
        }
        if (track.locked) {
            locked = true;
            continue;
        }
        refreshCaptionTrack(track);
        for (std::size_t i = 0; i < track.clips.size(); ++i) {
            if (std::holds_alternative<TextClipSource>(track.clips[i].source)) {
                ensureSegment(track.clips[i]);
                out.push_back(CueRef{&track, i});
            }
        }
    }
    if (out.empty()) {
        return Err(ErrorCode::InvalidState,
                   locked ? "The caption track is locked" : "There are no captions yet");
    }
    return out;
}

void refreshAll(const std::vector<CueRef>& cues) {
    Track* last = nullptr;
    for (const CueRef& cue : cues) {
        if (cue.track != last) {
            last = cue.track;
            refreshCaptionTrack(*last);
        }
    }
}

[[nodiscard]] std::string clipNameFor(std::string_view text) {
    std::string flat;
    for (const std::string_view word : splitWords(text)) {
        if (!flat.empty()) {
            flat.push_back(' ');
        }
        flat.append(word);
        if (flat.size() >= 48) {
            break;
        }
    }
    return flat.empty() ? std::string("Caption") : flat;
}

void setText(Clip& clip, std::string text) {
    auto& source = std::get<TextClipSource>(clip.source);
    source.text = std::move(text);
    source.captionData->fullText = source.text;
    clip.name = clipNameFor(source.text);
}

[[nodiscard]] std::string joined(const std::vector<TimedWord>& words) {
    std::string out;
    for (const TimedWord& w : words) {
        if (!out.empty()) {
            out.push_back(' ');
        }
        out.append(w.text);
    }
    return out;
}

[[nodiscard]] RationalTime toFrames(const RationalTime& t, const Rational& fps) {
    return t.rescaledTo(fps, RoundingMode::Nearest);
}

[[nodiscard]] RationalTime millis(std::int64_t ms) {
    return RationalTime{ms, kMillis};
}

[[nodiscard]] std::int64_t toMillis(const RationalTime& t) {
    return t.rescaledTo(kMillis, RoundingMode::Nearest).value();
}

// Keeps word offsets ordered, at least 20 ms long and inside a cue of `durationMs`.
void fitWords(std::vector<TimedWord>& words, std::int64_t durationMs) {
    if (words.empty()) {
        return;
    }
    const std::int64_t end = toMillis(words.back().startOffset + words.back().duration);
    if (words.front().startOffset.isNegative() || end > durationMs) {
        // Squeeze evenly instead of piling words up at an edge
        const std::int64_t from = std::min<std::int64_t>(0, toMillis(words.front().startOffset));
        const double scale = static_cast<double>(durationMs) /
                             static_cast<double>(std::max<std::int64_t>(1, std::max(end, durationMs) - from));
        for (TimedWord& w : words) {
            const auto start = static_cast<std::int64_t>(
                std::llround(static_cast<double>(toMillis(w.startOffset) - from) * scale));
            const auto length = static_cast<std::int64_t>(
                std::llround(static_cast<double>(toMillis(w.duration)) * scale));
            w.startOffset = millis(std::max<std::int64_t>(0, start));
            w.duration = millis(std::max<std::int64_t>(20, length));
        }
    }
}

// `left` and `right` are copies of one caption, already cut in time. Shares out its text, words and
// translation, with `at` as the first word of `right`.
void divideCaption(Clip& left, Clip& right, std::size_t at) {
    CaptionSegment& leftSegment = *std::get<TextClipSource>(left.source).captionData;
    CaptionSegment& rightSegment = *std::get<TextClipSource>(right.source).captionData;
    const std::vector<TimedWord> words = leftSegment.words;
    const std::string text = std::get<TextClipSource>(left.source).text;
    const std::vector<std::string_view> tokens = splitWords(text);
    const auto split = static_cast<std::ptrdiff_t>(at);
    leftSegment.words.assign(words.begin(), words.begin() + split);
    rightSegment.words.assign(words.begin() + split, words.end());
    for (TimedWord& w : rightSegment.words) {
        w.startOffset = left.timelineStart + w.startOffset - right.timelineStart;
    }
    fitWords(leftSegment.words, toMillis(left.duration));
    fitWords(rightSegment.words, toMillis(right.duration));
    if (tokens.size() == words.size()) { // Keeps line breaks
        const auto rightStart = static_cast<std::size_t>(tokens[at].data() - text.data());
        const auto leftEnd =
            static_cast<std::size_t>(tokens[at - 1].data() - text.data()) + tokens[at - 1].size();
        setText(right, text.substr(rightStart));
        setText(left, text.substr(0, leftEnd));
    } else {
        setText(right, joined(rightSegment.words));
        setText(left, joined(leftSegment.words));
    }
    const std::string whole = leftSegment.translation;
    if (const std::vector<std::string_view> translated = splitWords(whole); !translated.empty()) {
        const std::size_t share = (translated.size() * at + words.size() / 2) / words.size();
        std::string parts[2];
        for (std::size_t i = 0; i < translated.size(); ++i) {
            std::string& part = parts[i < share ? 0 : 1];
            part.append(part.empty() ? "" : " ").append(translated[i]);
        }
        leftSegment.translation = std::move(parts[0]);
        rightSegment.translation = std::move(parts[1]);
    }
}

[[nodiscard]] bool endsSentence(std::string_view word) noexcept {
    for (const std::string_view stop : {".", "!", "?", "\xE0\xA5\xA4", "\xE3\x80\x82", "\xEF\xBC\x81", "\xEF\xBC\x9F", "\xD8\x9F"}) {
        if (word.ends_with(stop)) {
            return true;
        }
    }
    return false;
}

// 2 = same word, 1 = a likely mishearing of it, 0 = different
[[nodiscard]] int wordSimilarity(const std::string& a, const std::string& b) {
    if (a == b) {
        return a.empty() ? 0 : 2;
    }
    const std::size_t n = a.size();
    const std::size_t m = b.size();
    if (n < 4 || m < 4 || n > 64 || m > 64 || std::max(n, m) - std::min(n, m) > std::max(n, m) / 3) {
        return 0;
    }
    std::size_t row[65];
    for (std::size_t j = 0; j <= m; ++j) row[j] = j;
    for (std::size_t i = 1; i <= n; ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= m; ++j) {
            const std::size_t above = row[j];
            row[j] = std::min({above + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0U : 1U)});
            diagonal = above;
        }
    }
    return row[m] * 3 <= std::max(n, m) ? 1 : 0;
}

constexpr std::size_t kUnmatched = std::numeric_limits<std::size_t>::max();

// Best in-order pairing of two word lists. The search is limited to a band around the diagonal so
// that hours of speech stay within 64 MB.
[[nodiscard]] std::vector<std::size_t> pairWords(const std::vector<std::string>& script,
                                                 const std::vector<std::string>& heard) {
    const std::size_t n = script.size();
    const std::size_t m = heard.size();
    std::vector<std::size_t> match(n, kUnmatched);
    if (n == 0 || m == 0) {
        return match;
    }
    constexpr std::size_t kMaxCells = 64ULL * 1024ULL * 1024ULL;
    const std::size_t width = std::min(m + 1, std::max<std::size_t>(64, kMaxCells / (n + 1)));
    const auto bandStart = [&](std::size_t i) {
        const std::size_t center = i * m / n;
        const std::size_t low = center > width / 2 ? center - width / 2 : 0;
        return std::min(low, m + 1 - width);
    };
    enum Step : std::uint8_t { kStop, kPair, kSkipScript, kSkipHeard };
    constexpr int kLow = std::numeric_limits<int>::min() / 2;
    std::vector<std::uint8_t> steps((n + 1) * width, kStop);
    std::vector<int> previous(width, kLow);
    std::vector<int> current(width, kLow);
    const auto at = [&](const std::vector<int>& row, std::size_t start, std::size_t j) {
        return j >= start && j < start + width ? row[j - start] : kLow;
    };
    for (std::size_t i = 0; i <= n; ++i) {
        const std::size_t start = bandStart(i);
        const std::size_t above = i > 0 ? bandStart(i - 1) : 0;
        for (std::size_t j = start; j < start + width; ++j) {
            int best = (i == 0 && j == 0) ? 0 : kLow;
            std::uint8_t step = kStop;
            if (i > 0 && j > 0) {
                const int similarity = wordSimilarity(script[i - 1], heard[j - 1]);
                const int gain = similarity == 2 ? 4 : (similarity == 1 ? 2 : -3);
                if (const int s = at(previous, above, j - 1) + gain; s > best) {
                    best = s;
                    step = kPair;
                }
            }
            if (i > 0) {
                if (const int s = at(previous, above, j) - 1; s > best) {
                    best = s;
                    step = kSkipScript;
                }
            }
            if (j > start) {
                if (const int s = current[j - start - 1] - 1; s > best) {
                    best = s;
                    step = kSkipHeard;
                }
            }
            current[j - start] = best;
            steps[i * width + (j - start)] = step;
        }
        std::swap(previous, current);
    }
    std::size_t i = n;
    std::size_t j = m;
    while (i > 0 || j > 0) {
        switch (steps[i * width + (j - bandStart(i))]) {
            case kPair:
                if (wordSimilarity(script[i - 1], heard[j - 1]) > 0) {
                    match[i - 1] = j - 1;
                }
                --i;
                --j;
                break;
            case kSkipScript: --i; break;
            case kSkipHeard: --j; break;
            default: return match; // Outside the band
        }
    }
    return match;
}

[[nodiscard]] const std::unordered_set<std::string>& commonWords() {
    static const std::unordered_set<std::string> kWords{
        "a", "about", "actually", "after", "again", "all", "also", "always", "am", "an", "and", "any", "are",
        "around", "as", "at", "back", "be", "because", "been", "before", "being", "but", "by", "can", "cant",
        "come", "could", "did", "didnt", "do", "does", "doesnt", "doing", "dont", "down", "even", "every",
        "for", "from", "get", "getting", "go", "going", "gonna", "got", "had", "has", "have", "he", "hello",
        "her", "here", "hes", "hey", "him", "his", "how", "i", "id", "if", "ill", "im", "in", "into", "is",
        "isnt", "it", "its", "ive", "just", "kind", "know", "let", "lets", "like", "little", "look", "lot",
        "made", "make", "many", "maybe", "me", "mean", "more", "most", "much", "my", "need", "no", "not",
        "now", "of", "off", "oh", "ok", "okay", "on", "one", "only", "or", "other", "our", "out", "over",
        "people", "put", "really", "right", "said", "same", "say", "see", "she", "should", "so", "some",
        "something", "still", "such", "sure", "take", "than", "that", "thats", "the", "their", "them", "then",
        "there", "theres", "these", "they", "theyre", "thing", "things", "think", "this", "those", "through",
        "time", "to", "too", "uh", "um", "up", "us", "very", "want", "was", "way", "we", "well", "went",
        "were", "weve", "what", "when", "where", "which", "while", "who", "why", "will", "with", "wont",
        "would", "yeah", "yes", "yet", "you", "youre", "your"};
    return kWords;
}

} // namespace

// ---- Building blocks --------------------------------------------------------------------------

void refreshCaptionTrack(Track& track) {
    if (track.type != TrackType::Caption) {
        return;
    }
    std::stable_sort(track.clips.begin(), track.clips.end(), [](const Clip& a, const Clip& b) noexcept {
        return a.timelineStart < b.timelineStart;
    });
    track.captionCues.clear();
    track.captionCues.reserve(track.clips.size());
    for (const Clip& c : track.clips) {
        const auto* ts = std::get_if<TextClipSource>(&c.source);
        if (ts == nullptr) {
            continue;
        }
        if (ts->captionData.has_value()) {
            track.captionCues.push_back(*ts->captionData);
        } else {
            CaptionSegment seg;
            seg.fullText = ts->text;
            seg.style = ts->style;
            seg.words = SubtitleIo::buildProportionalTimedWords(ts->text, c.duration);
            track.captionCues.push_back(std::move(seg));
        }
    }
}

Result<Track*> captionTrackFor(Sequence& sequence) {
    for (Track& t : sequence.tracks) {
        if (t.type == TrackType::Caption) {
            if (t.locked) {
                return Err(ErrorCode::InvalidState, "Caption track '" + t.id.value() + "' is locked");
            }
            return &t;
        }
    }
    Track track;
    track.id = TrackId{"cc1"};
    for (std::size_t suffix = 2; std::any_of(sequence.tracks.begin(),
                                             sequence.tracks.end(),
                                             [&](const Track& t) { return t.id == track.id; });
         ++suffix) {
        track.id = TrackId{"cc" + std::to_string(suffix)};
    }
    track.name = "CC1  \xE2\x80\xA2  Captions";
    track.type = TrackType::Caption;
    track.visible = true;
    track.syncLock = true;
    // Before the first audio track, so captions are drawn on top of all video tracks
    const auto at = std::find_if(sequence.tracks.begin(), sequence.tracks.end(), [](const Track& t) {
        return t.type == TrackType::Audio;
    });
    return &*sequence.tracks.insert(at, std::move(track));
}

Clip makeCaptionClip(ClipId id,
                     const TimedCaptionCue& cue,
                     const RationalTime& start,
                     const RationalTime& duration,
                     const CaptionStyle& style,
                     Vec2 position) {
    CaptionSegment seg;
    seg.fullText = cue.text;
    seg.style = style;
    seg.translation = cue.translation;
    seg.words = cue.words.empty() ? SubtitleIo::buildProportionalTimedWords(cue.text, duration) : cue.words;
    for (TimedWord& w : seg.words) {
        if (w.startOffset.isNegative()) {
            w.startOffset = RationalTime{0, w.startOffset.rate()};
        }
        if (w.duration.value() <= 0) {
            w.duration = millis(1);
        }
    }

    TextClipSource source;
    source.text = cue.text;
    source.style = style;
    source.captionData = std::move(seg);

    Clip clip;
    clip.id = std::move(id);
    clip.name = clipNameFor(cue.text);
    clip.source = std::move(source);
    clip.timelineStart = start;
    clip.duration = duration;
    clip.sourceIn = RationalTime{0, start.rate()};
    clip.transform.position.setStaticValue(position);
    return clip;
}

void divideCaptionAtCut(Clip& left, Clip& right) {
    auto* source = std::get_if<TextClipSource>(&left.source);
    if (source == nullptr || !source->captionData.has_value() || source->captionData->words.empty()) {
        return;
    }
    const std::vector<TimedWord>& words = source->captionData->words;
    const double cut = (right.timelineStart - left.timelineStart).toSecondsDouble();
    const auto at = static_cast<std::size_t>(std::count_if(words.begin(), words.end(), [&](const TimedWord& w) {
        return w.startOffset.toSecondsDouble() + w.duration.toSecondsDouble() * 0.5 < cut;
    }));
    if (at > 0 && at < words.size()) {
        divideCaption(left, right, at);
    }
}

// ---- Manual captions --------------------------------------------------------------------------

Result<ClipId> addCaptionCue(Project& project,
                             const SequenceId& sequenceId,
                             const RationalTime& start,
                             const RationalTime& duration,
                             std::string_view text,
                             const CaptionStyle& style,
                             Vec2 position) {
    if (splitWords(text).empty()) {
        return Err(ErrorCode::InvalidArgument, "Type some text for the caption");
    }
    const auto seq = findSequence(project, sequenceId);
    if (!seq) return Err(seq.error().code, seq.error().message);
    const ClipId id = makeUniqueClipId(project, kCuePrefix);
    const auto track = captionTrackFor(**seq);
    if (!track) return Err(track.error().code, track.error().message);
    refreshCaptionTrack(**track);

    const Rational fps = (*seq)->frameRate;
    RationalTime at = toFrames(start, fps);
    if (at.isNegative()) {
        at = RationalTime{0, fps};
    }
    RationalTime end = at + std::max(toFrames(duration, fps), RationalTime{1, fps});
    const RationalTime length = end - at;
    for (const Clip& c : (*track)->clips) {
        const TimeRange range = c.timelineRange();
        if (range.end() <= at) {
            continue;
        }
        if (range.start() <= at) {
            at = toFrames(range.end(), fps);
            end = at + length;
        } else {
            end = std::min(end, toFrames(range.start(), fps));
            break;
        }
    }
    if ((end - at).toSecondsDouble() < 0.2) {
        return Err(ErrorCode::InvalidState, "There is no room for another caption here");
    }
    TimedCaptionCue cue;
    cue.text = std::string(text);
    (*track)->clips.push_back(makeCaptionClip(id, cue, at, end - at, style, position));
    refreshCaptionTrack(**track);
    return id;
}

Result<ClipId> splitCaptionCue(Project& project,
                               const SequenceId& sequenceId,
                               const ClipId& cueId,
                               std::size_t firstWordOfNewCue) {
    const auto found = findCue(project, sequenceId, cueId);
    if (!found) return Err(found.error().code, found.error().message);
    Clip& clip = found->clip();
    const std::vector<TimedWord>& words = found->segment().words;
    const std::size_t at = firstWordOfNewCue;
    if (at == 0 || at >= words.size()) {
        return Err(ErrorCode::InvalidArgument, "Choose a word in the middle of the caption to split at");
    }
    const Rational fps = clip.duration.rate();
    const RationalTime oneFrame{1, fps};
    if (clip.duration <= oneFrame) {
        return Err(ErrorCode::InvalidState, "This caption is too short to split");
    }
    const RationalTime cut =
        std::clamp(toFrames(words[at].startOffset, fps), oneFrame, clip.duration - oneFrame);

    Clip right = clip;
    right.id = makeUniqueClipId(project, kCuePrefix);
    right.timelineStart = clip.timelineStart + cut;
    right.duration = clip.duration - cut;
    clip.duration = cut;

    divideCaption(clip, right, at);
    const ClipId id = right.id;
    found->track->clips.push_back(std::move(right));
    refreshCaptionTrack(*found->track);
    return id;
}

Result<void> mergeCaptionCueWithNext(Project& project, const SequenceId& sequenceId, const ClipId& cueId) {
    const auto found = findCue(project, sequenceId, cueId);
    if (!found) return Err(found.error().code, found.error().message);
    Track& track = *found->track;
    if (found->index + 1 >= track.clips.size() ||
        !std::holds_alternative<TextClipSource>(track.clips[found->index + 1].source)) {
        return Err(ErrorCode::InvalidArgument, "There is no caption after this one");
    }
    Clip& first = found->clip();
    Clip& second = track.clips[found->index + 1];
    ensureSegment(second);
    const CaptionSegment& next = *std::get<TextClipSource>(second.source).captionData;
    CaptionSegment& seg = found->segment();
    for (TimedWord w : next.words) {
        w.startOffset = second.timelineStart + w.startOffset - first.timelineStart;
        seg.words.push_back(std::move(w));
    }
    if (!next.translation.empty()) {
        seg.translation += (seg.translation.empty() ? "" : " ") + next.translation;
    }
    first.duration = second.timelineRange().end() - first.timelineStart;
    setText(first, found->text().text + ' ' + std::get<TextClipSource>(second.source).text);
    track.clips.erase(track.clips.begin() + static_cast<std::ptrdiff_t>(found->index + 1));
    refreshCaptionTrack(track);
    return Result<void>::ok();
}

namespace {

// First word of every caption, and the number of words at the end.
[[nodiscard]] std::vector<std::size_t> captionBreaks(const std::vector<TimedWord>& words,
                                                     const CaptionGrouping& grouping) {
    const std::size_t maxWords = std::max<std::size_t>(1, grouping.maxWords);
    const std::size_t maxLength = std::max<std::size_t>(1, grouping.maxCodepoints);
    std::vector<std::size_t> out{0};
    std::size_t length = 0;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::size_t added = countCodepoints(words[i].text);
        if (i > out.back()) {
            const TimedWord& before = words[i - 1];
            const double pause = (words[i].startOffset - before.startOffset - before.duration).toSecondsDouble();
            if (i - out.back() >= maxWords || length + 1 + added > maxLength ||
                pause >= grouping.pauseSeconds || (grouping.breakAtSentences && endsSentence(before.text))) {
                out.push_back(i);
                length = 0;
            }
        }
        length += added + (i > out.back() ? 1U : 0U);
    }
    out.push_back(words.size());
    return out;
}

} // namespace

std::vector<TimedCaptionCue> groupWords(const std::vector<TimedWord>& words, const CaptionGrouping& grouping) {
    std::vector<TimedCaptionCue> out;
    if (words.empty()) {
        return out;
    }
    const std::vector<std::size_t> breaks = captionBreaks(words, grouping);
    for (std::size_t b = 0; b + 1 < breaks.size(); ++b) {
        TimedCaptionCue cue;
        cue.words.assign(words.begin() + static_cast<std::ptrdiff_t>(breaks[b]),
                         words.begin() + static_cast<std::ptrdiff_t>(breaks[b + 1]));
        cue.startTime = cue.words.front().startOffset;
        cue.duration = cue.words.back().startOffset + cue.words.back().duration - cue.startTime;
        for (TimedWord& w : cue.words) {
            w.startOffset = w.startOffset - cue.startTime;
        }
        cue.text = joined(cue.words);
        out.push_back(std::move(cue));
    }
    return out;
}

Result<void> placeCaptionCues(Project& project,
                              const SequenceId& sequenceId,
                              const TimeRange& range,
                              const std::vector<TimedCaptionCue>& cues,
                              const CaptionStyle& style,
                              Vec2 position) {
    const auto seq = findSequence(project, sequenceId);
    if (!seq) return Err(seq.error().code, seq.error().message);
    const auto found = captionTrackFor(**seq);
    if (!found) return Err(found.error().code, found.error().message);
    Track& track = **found;
    std::erase_if(track.clips, [&](const Clip& c) {
        return c.timelineStart < range.end() && c.timelineRange().end() > range.start();
    });
    refreshCaptionTrack(track);

    std::vector<TimedCaptionCue> sorted = cues;
    std::stable_sort(sorted.begin(), sorted.end(), [](const TimedCaptionCue& a, const TimedCaptionCue& b) {
        return a.startTime < b.startTime;
    });
    const Rational fps = (*seq)->frameRate;
    RationalTime free{0, fps};
    std::optional<RationalTime> limit; // Start of the first caption after the range
    for (const Clip& c : track.clips) {
        if (c.timelineStart < range.start()) {
            free = std::max(free, c.timelineRange().end());
        } else if (!limit.has_value() || c.timelineStart < *limit) {
            limit = c.timelineStart;
        }
    }
    for (const TimedCaptionCue& cue : sorted) {
        const RationalTime start = std::max(free, toFrames(cue.startTime, fps));
        RationalTime end = std::max(toFrames(cue.endTime(), fps), start + RationalTime{1, fps});
        if (limit.has_value()) {
            end = std::min(end, *limit);
        }
        if (cue.text.empty() || end <= start) {
            continue;
        }
        track.clips.push_back(
            makeCaptionClip(makeUniqueClipId(project, kCuePrefix), cue, start, end - start, style, position));
        free = end;
    }
    refreshCaptionTrack(track);
    return Result<void>::ok();
}

Result<std::size_t> regroupCaptions(Project& project,
                                    const SequenceId& sequenceId,
                                    const CaptionGrouping& grouping) {
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    Track& track = *cues->front().track;
    std::vector<TimedWord> words; // Absolute times
    RationalTime lastEnd{0, kMillis};
    for (const CueRef& cue : *cues) {
        if (cue.track != &track) {
            continue;
        }
        if (!cue.segment().translation.empty()) {
            return Err(ErrorCode::InvalidState,
                       "Remove the translations first: they belong to the captions as they are now");
        }
        for (TimedWord w : cue.segment().words) {
            w.startOffset = millis(toMillis(cue.clip().timelineStart + w.startOffset));
            words.push_back(std::move(w));
        }
        lastEnd = cue.clip().timelineRange().end();
    }
    if (words.empty()) {
        return Err(ErrorCode::InvalidState, "The captions have no words");
    }

    const Clip model = track.clips.front();
    const Rational fps = model.duration.rate();
    std::vector<Clip> clips;
    std::unordered_set<std::string> used;
    for (const auto& [id, seq] : project.sequences) {
        for (const Track& t : seq.tracks) {
            if (&t == &track) continue;
            for (const Clip& c : t.clips) used.insert(c.id.value());
        }
    }
    std::size_t nextId = 1;
    RationalTime free{0, fps};
    const auto emit = [&](std::size_t first, std::size_t end) {
        std::vector<TimedWord> group(words.begin() + static_cast<std::ptrdiff_t>(first),
                                     words.begin() + static_cast<std::ptrdiff_t>(end));
        const RationalTime start = std::max(free, toFrames(group.front().startOffset, fps));
        // Stays on screen until the next word when that comes soon
        RationalTime until = group.back().startOffset + group.back().duration;
        if (end < words.size()) {
            const RationalTime next = words[end].startOffset;
            until = (next - until).toSecondsDouble() <= 0.3 ? next : until;
        } else {
            until = std::max(until, lastEnd);
        }
        const RationalTime stop = std::max(toFrames(until, fps), start + RationalTime{1, fps});
        Clip clip = model;
        do {
            clip.id = ClipId{std::string(kCuePrefix) + std::to_string(nextId++)};
        } while (used.contains(clip.id.value()));
        clip.timelineStart = start;
        clip.duration = stop - start;
        for (TimedWord& w : group) {
            w.startOffset = w.startOffset - start;
        }
        fitWords(group, toMillis(clip.duration));
        ensureSegment(clip);
        setText(clip, joined(group));
        std::get<TextClipSource>(clip.source).captionData->words = std::move(group);
        free = stop;
        clips.push_back(std::move(clip));
    };
    const std::vector<std::size_t> breaks = captionBreaks(words, grouping);
    for (std::size_t b = 0; b + 1 < breaks.size(); ++b) {
        emit(breaks[b], breaks[b + 1]);
    }
    track.clips = std::move(clips);
    track.transitions.clear();
    refreshCaptionTrack(track);
    return track.clips.size();
}

// ---- Timing -----------------------------------------------------------------------------------

Result<void> setCaptionCueTiming(Project& project,
                                 const SequenceId& sequenceId,
                                 const ClipId& cueId,
                                 const RationalTime& start,
                                 const RationalTime& duration) {
    const auto found = findCue(project, sequenceId, cueId);
    if (!found) return Err(found.error().code, found.error().message);
    Clip& clip = found->clip();
    const std::vector<Clip>& clips = found->track->clips;
    const Rational fps = project.sequences.at(sequenceId).frameRate;
    const RationalTime oneFrame{1, fps};
    const RationalTime floor =
        found->index > 0 ? toFrames(clips[found->index - 1].timelineRange().end(), fps) : RationalTime{0, fps};
    RationalTime from = std::max(toFrames(start, fps), floor);
    RationalTime to = std::max(toFrames(start + duration, fps), from + oneFrame);
    if (found->index + 1 < clips.size()) {
        const RationalTime ceiling = toFrames(clips[found->index + 1].timelineStart, fps);
        to = std::min(to, ceiling);
        from = std::max(floor, std::min(from, to - oneFrame));
        if (from >= to) {
            return Err(ErrorCode::InvalidState, "There is no room between the neighbouring captions");
        }
    }
    const bool moved = from != clip.timelineStart && to - from == clip.duration;
    if (!moved) { // Edges move over words that stay where they are spoken
        for (TimedWord& w : found->segment().words) {
            w.startOffset = millis(toMillis(clip.timelineStart + w.startOffset - from));
        }
    }
    clip.timelineStart = from;
    clip.duration = to - from;
    fitWords(found->segment().words, toMillis(clip.duration));
    refreshCaptionTrack(*found->track);
    return Result<void>::ok();
}

Result<void> setCaptionWordTiming(Project& project,
                                  const SequenceId& sequenceId,
                                  const CaptionWordRef& word,
                                  const RationalTime& startOffset,
                                  const RationalTime& duration) {
    const auto found = findCue(project, sequenceId, word.cueId);
    if (!found) return Err(found.error().code, found.error().message);
    std::vector<TimedWord>& words = found->segment().words;
    if (word.wordIndex >= words.size()) {
        return Err(ErrorCode::OutOfRange, "This caption has fewer words");
    }
    constexpr std::int64_t kShortest = 20;
    const std::size_t i = word.wordIndex;
    const std::int64_t low = i > 0 ? toMillis(words[i - 1].startOffset) + kShortest : 0;
    const std::int64_t high =
        i + 1 < words.size() ? toMillis(words[i + 1].startOffset) : toMillis(found->clip().duration);
    if (high - low < kShortest) {
        return Err(ErrorCode::InvalidState, "There is no room between the neighbouring words");
    }
    const std::int64_t from = std::clamp(toMillis(startOffset), low, high - kShortest);
    const std::int64_t length = std::clamp(toMillis(duration), kShortest, high - from);
    words[i].startOffset = millis(from);
    words[i].duration = millis(length);
    if (i > 0) { // The word before ends when this one starts
        TimedWord& before = words[i - 1];
        const std::int64_t beforeStart = toMillis(before.startOffset);
        before.duration = millis(std::min(toMillis(before.duration), from - beforeStart));
    }
    refreshCaptionTrack(*found->track);
    return Result<void>::ok();
}

Result<void> retimeCaptions(Project& project,
                            const SequenceId& sequenceId,
                            double scale,
                            double offsetSeconds,
                            const RationalTime& from) {
    if (!std::isfinite(scale) || scale < 0.1 || scale > 10.0 || !std::isfinite(offsetSeconds)) {
        return Err(ErrorCode::InvalidArgument, "Captions cannot be stretched that far");
    }
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    const Rational fps = project.sequences.at(sequenceId).frameRate;
    const auto mapped = [&](const RationalTime& t) {
        const double seconds = t.toSecondsDouble() * scale + offsetSeconds;
        return RationalTime{std::llround(seconds * fps.toDouble()), fps};
    };
    const RationalTime oneFrame{1, fps};
    const Track* track = nullptr;
    RationalTime free{0, fps};
    std::size_t changed = 0;
    for (const CueRef& cue : *cues) {
        if (cue.track != track) {
            track = cue.track;
            free = RationalTime{0, fps};
        }
        Clip& clip = cue.clip();
        if (clip.timelineStart >= from) {
            const RationalTime end = mapped(clip.timelineRange().end());
            const RationalTime start = std::max(free, mapped(clip.timelineStart));
            if (end < start + oneFrame) {
                return Err(ErrorCode::InvalidArgument,
                           free.isZero() ? "The captions would move before the start of the timeline"
                                         : "The captions would run into the ones before them");
            }
            for (TimedWord& w : cue.segment().words) {
                w.startOffset = millis(std::llround(w.startOffset.toSecondsDouble() * scale * 1000.0));
                w.duration = millis(
                    std::max<std::int64_t>(20, std::llround(w.duration.toSecondsDouble() * scale * 1000.0)));
            }
            clip.timelineStart = start;
            clip.duration = end - start;
            fitWords(cue.segment().words, toMillis(clip.duration));
            ++changed;
        }
        free = std::max(free, toFrames(clip.timelineRange().end(), fps));
    }
    if (changed == 0) {
        return Err(ErrorCode::InvalidArgument, "There are no captions after the playhead");
    }
    refreshAll(*cues);
    return Result<void>::ok();
}

std::vector<TimedWord> absoluteWords(const std::vector<TimedCaptionCue>& cues) {
    std::vector<TimedWord> out;
    for (const TimedCaptionCue& cue : cues) {
        for (TimedWord w : cue.words) {
            w.startOffset = cue.startTime + w.startOffset;
            out.push_back(std::move(w));
        }
    }
    return out;
}

Result<std::vector<TimedWord>> alignWordsToSpeech(const std::vector<std::string>& scriptWords,
                                                  const std::vector<TimedWord>& recognized) {
    std::vector<std::string> script;
    std::vector<std::string> heard;
    script.reserve(scriptWords.size());
    heard.reserve(recognized.size());
    for (const std::string& w : scriptWords) script.push_back(normalizedWord(w));
    for (const TimedWord& w : recognized) heard.push_back(normalizedWord(w.text));
    const std::vector<std::size_t> match = pairWords(script, heard);
    const auto matched = static_cast<std::size_t>(
        std::count_if(match.begin(), match.end(), [](std::size_t m) { return m != kUnmatched; }));
    if (matched == 0 || matched * 5 < script.size()) {
        return Err(ErrorCode::InvalidState, "The text and the speech have too few words in common");
    }

    std::vector<TimedWord> out(script.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i].text = scriptWords[i];
        if (match[i] != kUnmatched) {
            const TimedWord& w = recognized[match[i]];
            out[i].startOffset = millis(toMillis(w.startOffset));
            out[i].duration = millis(std::max<std::int64_t>(20, toMillis(w.duration)));
            out[i].confidence = w.confidence;
        }
    }
    // Each run of unheard words shares the silence between the words around it by length
    for (std::size_t i = 0; i < out.size();) {
        if (match[i] != kUnmatched) {
            ++i;
            continue;
        }
        std::size_t end = i;
        std::int64_t weight = 0;
        while (end < out.size() && match[end] == kUnmatched) {
            weight += static_cast<std::int64_t>(std::max<std::size_t>(1, countCodepoints(out[end].text)));
            ++end;
        }
        const std::int64_t wanted = weight * 70; // About how long it takes to say them
        std::int64_t from = 0;
        std::int64_t to = 0;
        if (i > 0) {
            from = toMillis(out[i - 1].startOffset + out[i - 1].duration);
            to = from + wanted;
            if (end < out.size()) {
                to = std::min(to, toMillis(out[end].startOffset));
            }
        } else {
            to = toMillis(out[end].startOffset);
            from = std::max<std::int64_t>(0, to - wanted);
        }
        const auto needed = static_cast<std::int64_t>(end - i) * 20;
        if (to - from < needed && i > 0) { // No silence there: take time from the word before
            TimedWord& before = out[i - 1];
            const std::int64_t start = toMillis(before.startOffset);
            from = std::max(start + 20, to - std::max(needed, (to - start) / 2));
            before.duration = millis(std::max<std::int64_t>(20, from - start));
        }
        to = std::max(to, from + needed);
        std::int64_t done = 0;
        for (std::size_t k = i; k < end; ++k) {
            const auto share = static_cast<std::int64_t>(std::max<std::size_t>(1, countCodepoints(out[k].text)));
            const std::int64_t a = from + (to - from) * done / weight;
            done += share;
            const std::int64_t b = from + (to - from) * done / weight;
            out[k].startOffset = millis(a);
            out[k].duration = millis(std::max<std::int64_t>(1, b - a));
            out[k].confidence = 0.0f;
        }
        i = end;
    }
    for (std::size_t i = 1; i < out.size(); ++i) { // Squeezed runs can reach past the next word
        const RationalTime earliest = out[i - 1].startOffset + millis(1);
        if (out[i].startOffset < earliest) {
            out[i].startOffset = earliest;
        }
    }
    return out;
}

namespace {

// Start and end on screen for a cue whose words are said at `words[first, first + count)`.
struct CueSpan {
    std::int64_t start = 0;
    std::int64_t end = 0;
};

[[nodiscard]] CueSpan spanOfWords(const std::vector<TimedWord>& words, std::size_t first, std::size_t count) {
    const TimedWord& last = words[first + count - 1];
    CueSpan span{toMillis(words[first].startOffset), toMillis(last.startOffset + last.duration) + 250};
    if (first + count < words.size()) {
        span.end = std::min(span.end, toMillis(words[first + count].startOffset));
    }
    span.end = std::max(span.end, span.start + 40);
    return span;
}

} // namespace

Result<void> syncCaptionsToSpeech(Project& project,
                                  const SequenceId& sequenceId,
                                  const std::vector<TimedCaptionCue>& recognized) {
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    Track& track = *cues->front().track;
    std::vector<std::string> script;
    for (const CueRef& cue : *cues) {
        if (cue.track == &track) {
            for (const TimedWord& w : cue.segment().words) script.push_back(w.text);
        }
    }
    const auto aligned = alignWordsToSpeech(script, absoluteWords(recognized));
    if (!aligned) return Err(aligned.error().code, aligned.error().message);

    const Rational fps = project.sequences.at(sequenceId).frameRate;
    std::size_t next = 0;
    RationalTime free{0, fps};
    for (const CueRef& cue : *cues) {
        std::vector<TimedWord>& words = cue.segment().words;
        if (cue.track != &track || words.empty()) {
            continue;
        }
        const CueSpan span = spanOfWords(*aligned, next, words.size());
        Clip& clip = cue.clip();
        clip.timelineStart = std::max(free, toFrames(millis(span.start), fps));
        const RationalTime end =
            std::max(toFrames(millis(span.end), fps), clip.timelineStart + RationalTime{1, fps});
        clip.duration = end - clip.timelineStart;
        for (TimedWord& w : words) {
            const TimedWord& spoken = (*aligned)[next++];
            w.startOffset = millis(toMillis(spoken.startOffset - clip.timelineStart));
            w.duration = spoken.duration;
        }
        fitWords(words, toMillis(clip.duration));
        free = end;
    }
    refreshCaptionTrack(track);
    return Result<void>::ok();
}

Result<std::vector<TimedCaptionCue>> cuesFromScript(std::string_view script,
                                                    const std::vector<TimedCaptionCue>& recognized) {
    std::vector<TimedCaptionCue> cues;
    std::vector<std::string> words;
    std::vector<std::size_t> counts;
    for (std::size_t pos = 0; pos <= script.size();) {
        const std::size_t end = std::min(script.find('\n', pos), script.size());
        const std::vector<std::string_view> line = splitWords(script.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || (line.front().front() == '[' && line.back().back() == ']')) {
            continue;
        }
        TimedCaptionCue cue;
        for (const std::string_view w : line) {
            cue.text.append(cue.text.empty() ? "" : " ").append(w);
            words.emplace_back(w);
        }
        counts.push_back(line.size());
        cues.push_back(std::move(cue));
    }
    if (cues.empty()) {
        return Err(ErrorCode::InvalidArgument, "Paste the text first");
    }
    const auto aligned = alignWordsToSpeech(words, absoluteWords(recognized));
    if (!aligned) return Err(aligned.error().code, aligned.error().message);
    std::size_t next = 0;
    for (std::size_t i = 0; i < cues.size(); ++i) {
        const CueSpan span = spanOfWords(*aligned, next, counts[i]);
        cues[i].startTime = millis(span.start);
        cues[i].duration = millis(span.end - span.start);
        for (std::size_t k = 0; k < counts[i]; ++k) {
            TimedWord w = (*aligned)[next++];
            w.startOffset = w.startOffset - cues[i].startTime;
            cues[i].words.push_back(std::move(w));
        }
        fitWords(cues[i].words, span.end - span.start);
    }
    return cues;
}

// ---- Keywords ---------------------------------------------------------------------------------

Result<void> setWordsEmphasized(Project& project,
                                const SequenceId& sequenceId,
                                const std::vector<CaptionWordRef>& words,
                                bool emphasized) {
    for (const CaptionWordRef& ref : words) {
        const auto found = findCue(project, sequenceId, ref.cueId);
        if (!found) return Err(found.error().code, found.error().message);
        std::vector<TimedWord>& list = found->segment().words;
        if (ref.wordIndex >= list.size()) {
            return Err(ErrorCode::OutOfRange, "This caption has fewer words");
        }
        list[ref.wordIndex].emphasized = emphasized;
        refreshCaptionTrack(*found->track);
    }
    return Result<void>::ok();
}

Result<std::size_t> highlightKeywords(Project& project,
                                      const SequenceId& sequenceId,
                                      const std::vector<std::string>& keywords) {
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    std::vector<std::vector<std::string>> phrases;
    for (const std::string& keyword : keywords) {
        std::vector<std::string> phrase;
        for (const std::string_view w : splitWords(keyword)) {
            if (std::string n = normalizedWord(w); !n.empty()) {
                phrase.push_back(std::move(n));
            }
        }
        if (!phrase.empty()) {
            phrases.push_back(std::move(phrase));
        }
    }
    std::size_t marked = 0;
    for (const CueRef& cue : *cues) {
        std::vector<TimedWord>& words = cue.segment().words;
        std::vector<std::string> normalized;
        for (TimedWord& w : words) {
            normalized.push_back(normalizedWord(w.text));
            w.emphasized = false;
        }
        for (const std::vector<std::string>& phrase : phrases) {
            for (std::size_t i = 0; i + phrase.size() <= words.size(); ++i) {
                if (std::equal(phrase.begin(), phrase.end(), normalized.begin() + static_cast<std::ptrdiff_t>(i))) {
                    for (std::size_t k = 0; k < phrase.size(); ++k) words[i + k].emphasized = true;
                }
            }
        }
        marked += static_cast<std::size_t>(
            std::count_if(words.begin(), words.end(), [](const TimedWord& w) { return w.emphasized; }));
    }
    refreshAll(*cues);
    return marked;
}

std::vector<std::string> suggestKeywords(const Sequence& sequence, std::size_t maxCount) {
    struct Candidate {
        std::string shown;
        double score = 0.0;
        std::size_t count = 0;
        std::size_t order = 0;
        bool special = false; // A name or a number
    };
    std::unordered_map<std::string, Candidate> candidates;
    for (const TimedCaptionCue& cue : extractCaptionCuesFromSequence(sequence)) {
        bool sentenceStart = true;
        for (const std::string_view word : splitWords(cue.text)) {
            const std::string normalized = normalizedWord(word);
            const bool digit = !normalized.empty() && normalized.front() >= '0' && normalized.front() <= '9';
            const bool capital = !sentenceStart && word.front() >= 'A' && word.front() <= 'Z';
            sentenceStart = endsSentence(word);
            if ((countCodepoints(normalized) < 4 && !digit) || commonWords().contains(normalized)) {
                continue;
            }
            Candidate& c = candidates[normalized];
            if (c.count++ == 0) {
                c.order = candidates.size();
                c.shown = std::string(word);
                while (!c.shown.empty() && static_cast<unsigned char>(c.shown.back()) < 0x80 &&
                       normalizedWord(std::string_view(&c.shown.back(), 1)).empty()) {
                    c.shown.pop_back(); // Punctuation after the word
                }
            }
            c.special = c.special || digit || capital;
        }
    }
    std::vector<Candidate> ranked;
    for (auto& [normalized, c] : candidates) {
        const auto letters = static_cast<double>(std::min<std::size_t>(12, countCodepoints(normalized)));
        c.score = std::log1p(static_cast<double>(c.count)) * letters * (c.special ? 1.6 : 1.0);
        ranked.push_back(std::move(c));
    }
    std::sort(ranked.begin(), ranked.end(), [](const Candidate& a, const Candidate& b) {
        return a.score != b.score ? a.score > b.score : a.order < b.order;
    });
    ranked.resize(std::min(ranked.size(), maxCount));
    std::vector<std::string> out;
    for (Candidate& c : ranked) out.push_back(std::move(c.shown));
    return out;
}

// ---- Translations -----------------------------------------------------------------------------

Result<void> setCaptionTranslation(Project& project,
                                   const SequenceId& sequenceId,
                                   const ClipId& cueId,
                                   std::string_view translation) {
    const auto found = findCue(project, sequenceId, cueId);
    if (!found) return Err(found.error().code, found.error().message);
    found->segment().translation = std::string(translation);
    refreshCaptionTrack(*found->track);
    return Result<void>::ok();
}

Result<std::size_t> attachTranslations(Project& project,
                                       const SequenceId& sequenceId,
                                       const std::vector<TimedCaptionCue>& translated) {
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    // Each translated text goes to the one caption it shares the most time with
    std::vector<std::string> texts(cues->size());
    for (const TimedCaptionCue& t : translated) {
        const TimeRange range{t.startTime, t.duration};
        std::size_t best = cues->size();
        double bestSeconds = 0.0;
        for (std::size_t i = 0; i < cues->size(); ++i) {
            const auto shared = (*cues)[i].clip().timelineRange().intersected(range);
            const double seconds = shared.has_value() ? shared->duration().toSecondsDouble() : 0.0;
            if (seconds > bestSeconds + 1e-6) {
                bestSeconds = seconds;
                best = i;
            }
        }
        if (best < cues->size() && !t.text.empty()) {
            texts[best] += (texts[best].empty() ? "" : " ") + t.text;
        }
    }
    std::size_t count = 0;
    for (std::size_t i = 0; i < cues->size(); ++i) {
        if (!texts[i].empty()) {
            (*cues)[i].segment().translation = std::move(texts[i]);
            ++count;
        }
    }
    if (count == 0) {
        return Err(ErrorCode::InvalidArgument, "None of the texts is on screen together with a caption");
    }
    refreshAll(*cues);
    return count;
}

Result<void> clearTranslations(Project& project, const SequenceId& sequenceId) {
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    for (const CueRef& cue : *cues) {
        cue.segment().translation.clear();
        cue.segment().languages = CaptionLanguages::Both;
    }
    refreshAll(*cues);
    return Result<void>::ok();
}

Result<void> setCaptionLanguages(Project& project, const SequenceId& sequenceId, CaptionLanguages languages) {
    const auto cues = allCues(project, sequenceId);
    if (!cues) return Err(cues.error().code, cues.error().message);
    for (const CueRef& cue : *cues) {
        cue.segment().languages = languages;
    }
    refreshAll(*cues);
    return Result<void>::ok();
}

} // namespace cutpro::core
