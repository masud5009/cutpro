#include <cutpro/core/serialization/subtitle_io.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>

namespace cutpro::core {

namespace {

const Rational kMillisRate{1000, 1};

[[nodiscard]] std::string_view stripUtf8Bom(std::string_view sv) noexcept {
    if (sv.size() >= 3 && static_cast<unsigned char>(sv[0]) == 0xEF &&
        static_cast<unsigned char>(sv[1]) == 0xBB &&
        static_cast<unsigned char>(sv[2]) == 0xBF) {
        sv.remove_prefix(3);
    }
    return sv;
}

[[nodiscard]] std::string normalizeLineEndings(std::string_view raw) {
    raw = stripUtf8Bom(raw);
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') {
                ++i;
            }
            out.push_back('\n');
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

[[nodiscard]] std::string_view trimAsciiWhitespace(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' ||
                           sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' ||
                           sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

[[nodiscard]] bool isAllAsciiDigits(std::string_view sv) noexcept {
    if (sv.empty()) {
        return false;
    }
    for (const char ch : sv) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<std::int64_t> parseUnsignedInt(std::string_view sv,
                                                    std::string_view fieldName) {
    if (!isAllAsciiDigits(sv) || sv.size() > 12) {
        return Err(ErrorCode::ParseError,
                   "Invalid numeric subtitle timestamp component for " + std::string(fieldName));
    }
    std::int64_t val = 0;
    for (const char ch : sv) {
        val = val * 10 + static_cast<std::int64_t>(ch - '0');
    }
    return val;
}

[[nodiscard]] std::size_t countUtf8Codepoints(std::string_view sv) noexcept {
    std::size_t count = 0;
    for (const char ch : sv) {
        const auto b = static_cast<unsigned char>(ch);
        if ((b & 0xC0U) != 0x80U) {
            ++count;
        }
    }
    return std::max<std::size_t>(1, count);
}

[[nodiscard]] std::string formatTimestampImpl(const RationalTime& time, char msSeparator) {
    const RationalTime msTime = time.rescaledTo(kMillisRate, RoundingMode::Nearest);
    const std::int64_t clampedMs = std::max<std::int64_t>(0, msTime.value());

    const std::int64_t hours = clampedMs / 3600000LL;
    const std::int64_t remAfterH = clampedMs % 3600000LL;
    const std::int64_t mins = remAfterH / 60000LL;
    const std::int64_t remAfterM = remAfterH % 60000LL;
    const std::int64_t secs = remAfterM / 1000LL;
    const std::int64_t millis = remAfterM % 1000LL;

    char buf[32]{};
    std::snprintf(buf,
                  sizeof(buf),
                  "%02lld:%02lld:%02lld%c%03lld",
                  static_cast<long long>(hours),
                  static_cast<long long>(mins),
                  static_cast<long long>(secs),
                  msSeparator,
                  static_cast<long long>(millis));
    return std::string(buf);
}

[[nodiscard]] std::vector<std::string> splitParagraphBlocks(const std::string& normalized) {
    std::vector<std::string> blocks;
    std::size_t pos = 0;
    std::string current;

    while (pos <= normalized.size()) {
        const std::size_t nl = normalized.find('\n', pos);
        const std::string_view line =
            (nl == std::string::npos) ? std::string_view(normalized).substr(pos)
                                      : std::string_view(normalized).substr(pos, nl - pos);

        if (trimAsciiWhitespace(line).empty()) {
            if (!current.empty()) {
                blocks.push_back(std::move(current));
                current.clear();
            }
        } else {
            if (!current.empty()) {
                current.push_back('\n');
            }
            current.append(line.data(), line.size());
        }

        if (nl == std::string::npos) {
            break;
        }
        pos = nl + 1;
    }

    if (!current.empty()) {
        blocks.push_back(std::move(current));
    }
    return blocks;
}

[[nodiscard]] Result<std::pair<RationalTime, RationalTime>> parseArrowTimingLine(
    std::string_view line,
    bool isVtt,
    Rational targetRate) {
    const std::size_t arrowPos = line.find("-->");
    if (arrowPos == std::string_view::npos) {
        return Err(ErrorCode::ParseError,
                   "Missing '-->' timestamp separator in subtitle cue line: " +
                       std::string(line));
    }

    const std::string_view leftStr = trimAsciiWhitespace(line.substr(0, arrowPos));
    std::string_view rightPart = trimAsciiWhitespace(line.substr(arrowPos + 3));

    // WebVTT allows trailing cue settings after whitespace (e.g. `00:00:02.500 align:center line:85%`)
    const std::size_t spaceAfterEnd = rightPart.find_first_of(" \t");
    const std::string_view rightStr = (spaceAfterEnd == std::string_view::npos)
                                          ? rightPart
                                          : rightPart.substr(0, spaceAfterEnd);

    if (leftStr.empty() || rightStr.empty()) {
        return Err(ErrorCode::ParseError, "Incomplete timestamp range in subtitle cue");
    }

    // Enforce format-appropriate millisecond separator (SRT uses ',' or '.'; VTT strictly '.' unless lenient)
    if (isVtt && (leftStr.find(',') != std::string_view::npos ||
                  rightStr.find(',') != std::string_view::npos)) {
        return Err(ErrorCode::ParseError,
                   "WebVTT timestamps must use '.' millisecond separator, not ','");
    }

    const auto startRes = SubtitleIo::parseTimestamp(leftStr, isVtt, targetRate);
    if (!startRes) {
        return Err(startRes.error().code, startRes.error().message);
    }
    const auto endRes = SubtitleIo::parseTimestamp(rightStr, isVtt, targetRate);
    if (!endRes) {
        return Err(endRes.error().code, endRes.error().message);
    }

    if (endRes.value() <= startRes.value()) {
        return Err(ErrorCode::InvalidArgument,
                   "Subtitle cue end timestamp must be strictly greater than start timestamp");
    }

    return std::make_pair(startRes.value(), endRes.value() - startRes.value());
}

void replaceAll(std::string& s, std::string_view from, std::string_view to) {
    for (std::size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) {
        s.replace(pos, from.size(), to);
    }
}

// SRT has no official markup, so only the tags in common use count there.
[[nodiscard]] bool isKnownSrtTag(std::string_view tag) noexcept {
    if (!tag.empty() && tag.front() == '/') {
        tag.remove_prefix(1);
    }
    const std::string_view name = tag.substr(0, tag.find_first_of(" ="));
    for (const std::string_view known : {"b", "i", "u", "s", "font", "B", "I", "U", "S", "FONT"}) {
        if (name == known) {
            return true;
        }
    }
    return false;
}

// Sets the cue's text and words from the lines of a file. False when nothing but markup is left.
[[nodiscard]] bool setCueText(TimedCaptionCue& cue, std::string_view raw, bool isVtt) {
    std::string text;
    struct Mark {
        std::size_t textPos;
        std::int64_t ms; // From the start of the cue
    };
    std::vector<Mark> marks;
    for (std::size_t i = 0; i < raw.size();) {
        if (raw[i] == '<') {
            const std::size_t close = raw.find('>', i);
            if (close != std::string_view::npos) {
                const std::string_view tag = raw.substr(i + 1, close - i - 1);
                if (isVtt && !tag.empty() && tag.front() >= '0' && tag.front() <= '9') {
                    if (const auto at = SubtitleIo::parseTimestamp(tag, true); at.hasValue()) {
                        marks.push_back(Mark{
                            text.size(),
                            (at.value() - cue.startTime).rescaledTo(kMillisRate, RoundingMode::Nearest).value()});
                    }
                }
                if (isVtt || isKnownSrtTag(tag)) {
                    i = close + 1;
                    continue;
                }
            }
        } else if (raw[i] == '{' && i + 1 < raw.size() && raw[i + 1] == '\\') {
            const std::size_t close = raw.find('}', i);
            if (close != std::string_view::npos) {
                i = close + 1;
                continue;
            }
        }
        text.push_back(raw[i++]);
    }

    const std::int64_t endMs = cue.duration.rescaledTo(kMillisRate, RoundingMode::Nearest).value();
    if (!marks.empty()) {
        // Words between two timestamps share the time between them
        marks.insert(marks.begin(), Mark{0, 0});
        marks.push_back(Mark{text.size(), endMs});
        for (std::size_t k = 0; k + 1 < marks.size(); ++k) {
            const std::int64_t from = std::clamp<std::int64_t>(marks[k].ms, 0, endMs);
            const std::int64_t to = std::clamp(marks[k + 1].ms, from, endMs);
            for (TimedWord w : SubtitleIo::buildProportionalTimedWords(
                     std::string_view(text).substr(marks[k].textPos, marks[k + 1].textPos - marks[k].textPos),
                     RationalTime{std::max<std::int64_t>(1, to - from), kMillisRate})) {
                w.startOffset = RationalTime{from, kMillisRate} + w.startOffset;
                cue.words.push_back(std::move(w));
            }
        }
    }
    const auto unescape = [](std::string& s) {
        replaceAll(s, "&nbsp;", " ");
        replaceAll(s, "&lrm;", "");
        replaceAll(s, "&rlm;", "");
        replaceAll(s, "&lt;", "<");
        replaceAll(s, "&gt;", ">");
        replaceAll(s, "&amp;", "&");
    };
    if (isVtt) {
        unescape(text);
        for (TimedWord& w : cue.words) {
            unescape(w.text);
        }
    }
    cue.text = std::string(trimAsciiWhitespace(text));
    if (cue.words.empty()) {
        cue.words = SubtitleIo::buildProportionalTimedWords(cue.text, cue.duration);
    }
    return !cue.text.empty();
}

// A blank line would end the cue in every subtitle format.
[[nodiscard]] std::string withoutBlankLines(std::string_view text) {
    std::string out;
    for (std::size_t pos = 0; pos <= text.size();) {
        const std::size_t end = std::min(text.find('\n', pos), text.size());
        const std::string_view line = text.substr(pos, end - pos);
        if (!trimAsciiWhitespace(line).empty()) {
            out.append(out.empty() ? "" : "\n").append(line);
        }
        pos = end + 1;
    }
    return out;
}

[[nodiscard]] std::string exportedText(const TimedCaptionCue& cue, SubtitleText choice) {
    if (cue.translation.empty() || choice == SubtitleText::Original) {
        return withoutBlankLines(cue.text);
    }
    return withoutBlankLines(choice == SubtitleText::Translation ? cue.translation
                                                                 : cue.text + '\n' + cue.translation);
}

[[nodiscard]] std::string escapedVtt(std::string text) {
    replaceAll(text, "&", "&amp;");
    replaceAll(text, "<", "&lt;");
    replaceAll(text, ">", "&gt;");
    return text;
}

// The original text with `<timestamp>` before every word after the first.
[[nodiscard]] std::string vttTextWithWordTimes(const TimedCaptionCue& cue) {
    const std::string text = withoutBlankLines(cue.text);
    std::string out;
    std::size_t word = 0;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t end = std::min(text.find_first_of(" \t\n", i), text.size());
        if (end == i) {
            out.push_back(text[i++]);
            continue;
        }
        if (word > 0 && word < cue.words.size()) {
            const RationalTime at = std::clamp(cue.startTime + cue.words[word].startOffset,
                                               cue.startTime,
                                               cue.endTime());
            out += '<' + SubtitleIo::formatVttTimestamp(at) + '>';
        }
        ++word;
        out += escapedVtt(text.substr(i, end - i));
        i = end;
    }
    return out;
}

[[nodiscard]] bool isValidUtf8(std::string_view s) noexcept {
    for (std::size_t i = 0; i < s.size();) {
        const auto lead = static_cast<unsigned char>(s[i++]);
        const int extra = lead < 0x80 ? 0 : (lead >= 0xC2 && lead < 0xE0 ? 1 : (lead >= 0xE0 && lead < 0xF0 ? 2 : (lead >= 0xF0 && lead < 0xF5 ? 3 : -1)));
        if (extra < 0 || i + static_cast<std::size_t>(extra) > s.size()) {
            return false;
        }
        for (int k = 0; k < extra; ++k) {
            if ((static_cast<unsigned char>(s[i++]) & 0xC0U) != 0x80U) {
                return false;
            }
        }
    }
    return true;
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
        return;
    }
    const int extra = cp < 0x800 ? 1 : (cp < 0x10000 ? 2 : 3);
    constexpr std::uint32_t kLead[] = {0x00, 0xC0, 0xE0, 0xF0};
    out.push_back(static_cast<char>(kLead[extra] | (cp >> (6 * extra))));
    for (int k = extra - 1; k >= 0; --k) {
        out.push_back(static_cast<char>(0x80 | ((cp >> (6 * k)) & 0x3F)));
    }
}

} // namespace

std::string SubtitleIo::decodeToUtf8(std::string bytes) {
    const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])); };
    std::string out;
    if (bytes.size() >= 2 && ((byte(0) == 0xFF && byte(1) == 0xFE) || (byte(0) == 0xFE && byte(1) == 0xFF))) {
        const bool little = byte(0) == 0xFF;
        const auto unit = [&](std::size_t i) {
            return little ? byte(i) | (byte(i + 1) << 8) : (byte(i) << 8) | byte(i + 1);
        };
        for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
            std::uint32_t cp = unit(i);
            if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < bytes.size()) {
                const std::uint32_t low = unit(i + 2);
                if (low >= 0xDC00 && low < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    i += 2;
                }
            }
            appendUtf8(out, cp >= 0xD800 && cp < 0xE000 ? 0xFFFD : cp);
        }
        return out;
    }
    if (isValidUtf8(bytes)) {
        return bytes;
    }
    // Windows-1252 differs from Latin-1 only here
    constexpr std::uint32_t kHigh[32] = {
        0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x8D,   0x017D, 0x8F,   0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const std::uint32_t b = byte(i);
        appendUtf8(out, b >= 0x80 && b < 0xA0 ? kHigh[b - 0x80] : b);
    }
    return out;
}

