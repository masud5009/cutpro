#include <cutpro/core/model/caption_text.h>

#include <cutpro/core/serialization/subtitle_io.h>

#include <algorithm>
#include <cstdint>
#include <unordered_set>

namespace cutpro::core {

namespace {

[[nodiscard]] constexpr bool isSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Punctuation and symbols outside ASCII that can touch a word
[[nodiscard]] constexpr bool isUnicodePunctuation(char32_t cp) noexcept {
    return (cp >= 0x00A0 && cp <= 0x00BF && cp != 0x00AA && cp != 0x00B5 && cp != 0x00BA) ||
           (cp >= 0x2000 && cp <= 0x206F && cp != 0x200C && cp != 0x200D) || cp == 0x0964 || cp == 0x0965 ||
           cp == 0x060C || cp == 0x061B || cp == 0x061F || cp == 0x06D4 || (cp >= 0x3000 && cp <= 0x3003) ||
           (cp >= 0x3008 && cp <= 0x3011) || (cp >= 0x2669 && cp <= 0x266C) || (cp >= 0xFF01 && cp <= 0xFF0F) ||
           cp == 0xFF1A || cp == 0xFF1B || cp == 0xFF1F || cp == 0xFEFF;
}

[[nodiscard]] constexpr char32_t foldCase(char32_t cp) noexcept {
    if ((cp >= 0x00C0 && cp <= 0x00DE && cp != 0x00D7) || (cp >= 0x0391 && cp <= 0x03A9) ||
        (cp >= 0x0410 && cp <= 0x042F)) {
        return cp + 0x20;
    }
    if (cp >= 0x0400 && cp <= 0x040F) {
        return cp + 0x50;
    }
    // Latin Extended-A alternates upper and lower case, with the parity swapped in two ranges
    if (cp >= 0x0100 && cp <= 0x017F && cp != 0x0130 && cp != 0x0131 && cp != 0x0138 && cp != 0x0149 &&
        cp != 0x0178 && cp != 0x017F) {
        const bool oddUpper = (cp >= 0x0139 && cp <= 0x0148) || cp >= 0x0179;
        return (cp % 2 == (oddUpper ? 1U : 0U)) ? cp + 1 : cp;
    }
    return cp;
}

void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// Decodes the code point at `pos` and moves past it. Broken bytes come back as U+FFFD.
[[nodiscard]] char32_t nextCodepoint(std::string_view s, std::size_t& pos) noexcept {
    const auto lead = static_cast<unsigned char>(s[pos++]);
    if (lead < 0x80) {
        return lead;
    }
    const int extra = lead >= 0xF0 ? 3 : (lead >= 0xE0 ? 2 : (lead >= 0xC0 ? 1 : -1));
    if (extra < 0 || pos + static_cast<std::size_t>(extra) > s.size()) {
        return 0xFFFD;
    }
    char32_t cp = lead & (0x3FU >> extra);
    for (int i = 0; i < extra; ++i) {
        const auto b = static_cast<unsigned char>(s[pos]);
        if ((b & 0xC0U) != 0x80U) {
            return 0xFFFD;
        }
        cp = (cp << 6) | (b & 0x3FU);
        ++pos;
    }
    return cp;
}

} // namespace

std::vector<std::string_view> splitWords(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && isSpace(text[pos])) ++pos;
        const std::size_t start = pos;
        while (pos < text.size() && !isSpace(text[pos])) ++pos;
        if (pos > start) {
            out.push_back(text.substr(start, pos - start));
        }
    }
    return out;
}

std::string normalizedWord(std::string_view word) {
    std::string out;
    out.reserve(word.size());
    for (std::size_t pos = 0; pos < word.size();) {
        const char32_t cp = nextCodepoint(word, pos);
        if (cp < 0x80) {
            const auto c = static_cast<char>(cp);
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                out.push_back(c);
            } else if (c >= 'A' && c <= 'Z') {
                out.push_back(static_cast<char>(c - 'A' + 'a'));
            }
        } else if (cp != 0xFFFD && !isUnicodePunctuation(cp)) {
            appendUtf8(out, foldCase(cp));
        }
    }
    return out;
}

std::size_t countCodepoints(std::string_view text) noexcept {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char c) {
        return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U;
    }));
}

std::vector<TimedWord> wordsForEditedText(const std::vector<TimedWord>& before,
                                          std::string_view newText,
                                          const RationalTime& duration) {
    const std::vector<std::string_view> tokens = splitWords(newText);
    std::unordered_set<std::string> keywords;
    for (const TimedWord& w : before) {
        if (w.emphasized) {
            keywords.insert(normalizedWord(w.text));
        }
    }
    if (tokens.size() == before.size()) {
        std::unordered_set<std::string> present;
        for (const std::string_view token : tokens) {
            present.insert(normalizedWord(token));
        }
        std::vector<TimedWord> out = before;
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const std::string was = normalizedWord(before[i].text);
            const std::string now = normalizedWord(tokens[i]);
            out[i].text = std::string(tokens[i]);
            if (now != was) { // A respelled keyword stays one; a moved keyword is marked where it is now
                out[i].emphasized = keywords.contains(now) || (before[i].emphasized && !present.contains(was));
            }
        }
        return out;
    }
    std::vector<TimedWord> out = SubtitleIo::buildProportionalTimedWords(newText, duration);
    for (TimedWord& w : out) {
        w.emphasized = keywords.contains(normalizedWord(w.text));
    }
    return out;
}

bool showsTranslation(const TextClipSource& source) noexcept {
    return source.captionData.has_value() && !source.captionData->translation.empty() &&
           source.captionData->languages != CaptionLanguages::Original;
}

ComposedCaption composeCaption(const TextClipSource& source) {
    ComposedCaption out;
    if (!source.captionData.has_value()) {
        out.text = source.text;
        return out;
    }
    const CaptionSegment& seg = *source.captionData;
    const std::size_t spokenCount = splitWords(source.text).size();

    // The translation has no timings of its own: its words share the time of the original ones
    RationalTime from{0, Rational{1000, 1}};
    RationalTime span{1000, Rational{1000, 1}};
    if (!seg.words.empty()) {
        from = seg.words.front().startOffset;
        span = seg.words.back().startOffset + seg.words.back().duration - from;
    }
    std::vector<TimedWord> translated = SubtitleIo::buildProportionalTimedWords(seg.translation, span);
    for (TimedWord& w : translated) {
        w.startOffset = from + w.startOffset;
    }

    if (seg.languages == CaptionLanguages::Translation) {
        out.text = seg.translation;
        out.spokenWords = translated.size();
        out.words = std::move(translated);
        return out;
    }
    out.text = source.text + '\n' + seg.translation;
    out.translationParagraph =
        1 + static_cast<std::size_t>(std::count(source.text.begin(), source.text.end(), '\n'));
    out.words = seg.words;
    if (!out.words.empty()) {
        out.words.resize(spokenCount, out.words.back());
        out.words.insert(out.words.end(), translated.begin(), translated.end());
        out.spokenWords = spokenCount;
    }
    return out;
}

} // namespace cutpro::core
