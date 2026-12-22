#pragma once

#include <cutpro/ai/captions/whisper_backend.h>
#include <cutpro/core/serialization/subtitle_io.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace cutpro::ai {

struct CaptionSegmentationConfig {
    std::size_t maxWordsPerCue = 7;
    std::size_t maxCodepointsPerCue = 42;
    std::int64_t maxCueDurationMs = 4000;
    std::int64_t pauseSplitThresholdMs = 450;
    core::RationalTime timelineOffset{0, core::Rational{1000, 1}};
};

// Deterministic UTF-8 / Bangla-safe token reassembler & word-level subtitle cue builder.
class WordLevelAligner {
public:
    // Reassembles raw Whisper byte-level BPE tokens so multi-byte UTF-8 sequences (such as
    // 3-byte Bangla characters or 4-byte Emoji split across multiple BPE tokens) are joined
    // onto valid UTF-8 codepoint boundaries while merging start/end timestamps.
    [[nodiscard]] static std::vector<RawWhisperToken> reassembleValidUtf8Tokens(
        std::span<const RawWhisperToken> rawTokens);

    // Groups valid UTF-8 tokens into word-timed `TimedCaptionCue` segments respecting natural
    // speech pauses, max words/codepoints per cue, and `config.timelineOffset`.
    [[nodiscard]] static std::vector<core::TimedCaptionCue> alignToCues(
        std::span<const RawWhisperToken> tokens,
        const CaptionSegmentationConfig& config = {});
};

} // namespace cutpro::ai