std::string SubtitleIo::formatSrtTimestamp(const RationalTime& time) {
    return formatTimestampImpl(time, ',');
}

std::string SubtitleIo::formatVttTimestamp(const RationalTime& time) {
    return formatTimestampImpl(time, '.');
}

Result<RationalTime> SubtitleIo::parseTimestamp(std::string_view token,
                                                bool allowShortMmSs,
                                                Rational targetRate) {
    token = trimAsciiWhitespace(token);
    if (token.empty()) {
        return Err(ErrorCode::ParseError, "Empty subtitle timestamp");
    }

    // Locate `,` or `.` separating seconds from milliseconds
    std::size_t msSep = token.rfind(',');
    if (msSep == std::string_view::npos) {
        msSep = token.rfind('.');
    }
    if (msSep == std::string_view::npos) {
        return Err(ErrorCode::ParseError,
                   "Subtitle timestamp missing millisecond separator (',' or '.'): " +
                       std::string(token));
    }

    const std::string_view hmsPart = token.substr(0, msSep);
    const std::string_view msPart = token.substr(msSep + 1);
    if (msPart.size() != 3 || !isAllAsciiDigits(msPart)) {
        return Err(ErrorCode::ParseError,
                   "Subtitle milliseconds must be exactly 3 digits: " + std::string(token));
    }

    std::vector<std::string_view> colonParts;
    std::size_t start = 0;
    while (true) {
        const std::size_t c = hmsPart.find(':', start);
        if (c == std::string_view::npos) {
            colonParts.push_back(hmsPart.substr(start));
            break;
        }
        colonParts.push_back(hmsPart.substr(start, c - start));
        start = c + 1;
    }

    std::int64_t hours = 0;
    std::int64_t mins = 0;
    std::int64_t secs = 0;

    if (colonParts.size() == 3) {
        const auto h = parseUnsignedInt(colonParts[0], "hours");
        if (!h) return Err(h.error().code, h.error().message);
        const auto m = parseUnsignedInt(colonParts[1], "minutes");
        if (!m) return Err(m.error().code, m.error().message);
        const auto s = parseUnsignedInt(colonParts[2], "seconds");
        if (!s) return Err(s.error().code, s.error().message);
        hours = h.value();
        mins = m.value();
        secs = s.value();
    } else if (colonParts.size() == 2 && allowShortMmSs) {
        const auto m = parseUnsignedInt(colonParts[0], "minutes");
        if (!m) return Err(m.error().code, m.error().message);
        const auto s = parseUnsignedInt(colonParts[1], "seconds");
        if (!s) return Err(s.error().code, s.error().message);
        mins = m.value();
        secs = s.value();
    } else {
        return Err(ErrorCode::ParseError,
                   "Malformed subtitle timestamp HH:MM:SS format: " + std::string(token));
    }

    if (mins >= 60 || secs >= 60) {
        return Err(ErrorCode::ParseError,
                   "Out-of-range minutes/seconds (>= 60) in subtitle timestamp: " +
                       std::string(token));
    }

    const auto millis = parseUnsignedInt(msPart, "milliseconds");
    if (!millis) {
        return Err(millis.error().code, millis.error().message);
    }

    const std::int64_t totalMs =
        hours * 3600000LL + mins * 60000LL + secs * 1000LL + millis.value();
    const RationalTime msTime{totalMs, kMillisRate};
    return (targetRate == kMillisRate) ? msTime
                                       : msTime.rescaledTo(targetRate, RoundingMode::Nearest);
}

