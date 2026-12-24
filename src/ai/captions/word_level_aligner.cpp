#include <cutpro/ai/captions/word_level_aligner.h>

#include <cutpro/core/model/caption_text.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace cutpro::ai {

namespace {

const core::Rational kMillisRate{1000, 1};

// Returns true iff `bytes` consists exclusively of complete, valid UTF-8 codepoints (no trailing
// truncated multi-byte sequence at the end).
[[nodiscard]] bool endsOnCompleteUtf8Codepoint(std::string_view bytes) noexcept {
    std::size_t i = 0;
    while (i < bytes.size()) {
        const auto b0 = static_cast<unsigned char>(bytes[i]);
        std::size_t seqLen = 1;
        if (b0 < 0x80U) {
            seqLen = 1;
        } else if ((b0 & 0xE0U) == 0xC0U) {
            seqLen = 2;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            seqLen = 3;
        } else if ((b0 & 0xF8U) == 0xF0U) {
            seqLen = 4;
        } else {
            // Unexpected orphan continuation byte at `i`; treat single byte as self-contained
            // so sanitization can replace it rather than stalling indefinitely.
            seqLen = 1;
        }

        if (i + seqLen > bytes.size()) {
            return false; // Truncated multi-byte codepoint waiting for next BPE token!
        }
        for (std::size_t k = 1; k < seqLen; ++k) {
            const auto bk = static_cast<unsigned char>(bytes[i + k]);
            if ((bk & 0xC0U) != 0x80U) {
                break;
            }
        }
        i += seqLen;
    }
    return true;
}

// Replaces any malformed UTF-8 bytes with '?' so output strings are guaranteed valid UTF-8.
[[nodiscard]] std::string sanitizeUtf8(std::string_view bytes) {
    std::string clean;
    clean.reserve(bytes.size());
    std::size_t i = 0;
    while (i < bytes.size()) {
        const auto b0 = static_cast<unsigned char>(bytes[i]);
        if (b0 < 0x80U) {
            clean.push_back(static_cast<char>(b0));
            ++i;
            continue;
        }

        std::size_t seqLen = 0;
        if ((b0 & 0xE0U) == 0xC0U && b0 >= 0xC2U) {
            seqLen = 2;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            seqLen = 3;
        } else if ((b0 & 0xF8U) == 0xF0U && b0 <= 0xF4U) {
            seqLen = 4;
        }

        if (seqLen >= 2 && i + seqLen <= bytes.size()) {
            bool validCont = true;
            for (std::size_t k = 1; k < seqLen; ++k) {
                if ((static_cast<unsigned char>(bytes[i + k]) & 0xC0U) != 0x80U) {
                    validCont = false;
                    break;
                }
            }
            if (validCont) {
                clean.append(bytes.data() + i, seqLen);
                i += seqLen;
                continue;
            }
        }

        // Skip malformed byte cleanly
        ++i;
    }
    return clean;
}

[[nodiscard]] std::size_t countCodepoints(std::string_view s) noexcept {
    std::size_t n = 0;
    for (const char c : s) {
        if ((static_cast<unsigned char>(c) & 0xC0U) != 0x80U) {
            ++n;
        }
    }
    return n;
}

[[nodiscard]] std::string trimOuterSpaces(std::string_view sv) {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

[[nodiscard]] bool isPunctuationOnly(std::string_view s) noexcept {
    if (s.empty()) {
        return true;
    }
    for (const char ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (u >= 0x80U) {
            // Check Bangla Dari `।` (U+0964 = E0 A5 A4) / Double Dari `॥` (U+0965 = E0 A5 A5)
            if (s == "\xE0\xA5\xA4" || s == "\xE0\xA5\xA5") {
                return true;
            }
            return false;
        }
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool endsWithSentenceStop(std::string_view word) noexcept {
    if (word.empty()) {
        return false;
    }
    const char last = word.back();
    if (last == '.' || last == '!' || last == '?') {
        return true;
    }
    // Bangla Dari `।` (`\xE0\xA5\xA4`)
    return word.ends_with("\xE0\xA5\xA4") || word.ends_with("\xE0\xA5\xA5");
}

struct MergedWord {
    std::string text;
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;
    float confidence = 1.0f;
};

// Leaves out what is not spoken: "[Music]", "(upbeat music)" and note signs.
void dropSoundDescriptions(std::vector<MergedWord>& words) {
    std::vector<MergedWord> kept;
    kept.reserve(words.size());
    for (std::size_t i = 0; i < words.size(); ++i) {
        const char open = words[i].text.front();
        if (open == '[' || open == '(') {
            const char close = open == '[' ? ']' : ')';
            std::size_t end = i;
            while (end < words.size() && end < i + 6 && words[end].text.find(close) == std::string::npos) {
                ++end;
            }
            if (end < words.size() && end < i + 6) {
                i = end;
                continue;
            }
        }
        if (!core::normalizedWord(words[i].text).empty()) {
            kept.push_back(std::move(words[i]));
        }
    }
    words = std::move(kept);
}

} // namespace

std::vector<RawWhisperToken> WordLevelAligner::reassembleValidUtf8Tokens(
    std::span<const RawWhisperToken> rawTokens) {
    std::vector<RawWhisperToken> validTokens;
    validTokens.reserve(rawTokens.size());

    std::string pendingBytes;
    std::int64_t pendingStartMs = 0;
    std::int64_t pendingEndMs = 0;
    float probSum = 0.0f;
    std::size_t probCount = 0;
    bool pendingStartsSeg = false;

    auto flushPending = [&]() {
        if (pendingBytes.empty()) {
            return;
        }
        std::string clean = sanitizeUtf8(pendingBytes);
        if (!clean.empty()) {
            validTokens.push_back(RawWhisperToken{
                .text = std::move(clean),
                .startMs = pendingStartMs,
                .endMs = std::max(pendingStartMs, pendingEndMs),
                .probability = (probCount > 0) ? (probSum / static_cast<float>(probCount)) : 1.0f,
                .startsSegment = pendingStartsSeg,
            });
        }
        pendingBytes.clear();
        probSum = 0.0f;
        probCount = 0;
        pendingStartsSeg = false;
    };

    for (const RawWhisperToken& tok : rawTokens) {
        if (tok.text.empty()) {
            continue;
        }
        if (tok.startsSegment && !pendingBytes.empty() &&
            endsOnCompleteUtf8Codepoint(pendingBytes)) {
            flushPending();
        }
        if (pendingBytes.empty()) {
            pendingStartMs = std::max<std::int64_t>(0, tok.startMs);
            pendingEndMs = std::max(pendingStartMs, tok.endMs);
            pendingStartsSeg = tok.startsSegment;
        } else {
            pendingEndMs = std::max(pendingEndMs, tok.endMs);
        }

        pendingBytes.append(tok.text);
        probSum += std::clamp(tok.probability, 0.0f, 1.0f);
        ++probCount;

        if (endsOnCompleteUtf8Codepoint(pendingBytes)) {
            flushPending();
        }
    }

    flushPending();
    return validTokens;
}

std::vector<core::TimedCaptionCue> WordLevelAligner::alignToCues(
    std::span<const RawWhisperToken> tokens,
    const CaptionSegmentationConfig& config) {
    const std::vector<RawWhisperToken> utf8SafeTokens = reassembleValidUtf8Tokens(tokens);

    // 1. Merge subword BPE tokens & trailing punctuation into clean whole words
    std::vector<MergedWord> words;
    words.reserve(utf8SafeTokens.size());

    for (const RawWhisperToken& tok : utf8SafeTokens) {
        const bool leadingSpace = !tok.text.empty() &&
                                  (tok.text.front() == ' ' || tok.text.front() == '\t' ||
                                   tok.text.front() == '\n');
        const std::string trimmed = trimOuterSpaces(tok.text);
        if (trimmed.empty()) {
            continue;
        }

        const std::int64_t sMs = std::max<std::int64_t>(0, tok.startMs);
        const std::int64_t eMs = std::max<std::int64_t>(sMs + 20, tok.endMs);

        // Attach subword continuations (no leading space & not segment start) or standalone punctuation,
        // but not an opening bracket, which belongs to the word after it
        const bool opensBracket = leadingSpace && (trimmed.back() == '(' || trimmed.back() == '[');
        if (!words.empty() &&
            ((!leadingSpace && !tok.startsSegment) || (isPunctuationOnly(trimmed) && !opensBracket))) {
            MergedWord& prev = words.back();
            prev.text.append(trimmed);
            prev.endMs = std::max(prev.endMs, eMs);
            prev.confidence = 0.5f * (prev.confidence + tok.probability);
        } else {
            words.push_back(MergedWord{
                .text = trimmed,
                .startMs = sMs,
                .endMs = eMs,
                .confidence = std::clamp(tok.probability, 0.0f, 1.0f),
            });
        }
    }

    dropSoundDescriptions(words);

    // Ensure non-overlapping monotonic word bounds
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (i > 0 && words[i].startMs < words[i - 1].startMs) {
            words[i].startMs = words[i - 1].startMs;
        }
        if (i + 1 < words.size() && words[i].endMs > words[i + 1].startMs &&
            words[i + 1].startMs > words[i].startMs) {
            words[i].endMs = words[i + 1].startMs;
        }
        if (words[i].endMs <= words[i].startMs) {
            words[i].endMs = words[i].startMs + 40;
        }
    }

    // 2. Partition words into readable `TimedCaptionCue`s
    std::vector<core::TimedCaptionCue> cues;
    if (words.empty()) {
        return cues;
    }

    const core::RationalTime baseOffsetMs =
        config.timelineOffset.rescaledTo(kMillisRate, core::RoundingMode::Nearest);

    std::size_t cueStartIdx = 0;
    std::size_t currentCodepoints = 0;

    auto emitCueRange = [&](std::size_t firstIdx, std::size_t lastInclusiveIdx) {
        const std::int64_t cueStartMs = words[firstIdx].startMs;
        const std::int64_t cueEndMs =
            std::max<std::int64_t>(cueStartMs + 80, words[lastInclusiveIdx].endMs);

        core::TimedCaptionCue cue;
        cue.startTime = baseOffsetMs + core::RationalTime{cueStartMs, kMillisRate};
        cue.duration = core::RationalTime{cueEndMs - cueStartMs, kMillisRate};

        cue.words.reserve(lastInclusiveIdx - firstIdx + 1U);
        for (std::size_t idx = firstIdx; idx <= lastInclusiveIdx; ++idx) {
            if (!cue.text.empty()) {
                cue.text.push_back(' ');
            }
            cue.text.append(words[idx].text);

            const std::int64_t relStart = std::max<std::int64_t>(0, words[idx].startMs - cueStartMs);
            const std::int64_t relDur =
                std::max<std::int64_t>(20, words[idx].endMs - words[idx].startMs);

            cue.words.push_back(core::TimedWord{
                .text = words[idx].text,
                .startOffset = core::RationalTime{relStart, kMillisRate},
                .duration = core::RationalTime{relDur, kMillisRate},
                .confidence = words[idx].confidence,
            });
        }
        cues.push_back(std::move(cue));
    };

    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::size_t wordCp = countCodepoints(words[i].text);
        const std::size_t wordsInCue = (i - cueStartIdx) + 1U;
        const std::size_t candidateCp =
            currentCodepoints + (wordsInCue > 1U ? 1U : 0U) + wordCp;
        const std::int64_t spanMs = words[i].endMs - words[cueStartIdx].startMs;

        if (i > cueStartIdx) {
            const std::int64_t silenceGapMs = words[i].startMs - words[i - 1].endMs;
            const bool pauseBreak = silenceGapMs >= config.pauseSplitThresholdMs;
            const bool wordLimit = wordsInCue > std::max<std::size_t>(1, config.maxWordsPerCue);
            const bool charLimit =
                candidateCp > std::max<std::size_t>(8, config.maxCodepointsPerCue);
            const bool durLimit = spanMs > std::max<std::int64_t>(500, config.maxCueDurationMs);
            const bool sentenceBreak =
                endsWithSentenceStop(words[i - 1].text) && (wordsInCue > 3U || silenceGapMs >= 150);

            if (pauseBreak || wordLimit || charLimit || durLimit || sentenceBreak) {
                emitCueRange(cueStartIdx, i - 1U);
                cueStartIdx = i;
                currentCodepoints = wordCp;
                continue;
            }
        }

        currentCodepoints = candidateCp;
    }

    if (cueStartIdx < words.size()) {
        emitCueRange(cueStartIdx, words.size() - 1U);
    }

    return cues;
}

} // namespace cutpro::ai
