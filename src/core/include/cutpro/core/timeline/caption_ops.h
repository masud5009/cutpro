#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/core/time/time_range.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Edits of caption cues, the text clips on `TrackType::Caption` tracks. Run them inside an
// `EditTracksCommand` to make them undoable. Locked caption tracks are never changed.
namespace cutpro::core {

struct CaptionWordRef {
    ClipId cueId;
    std::size_t wordIndex = 0;

    [[nodiscard]] friend bool operator==(const CaptionWordRef&, const CaptionWordRef&) = default;
};

// Sorts a caption track and rebuilds `Track::captionCues` from its clips.
void refreshCaptionTrack(Track& track);

// The first caption track. Adds one above the picture tracks when there is none.
[[nodiscard]] Result<Track*> captionTrackFor(Sequence& sequence);

[[nodiscard]] Clip makeCaptionClip(ClipId id,
                                   const TimedCaptionCue& cue,
                                   const RationalTime& start,
                                   const RationalTime& duration,
                                   const CaptionStyle& style,
                                   Vec2 position);

// Shares out the words of a caption that was cut in two. `left` and `right` hold its full text on entry.
// A cut without words on both sides leaves the text on both.
void divideCaptionAtCut(Clip& left, Clip& right);

// ---- Manual captions ----

// Types a caption in by hand. It starts at `start`, or after the captions already there, and gets
// shorter when the next one comes sooner. Returns the new cue.
[[nodiscard]] Result<ClipId> addCaptionCue(Project& project,
                                           const SequenceId& sequenceId,
                                           const RationalTime& start,
                                           const RationalTime& duration,
                                           std::string_view text,
                                           const CaptionStyle& style,
                                           Vec2 position);

// Starts a new cue at the given word. Returns it.
[[nodiscard]] Result<ClipId> splitCaptionCue(Project& project,
                                             const SequenceId& sequenceId,
                                             const ClipId& cueId,
                                             std::size_t firstWordOfNewCue);

[[nodiscard]] Result<void> mergeCaptionCueWithNext(Project& project,
                                                   const SequenceId& sequenceId,
                                                   const ClipId& cueId);

struct CaptionGrouping {
    std::size_t maxWords = 7;
    std::size_t maxCodepoints = 42;
    double pauseSeconds = 0.45; // A longer silence starts a new caption
    bool breakAtSentences = true;
};

// The same words, with absolute times, as cues.
[[nodiscard]] std::vector<TimedCaptionCue> groupWords(const std::vector<TimedWord>& words,
                                                      const CaptionGrouping& grouping);

// Puts cues on the caption track in place of the captions that are in `range` now. Captions outside
// of it are not touched.
[[nodiscard]] Result<void> placeCaptionCues(Project& project,
                                            const SequenceId& sequenceId,
                                            const TimeRange& range,
                                            const std::vector<TimedCaptionCue>& cues,
                                            const CaptionStyle& style,
                                            Vec2 position);

// Deals all words out again into captions of at most `maxWords` words, 1 for word-by-word captions.
// Returns the number of captions.
[[nodiscard]] Result<std::size_t> regroupCaptions(Project& project,
                                                  const SequenceId& sequenceId,
                                                  const CaptionGrouping& grouping);

// ---- Timing ----

// Moves and resizes one cue without letting it overlap its neighbours. Its words keep their
// place in time when only the edges move apart, and are squeezed in when it gets too short.
[[nodiscard]] Result<void> setCaptionCueTiming(Project& project,
                                               const SequenceId& sequenceId,
                                               const ClipId& cueId,
                                               const RationalTime& start,
                                               const RationalTime& duration);

// `startOffset` counts from the start of the cue. Words cannot pass each other.
[[nodiscard]] Result<void> setCaptionWordTiming(Project& project,
                                                const SequenceId& sequenceId,
                                                const CaptionWordRef& word,
                                                const RationalTime& startOffset,
                                                const RationalTime& duration);

// Moves each cue starting at or after `from` to `time * scale + offset`.
[[nodiscard]] Result<void> retimeCaptions(Project& project,
                                          const SequenceId& sequenceId,
                                          double scale,
                                          double offsetSeconds,
                                          const RationalTime& from);

// Gives each script word the time at which `recognized` (absolute times) says it. Words that were not
// recognized are placed between their neighbours. Fails when the texts have too little in common.
[[nodiscard]] Result<std::vector<TimedWord>> alignWordsToSpeech(
    const std::vector<std::string>& scriptWords,
    const std::vector<TimedWord>& recognized);

// Absolute word times of a list of cues.
[[nodiscard]] std::vector<TimedWord> absoluteWords(const std::vector<TimedCaptionCue>& cues);

// Keeps the wording of all captions and moves them to where the words are spoken.
[[nodiscard]] Result<void> syncCaptionsToSpeech(Project& project,
                                                const SequenceId& sequenceId,
                                                const std::vector<TimedCaptionCue>& recognized);

// One cue per line of a script or lyric sheet. Blank lines and headings such as "[Chorus]" are
// left out.
[[nodiscard]] Result<std::vector<TimedCaptionCue>> cuesFromScript(
    std::string_view script,
    const std::vector<TimedCaptionCue>& recognized);

// ---- Keywords ----

[[nodiscard]] Result<void> setWordsEmphasized(Project& project,
                                              const SequenceId& sequenceId,
                                              const std::vector<CaptionWordRef>& words,
                                              bool emphasized);

// Marks every occurrence of the keywords, which can be phrases, and unmarks all other words.
// Returns how many words are marked.
[[nodiscard]] Result<std::size_t> highlightKeywords(Project& project,
                                                    const SequenceId& sequenceId,
                                                    const std::vector<std::string>& keywords);

// Words that matter most in the captions, judged by how often they occur, their length, and
// whether they are names or numbers. English filler words are skipped.
[[nodiscard]] std::vector<std::string> suggestKeywords(const Sequence& sequence, std::size_t maxCount);

// ---- Translations ----

[[nodiscard]] Result<void> setCaptionTranslation(Project& project,
                                                 const SequenceId& sequenceId,
                                                 const ClipId& cueId,
                                                 std::string_view translation);

// Gives every caption the texts of `translated` that are on screen at the same time, e.g. from a
// subtitle file in another language. Returns how many captions got one.
[[nodiscard]] Result<std::size_t> attachTranslations(Project& project,
                                                     const SequenceId& sequenceId,
                                                     const std::vector<TimedCaptionCue>& translated);

[[nodiscard]] Result<void> clearTranslations(Project& project, const SequenceId& sequenceId);

[[nodiscard]] Result<void> setCaptionLanguages(Project& project,
                                               const SequenceId& sequenceId,
                                               CaptionLanguages languages);

} // namespace cutpro::core