std::vector<TimedWord> SubtitleIo::buildProportionalTimedWords(std::string_view utf8Text,
                                                               const RationalTime& cueDuration) {
    std::vector<std::string> tokens;
    std::size_t i = 0;
    while (i < utf8Text.size()) {
        while (i < utf8Text.size() &&
               (utf8Text[i] == ' ' || utf8Text[i] == '\t' || utf8Text[i] == '\r' ||
                utf8Text[i] == '\n')) {
            ++i;
        }
        const std::size_t wordStart = i;
        while (i < utf8Text.size() && utf8Text[i] != ' ' && utf8Text[i] != '\t' &&
               utf8Text[i] != '\r' && utf8Text[i] != '\n') {
            ++i;
        }
        if (i > wordStart) {
            tokens.emplace_back(utf8Text.substr(wordStart, i - wordStart));
        }
    }

    std::vector<TimedWord> out;
    if (tokens.empty() || !cueDuration.isValid() || cueDuration.value() <= 0) {
        return out;
    }

    std::size_t totalWeight = 0;
    std::vector<std::size_t> weights;
    weights.reserve(tokens.size());
    for (const std::string& w : tokens) {
        const std::size_t cp = countUtf8Codepoints(w);
        weights.push_back(cp);
        totalWeight += cp;
    }
    totalWeight = std::max<std::size_t>(1, totalWeight);

    const RationalTime totalMsTime = cueDuration.rescaledTo(kMillisRate, RoundingMode::Nearest);
    const std::int64_t totalMs = std::max<std::int64_t>(1, totalMsTime.value());

    std::size_t cumulativeWeight = 0;
    std::int64_t prevMs = 0;
    out.reserve(tokens.size());

    for (std::size_t idx = 0; idx < tokens.size(); ++idx) {
        cumulativeWeight += weights[idx];
        const std::int64_t nextMs =
            (idx + 1 == tokens.size())
                ? totalMs
                : std::clamp(static_cast<std::int64_t>(
                                 (totalMs * static_cast<std::int64_t>(cumulativeWeight)) /
                                 static_cast<std::int64_t>(totalWeight)),
                             prevMs,
                             totalMs);
        const std::int64_t wordDurMs = std::max<std::int64_t>(1, nextMs - prevMs);
        const Rational targetRate = cueDuration.rate();

        TimedWord tw;
        tw.text = std::move(tokens[idx]);
        tw.startOffset =
            RationalTime{prevMs, kMillisRate}.rescaledTo(targetRate, RoundingMode::Nearest);
        tw.duration =
            RationalTime{wordDurMs, kMillisRate}.rescaledTo(targetRate, RoundingMode::Nearest);
        tw.confidence = 1.0f;
        out.push_back(std::move(tw));
        prevMs = nextMs;
    }

    return out;
}

