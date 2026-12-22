#pragma once

#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

struct TimedCaptionCue {
    RationalTime startTime{0, Rational{1000, 1}};
    RationalTime duration{0, Rational{1000, 1}};
    std::string text;               // UTF-8 (supports multi-line `\n`, Bangla/Unicode, Emoji)
    std::vector<TimedWord> words{}; // Word-level offsets relative to `startTime` (`[0, duration]`)

    [[nodiscard]] RationalTime endTime() const noexcept { return startTime + duration; }

    [[nodiscard]] friend bool operator==(const TimedCaptionCue&,
                                         const TimedCaptionCue&) noexcept = default;
};

// Pure C++20 SubRip (`.srt`) and WebVTT (`.vtt`) serializer & parser with UTF-8 BOM handling,
// Bangla/Unicode multi-byte codepoint counting, and exact millisecond `RationalTime` timestamps.
class SubtitleIo {
public:
    [[nodiscard]] static std::string formatSrtTimestamp(const RationalTime& time);
    [[nodiscard]] static std::string formatVttTimestamp(const RationalTime& time);

    [[nodiscard]] static Result<RationalTime> parseTimestamp(
        std::string_view token,
        bool allowShortMmSs = false,
        Rational targetRate = Rational{1000, 1});

    [[nodiscard]] static std::vector<TimedWord> buildProportionalTimedWords(
        std::string_view utf8Text,
        const RationalTime& cueDuration);

    [[nodiscard]] static Result<std::string> exportSrt(const std::vector<TimedCaptionCue>& cues);
    [[nodiscard]] static Result<std::vector<TimedCaptionCue>> importSrt(
        std::string_view srtText,
        Rational targetRate = Rational{1000, 1});

    [[nodiscard]] static Result<std::string> exportVtt(const std::vector<TimedCaptionCue>& cues);
    [[nodiscard]] static Result<std::vector<TimedCaptionCue>> importVtt(
        std::string_view vttText,
        Rational targetRate = Rational{1000, 1});

    // Atomic `.tmp.*` -> rename file save (auto-selects WebVTT for `.vtt`, SRT otherwise)
    [[nodiscard]] static Result<void> saveSubtitleFile(const std::vector<TimedCaptionCue>& cues,
                                                       const std::filesystem::path& filePath);

    // UTF-8 BOM-safe file load (auto-detects `.vtt` / `WEBVTT` header vs `.srt`)
    [[nodiscard]] static Result<std::vector<TimedCaptionCue>> loadSubtitleFile(
        const std::filesystem::path& filePath,
        Rational targetRate = Rational{1000, 1});
};

} // namespace cutpro::core
