#pragma once

#include <cutpro/core/model/project.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/core/timeline/caption_ops.h>

#include <cstddef>
#include <string>
#include <vector>

// Editing the video by its words: the captions are the transcript, and removing words removes the
// time in which they are spoken.
namespace cutpro::core {

struct TranscriptWord {
    CaptionWordRef ref;
    std::string text;
    RationalTime start{0, Rational{1000, 1}}; // Timeline time
    RationalTime end{0, Rational{1000, 1}};
    bool emphasized = false;
    bool filler = false; // "um", "uh", ...
};

// Words of all captions in the order they are spoken.
[[nodiscard]] std::vector<TranscriptWord> transcriptWords(const Sequence& sequence);

// Hesitation sounds only. Real words that are often used as fillers ("like", "so") do not count.
[[nodiscard]] bool isFillerWord(std::string_view word);

// Times to cut to remove these words. The short gap after a word goes with it, and words next to
// each other are cut in one piece.
[[nodiscard]] std::vector<TimeRange> timeOfWords(const std::vector<TranscriptWord>& transcript,
                                                 const std::vector<CaptionWordRef>& words);

// Silences between words longer than `minSeconds`, minus the `keepSeconds` that stay.
[[nodiscard]] std::vector<TimeRange> pausesBetweenWords(const std::vector<TranscriptWord>& transcript,
                                                        double minSeconds,
                                                        double keepSeconds);

// Cuts the ranges out of the timeline and closes the gaps. Video and audio clips are cut. Titles,
// stickers, effects and captions spanning a cut stay whole and get shorter, and so does music: a
// clip on a track named "Music" or one that ducks under voices plays on through the cut. Locked
// tracks and tracks without sync lock do not move. Returns the time removed.
[[nodiscard]] Result<RationalTime> removeTimeRanges(Project& project,
                                                    const SequenceId& sequenceId,
                                                    const std::vector<TimeRange>& ranges);

} // namespace cutpro::core