Result<std::string> SubtitleIo::exportSrt(const std::vector<TimedCaptionCue>& cues,
                                          const SubtitleExportOptions& options) {
    std::ostringstream oss;
    std::size_t cueNumber = 1;
    for (const TimedCaptionCue& cue : cues) {
        if (cue.duration.value() <= 0) {
            return Err(ErrorCode::InvalidArgument,
                       "Cannot export SRT cue with non-positive duration");
        }
        if (cueNumber > 1) {
            oss << '\n';
        }
        oss << cueNumber << '\n'
            << formatSrtTimestamp(cue.startTime) << " --> " << formatSrtTimestamp(cue.endTime())
            << '\n'
            << exportedText(cue, options.text) << '\n';
        ++cueNumber;
    }
    return oss.str();
}

Result<std::vector<TimedCaptionCue>> SubtitleIo::importSrt(std::string_view srtText,
                                                           Rational targetRate) {
    const std::string normalized = normalizeLineEndings(srtText);
    if (trimAsciiWhitespace(normalized).empty()) {
        return std::vector<TimedCaptionCue>{};
    }

    const std::vector<std::string> blocks = splitParagraphBlocks(normalized);
    std::vector<TimedCaptionCue> cues;
    cues.reserve(blocks.size());

    for (const std::string& block : blocks) {
        std::vector<std::string_view> lines;
        std::size_t pos = 0;
        while (pos <= block.size()) {
            const std::size_t nl = block.find('\n', pos);
            if (nl == std::string::npos) {
                lines.push_back(std::string_view(block).substr(pos));
                break;
            }
            lines.push_back(std::string_view(block).substr(pos, nl - pos));
            pos = nl + 1;
        }
        if (lines.empty()) {
            continue;
        }

        // First line may be an integer cue index OR directly the `-->` timing line
        std::size_t timingLineIdx = 0;
        if (lines[0].find("-->") == std::string_view::npos) {
            if (!isAllAsciiDigits(trimAsciiWhitespace(lines[0])) || lines.size() < 2) {
                return Err(ErrorCode::ParseError,
                           "Malformed SRT cue block header: " + std::string(lines[0]));
            }
            timingLineIdx = 1;
        }

        const auto rangeRes = parseArrowTimingLine(lines[timingLineIdx], /*isVtt=*/false, targetRate);
        if (!rangeRes) {
            return Err(rangeRes.error().code, rangeRes.error().message);
        }

        if (timingLineIdx + 1 >= lines.size()) {
            return Err(ErrorCode::ParseError, "SRT cue block has timestamps but no subtitle text");
        }

        std::string textBody;
        for (std::size_t li = timingLineIdx + 1; li < lines.size(); ++li) {
            if (!textBody.empty()) {
                textBody.push_back('\n');
            }
            textBody.append(lines[li].data(), lines[li].size());
        }

        TimedCaptionCue cue;
        cue.startTime = rangeRes->first;
        cue.duration = rangeRes->second;
        if (setCueText(cue, textBody, /*isVtt=*/false)) {
            cues.push_back(std::move(cue));
        }
    }

    return cues;
}

