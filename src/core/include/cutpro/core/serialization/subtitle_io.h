#pragma once

#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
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
    std::string translation{};      // Empty when the cue is not translated

    [[nodiscard]] RationalTime endTime() const noexcept { return startTime + duration; }

    [[nodiscard]] friend bool operator==(const TimedCaptionCue&,
                                         const TimedCaptionCue&) noexcept = default;
};

// Which text of a translated cue goes into a file. Cues without a translation always use their own.
enum class SubtitleText : std::uint8_t {
    Both = 0, // The translation on the line below
    Original = 1,
    Translation = 2,
};

struct SubtitleExportOptions {
    SubtitleText text = SubtitleText::Both;
    bool wordTimestamps = false; // WebVTT only: `<00:00:01.200>` before each word of the original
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

    [[nodiscard]] static Result<std::string> exportSrt(const std::vector<TimedCaptionCue>& cues,
                                                       const SubtitleExportOptions& options = {});
    [[nodiscard]] static Result<std::vector<TimedCaptionCue>> importSrt(
        std::string_view srtText,
        Rational targetRate = Rational{1000, 1});

    [[nodiscard]] static Result<std::string> exportVtt(const std::vector<TimedCaptionCue>& cues,
                                                       const SubtitleExportOptions& options = {});
    // The bare text, one line per line of a cue
    [[nodiscard]] static Result<std::string> exportText(const std::vector<TimedCaptionCue>& cues,
                                                        const SubtitleExportOptions& options = {});
    [[nodiscard]] static Result<std::vector<TimedCaptionCue>> importVtt(
        std::string_view vttText,
        Rational targetRate = Rational{1000, 1});

    // Atomic `.tmp.*` -> rename file save (WebVTT for `.vtt`, plain text for `.txt`, SRT otherwise)
    [[nodiscard]] static Result<void> saveSubtitleFile(const std::vector<TimedCaptionCue>& cues,
                                                       const std::filesystem::path& filePath,
                                                       const SubtitleExportOptions& options = {});

    // Subtitle files also come as UTF-16 and, when old, as Windows-1252. Returns UTF-8.
    [[nodiscard]] static std::string decodeToUtf8(std::string bytes);

    // Formatting tags in the text (`<i>`, `<font ...>`, `{\an8}`, `<v Name>`) are left out, and word
    // timestamps in WebVTT become word timings.
    // UTF-8 BOM-safe file load (auto-detects `.vtt` / `WEBVTT` header vs `.srt`)
    [[nodiscard]] static Result<std::vector<TimedCaptionCue>> loadSubtitleFile(
        const std::filesystem::path& filePath,
        Rational targetRate = Rational{1000, 1});
};

} // namespace cutpro::core
