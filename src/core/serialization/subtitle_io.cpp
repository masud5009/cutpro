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

} // namespace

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

Result<std::string> SubtitleIo::exportSrt(const std::vector<TimedCaptionCue>& cues) {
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
            << cue.text << '\n';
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
        cue.text = std::move(textBody);
        cue.words = buildProportionalTimedWords(cue.text, cue.duration);
        cues.push_back(std::move(cue));
    }

    return cues;
}

Result<std::string> SubtitleIo::exportVtt(const std::vector<TimedCaptionCue>& cues) {
    std::ostringstream oss;
    oss << "WEBVTT\n";

    std::size_t cueNumber = 1;
    for (const TimedCaptionCue& cue : cues) {
        if (cue.duration.value() <= 0) {
            return Err(ErrorCode::InvalidArgument,
                       "Cannot export WebVTT cue with non-positive duration");
        }
        oss << '\n'
            << cueNumber << '\n'
            << formatVttTimestamp(cue.startTime) << " --> " << formatVttTimestamp(cue.endTime())
            << '\n'
            << cue.text << '\n';
        ++cueNumber;
    }
    return oss.str();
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
        cue.text = std::move(textBody);
        cue.words = buildProportionalTimedWords(cue.text, cue.duration);
        cues.push_back(std::move(cue));
    }

    return cues;
}

Result<void> SubtitleIo::saveSubtitleFile(const std::vector<TimedCaptionCue>& cues,
                                          const std::filesystem::path& filePath) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Target subtitle file path cannot be empty");
    }

    std::string ext = filePath.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    const auto payloadRes = (ext == ".vtt") ? exportVtt(cues) : exportSrt(cues);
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

    const std::string content = oss.str();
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