Result<std::string> SubtitleIo::exportVtt(const std::vector<TimedCaptionCue>& cues,
                                          const SubtitleExportOptions& options) {
    std::ostringstream oss;
    oss << "WEBVTT\n";

    std::size_t cueNumber = 1;
    for (const TimedCaptionCue& cue : cues) {
        if (cue.duration.value() <= 0) {
            return Err(ErrorCode::InvalidArgument,
                       "Cannot export WebVTT cue with non-positive duration");
        }
        std::string text;
        if (options.wordTimestamps && (options.text != SubtitleText::Translation || cue.translation.empty())) {
            text = vttTextWithWordTimes(cue);
            if (options.text == SubtitleText::Both && !cue.translation.empty()) {
                text += '\n' + escapedVtt(withoutBlankLines(cue.translation));
            }
        } else {
            text = escapedVtt(exportedText(cue, options.text));
        }
        oss << '\n'
            << cueNumber << '\n'
            << formatVttTimestamp(cue.startTime) << " --> " << formatVttTimestamp(cue.endTime())
            << '\n'
            << text << '\n';
        ++cueNumber;
    }
    return oss.str();
}

Result<std::string> SubtitleIo::exportText(const std::vector<TimedCaptionCue>& cues,
                                           const SubtitleExportOptions& options) {
    std::string out;
    for (const TimedCaptionCue& cue : cues) {
        out += exportedText(cue, options.text) + '\n';
    }
    return out;
}

Result<std::vector<TimedCaptionCue>> SubtitleIo::importVtt(std::string_view vttText,
                                                           Rational targetRate) {
    const std::string normalized = normalizeLineEndings(vttText);
    const std::string_view trimmed = trimAsciiWhitespace(normalized);
    if (trimmed.empty()) {
        return Err(ErrorCode::ParseError, "WebVTT file is empty (missing WEBVTT header)");
    }

    const std::vector<std::string> blocks = splitParagraphBlocks(normalized);
    if (blocks.empty()) {
        return Err(ErrorCode::ParseError, "WebVTT file is empty (missing WEBVTT header)");
    }

    // Validate `WEBVTT` signature on the first line of block 0
    const std::size_t firstNl = blocks[0].find('\n');
    const std::string_view headerLine =
        (firstNl == std::string::npos) ? std::string_view(blocks[0])
                                       : std::string_view(blocks[0]).substr(0, firstNl);
    if (!headerLine.starts_with("WEBVTT") ||
        (headerLine.size() > 6 && headerLine[6] != ' ' && headerLine[6] != '\t')) {
        return Err(ErrorCode::ParseError,
                   "Invalid WebVTT header (expected 'WEBVTT'): " + std::string(headerLine));
    }

    std::vector<TimedCaptionCue> cues;
    for (std::size_t bIdx = 1; bIdx < blocks.size(); ++bIdx) {
        const std::string& block = blocks[bIdx];
        if (block.starts_with("NOTE") || block.starts_with("STYLE") ||
            block.starts_with("REGION")) {
            continue;
        }

        std::vector<std::string_view> lines;
        std::size_t pos = 0;
        while (pos <= block.size()) {
            const std::size_t nl = block.find('\n', pos);
            if (nl == std::string::npos) {
                lines.push_back(std::string_view(block).substr(pos));
                break;
            }
            lines.push_back(std::string_view(block).substr(pos, nl - pos));
            pos = nl + 1;
        }
        if (lines.empty()) {
            continue;
        }

        std::size_t timingLineIdx = 0;
        if (lines[0].find("-->") == std::string_view::npos) {
            if (lines.size() < 2 || lines[1].find("-->") == std::string_view::npos) {
                return Err(ErrorCode::ParseError,
                           "Malformed WebVTT cue block (missing '-->' timing line)");
            }
            timingLineIdx = 1;
        }

        const auto rangeRes = parseArrowTimingLine(lines[timingLineIdx], /*isVtt=*/true, targetRate);
        if (!rangeRes) {
            return Err(rangeRes.error().code, rangeRes.error().message);
        }

        if (timingLineIdx + 1 >= lines.size()) {
            return Err(ErrorCode::ParseError,
                       "WebVTT cue block has timestamps but no subtitle text");
        }

        std::string textBody;
        for (std::size_t li = timingLineIdx + 1; li < lines.size(); ++li) {
            if (!textBody.empty()) {
                textBody.push_back('\n');
            }
            textBody.append(lines[li].data(), lines[li].size());
        }

        TimedCaptionCue cue;
        cue.startTime = rangeRes->first;
        cue.duration = rangeRes->second;
        if (setCueText(cue, textBody, /*isVtt=*/true)) {
            cues.push_back(std::move(cue));
        }
    }

    return cues;
}

Result<void> SubtitleIo::saveSubtitleFile(const std::vector<TimedCaptionCue>& cues,
                                          const std::filesystem::path& filePath,
                                          const SubtitleExportOptions& options) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Target subtitle file path cannot be empty");
    }

    std::string ext = filePath.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    const auto payloadRes = ext == ".vtt"   ? exportVtt(cues, options)
                            : ext == ".txt" ? exportText(cues, options)
                                            : exportSrt(cues, options);
    if (!payloadRes) {
        return Err(payloadRes.error().code, payloadRes.error().message);
    }

    std::error_code ec;
    const std::filesystem::path parentDir = filePath.parent_path();
    if (!parentDir.empty()) {
        std::filesystem::create_directories(parentDir, ec);
        if (ec) {
            return Err(ErrorCode::IoError,
                       "Failed to create directory for subtitle export: " + ec.message());
        }
    }

    static std::atomic<std::uint64_t> sTempSeq{1};
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t seq = sTempSeq.fetch_add(1, std::memory_order_relaxed);

    std::filesystem::path tempPath = filePath;
    tempPath += ".tmp." + std::to_string(ticks) + "_" + std::to_string(seq);

    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return Err(ErrorCode::IoError, "Failed to open temporary file for subtitle save");
        }
        const std::string& text = payloadRes.value();
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tempPath, ec);
            return Err(ErrorCode::IoError, "Write error while saving subtitle file");
        }
    }

    std::filesystem::rename(tempPath, filePath, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tempPath, rmEc);
        return Err(ErrorCode::IoError, "Atomic rename failed for subtitle file: " + ec.message());
    }

    return Result<void>::ok();
}

Result<std::vector<TimedCaptionCue>> SubtitleIo::loadSubtitleFile(
    const std::filesystem::path& filePath,
    Rational targetRate) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Subtitle file path cannot be empty");
    }

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::NotFound, "Could not open subtitle file for reading");
    }

    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        return Err(ErrorCode::IoError, "I/O error while reading subtitle file");
    }

    const std::string content = decodeToUtf8(oss.str());
    std::string ext = filePath.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    const std::string_view stripped = trimAsciiWhitespace(stripUtf8Bom(content));
    if (ext == ".vtt" || stripped.starts_with("WEBVTT")) {
        return importVtt(content, targetRate);
    }
    return importSrt(content, targetRate);
}

} // namespace cutpro::core
