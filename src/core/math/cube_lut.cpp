#include <cutpro/core/math/cube_lut.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>

namespace cutpro::core {

namespace {

[[nodiscard]] std::string_view trimAsciiWhitespace(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

[[nodiscard]] std::string_view nextToken(std::string_view& rest) noexcept {
    rest = trimAsciiWhitespace(rest);
    if (rest.empty()) {
        return {};
    }
    std::size_t pos = 0;
    while (pos < rest.size() && rest[pos] != ' ' && rest[pos] != '\t') {
        ++pos;
    }
    const std::string_view tok = rest.substr(0, pos);
    rest.remove_prefix(pos);
    return tok;
}

[[nodiscard]] bool parseFiniteFloat(std::string_view tok, float& outVal) noexcept {
    if (tok.empty()) {
        return false;
    }
    // Strip leading '+' since std::from_chars rejects leading '+'
    if (tok.front() == '+') {
        tok.remove_prefix(1);
        if (tok.empty()) {
            return false;
        }
    }
    double v = 0.0;
    const auto [ptr, ec] =
        std::from_chars(tok.data(), tok.data() + tok.size(), v, std::chars_format::general);
    if (ec != std::errc{} || ptr != tok.data() + tok.size() || !std::isfinite(v)) {
        return false;
    }
    const float fv = static_cast<float>(v);
    if (!std::isfinite(fv)) {
        return false;
    }
    outVal = fv;
    return true;
}

[[nodiscard]] bool parseUint32(std::string_view tok, std::uint32_t& outVal) noexcept {
    if (tok.empty()) {
        return false;
    }
    std::uint32_t v = 0;
    const auto [ptr, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), v, 10);
    if (ec != std::errc{} || ptr != tok.data() + tok.size()) {
        return false;
    }
    outVal = v;
    return true;
}

} // namespace

CubeLut CubeLut::makeIdentity(std::uint32_t lutSize) {
    const std::uint32_t n = std::clamp(lutSize, kMinSize, kMaxSize);
    CubeLut lut;
    lut.title = "Identity";
    lut.size = n;
    lut.domainMin = Vec3{0.0f, 0.0f, 0.0f};
    lut.domainMax = Vec3{1.0f, 1.0f, 1.0f};
    lut.table.resize(static_cast<std::size_t>(n) * n * n);

    const float denom = static_cast<float>(n - 1U);
    for (std::uint32_t ib = 0; ib < n; ++ib) {
        const float b = static_cast<float>(ib) / denom;
        for (std::uint32_t ig = 0; ig < n; ++ig) {
            const float g = static_cast<float>(ig) / denom;
            for (std::uint32_t ir = 0; ir < n; ++ir) {
                const float r = static_cast<float>(ir) / denom;
                lut.table[(static_cast<std::size_t>(ib) * n + ig) * n + ir] = Vec3{r, g, b};
            }
        }
    }
    return lut;
}

Vec3 CubeLut::sampleTetrahedral(float r, float g, float b) const noexcept {
    if (!isValid()) {
        return Vec3{r, g, b};
    }

    const float scale = static_cast<float>(size - 1U);
    const float nr =
        std::clamp((r - domainMin.x) / (domainMax.x - domainMin.x), 0.0f, 1.0f) * scale;
    const float ng =
        std::clamp((g - domainMin.y) / (domainMax.y - domainMin.y), 0.0f, 1.0f) * scale;
    const float nb =
        std::clamp((b - domainMin.z) / (domainMax.z - domainMin.z), 0.0f, 1.0f) * scale;

    const std::uint32_t maxBase = size - 2U;
    const auto r0 = std::min<std::uint32_t>(static_cast<std::uint32_t>(std::floor(nr)), maxBase);
    const auto g0 = std::min<std::uint32_t>(static_cast<std::uint32_t>(std::floor(ng)), maxBase);
    const auto b0 = std::min<std::uint32_t>(static_cast<std::uint32_t>(std::floor(nb)), maxBase);

    const std::uint32_t r1 = r0 + 1U;
    const std::uint32_t g1 = g0 + 1U;
    const std::uint32_t b1 = b0 + 1U;

    const float dr = std::clamp(nr - static_cast<float>(r0), 0.0f, 1.0f);
    const float dg = std::clamp(ng - static_cast<float>(g0), 0.0f, 1.0f);
    const float db = std::clamp(nb - static_cast<float>(b0), 0.0f, 1.0f);

    const Vec3& c000 = vertexAt(r0, g0, b0);
    const Vec3& c111 = vertexAt(r1, g1, b1);

    auto weighted4 = [](float w0, const Vec3& v0,
                        float w1, const Vec3& v1,
                        float w2, const Vec3& v2,
                        float w3, const Vec3& v3) noexcept -> Vec3 {
        return Vec3{
            w0 * v0.x + w1 * v1.x + w2 * v2.x + w3 * v3.x,
            w0 * v0.y + w1 * v1.y + w2 * v2.y + w3 * v3.y,
            w0 * v0.z + w1 * v1.z + w2 * v2.z + w3 * v3.z,
        };
    };

    if (dr >= dg) {
        if (dg >= db) {
            // dr >= dg >= db
            return weighted4(1.0f - dr, c000,
                             dr - dg, vertexAt(r1, g0, b0),
                             dg - db, vertexAt(r1, g1, b0),
                             db, c111);
        }
        if (dr >= db) {
            // dr >= db > dg
            return weighted4(1.0f - dr, c000,
                             dr - db, vertexAt(r1, g0, b0),
                             db - dg, vertexAt(r1, g0, b1),
                             dg, c111);
        }
        // db > dr >= dg
        return weighted4(1.0f - db, c000,
                         db - dr, vertexAt(r0, g0, b1),
                         dr - dg, vertexAt(r1, g0, b1),
                         dg, c111);
    }

    if (db > dg) {
        // db > dg > dr
        return weighted4(1.0f - db, c000,
                         db - dg, vertexAt(r0, g0, b1),
                         dg - dr, vertexAt(r0, g1, b1),
                         dr, c111);
    }
    if (db > dr) {
        // dg >= db > dr
        return weighted4(1.0f - dg, c000,
                         dg - db, vertexAt(r0, g1, b0),
                         db - dr, vertexAt(r0, g1, b1),
                         dr, c111);
    }
    // dg > dr >= db
    return weighted4(1.0f - dg, c000,
                     dg - dr, vertexAt(r0, g1, b0),
                     dr - db, vertexAt(r1, g1, b0),
                     db, c111);
}

Result<CubeLut> CubeLut::parseFromString(std::string_view cubeText) {
    // Strip UTF-8 BOM if present
    if (cubeText.size() >= 3U &&
        static_cast<unsigned char>(cubeText[0]) == 0xEFU &&
        static_cast<unsigned char>(cubeText[1]) == 0xBBU &&
        static_cast<unsigned char>(cubeText[2]) == 0xBFU) {
        cubeText.remove_prefix(3U);
    }

    CubeLut lut;
    bool hasSize = false;
    bool inDataSection = false;
    std::size_t lineNumber = 0;

    std::size_t cursor = 0;
    while (cursor <= cubeText.size()) {
        ++lineNumber;
        const std::size_t nlPos = cubeText.find('\n', cursor);
        std::string_view rawLine = (nlPos == std::string_view::npos)
                                       ? cubeText.substr(cursor)
                                       : cubeText.substr(cursor, nlPos - cursor);

        // Strip `#` comments (except `#` inside a quoted `TITLE "..."` line)
        std::string_view trimmedCheck = trimAsciiWhitespace(rawLine);
        if (trimmedCheck.starts_with("TITLE")) {
            std::string_view afterTitle = trimmedCheck.substr(5);
            if (!afterTitle.empty() && (afterTitle.front() == ' ' || afterTitle.front() == '\t')) {
                afterTitle = trimAsciiWhitespace(afterTitle);
                if (!afterTitle.empty() && afterTitle.front() == '"') {
                    const std::size_t endQuote = afterTitle.find('"', 1);
                    if (endQuote == std::string_view::npos) {
                        return Err(ErrorCode::ParseError,
                                   "Unterminated quoted TITLE on line " +
                                       std::to_string(lineNumber));
                    }
                    lut.title = std::string(afterTitle.substr(1, endQuote - 1));
                } else {
                    const std::size_t hashPos = afterTitle.find('#');
                    const std::string_view unq = trimAsciiWhitespace(
                        hashPos == std::string_view::npos ? afterTitle
                                                          : afterTitle.substr(0, hashPos));
                    lut.title = std::string(unq);
                }
                if (nlPos == std::string_view::npos) break;
                cursor = nlPos + 1U;
                continue;
            }
        }

        const std::size_t commentPos = rawLine.find('#');
        if (commentPos != std::string_view::npos) {
            rawLine = rawLine.substr(0, commentPos);
        }

        std::string_view rest = trimAsciiWhitespace(rawLine);
        if (!rest.empty()) {
            const std::string_view tok0 = nextToken(rest);
            if (tok0 == "LUT_3D_SIZE") {
                if (inDataSection || hasSize) {
                    return Err(ErrorCode::ParseError,
                               "Duplicate or misplaced LUT_3D_SIZE on line " +
                                   std::to_string(lineNumber));
                }
                const std::string_view sizeTok = nextToken(rest);
                std::uint32_t parsedSize = 0;
                if (!parseUint32(sizeTok, parsedSize) || !trimAsciiWhitespace(rest).empty()) {
                    return Err(ErrorCode::ParseError,
                               "Invalid LUT_3D_SIZE value on line " + std::to_string(lineNumber));
                }
                if (parsedSize < kMinSize || parsedSize > kMaxSize) {
                    return Err(ErrorCode::OutOfRange,
                               "LUT_3D_SIZE " + std::to_string(parsedSize) +
                                   " is outside supported [2..65] range");
                }
                lut.size = parsedSize;
                hasSize = true;
                lut.table.reserve(static_cast<std::size_t>(parsedSize) * parsedSize * parsedSize);
            } else if (tok0 == "LUT_1D_SIZE" || tok0 == "LUT_1D_INPUT_RANGE") {
                return Err(ErrorCode::InvalidArgument,
                           "1D .cube LUTs are not supported in 3D LUT slot (line " +
                               std::to_string(lineNumber) + ")");
            } else if (tok0 == "DOMAIN_MIN" || tok0 == "DOMAIN_MAX") {
                if (inDataSection) {
                    return Err(ErrorCode::ParseError,
                               std::string(tok0) + " cannot appear after LUT data rows (line " +
                                   std::to_string(lineNumber) + ")");
                }
                float x = 0.0f;
                float y = 0.0f;
                float z = 0.0f;
                if (!parseFiniteFloat(nextToken(rest), x) ||
                    !parseFiniteFloat(nextToken(rest), y) ||
                    !parseFiniteFloat(nextToken(rest), z) ||
                    !trimAsciiWhitespace(rest).empty()) {
                    return Err(ErrorCode::ParseError,
                               "Invalid " + std::string(tok0) + " triplet on line " +
                                   std::to_string(lineNumber));
                }
                if (tok0 == "DOMAIN_MIN") {
                    lut.domainMin = Vec3{x, y, z};
                } else {
                    lut.domainMax = Vec3{x, y, z};
                }
            } else if (tok0 == "LUT_3D_INPUT_RANGE") {
                float lo = 0.0f;
                float hi = 1.0f;
                if (!parseFiniteFloat(nextToken(rest), lo) ||
                    !parseFiniteFloat(nextToken(rest), hi) ||
                    !trimAsciiWhitespace(rest).empty()) {
                    return Err(ErrorCode::ParseError,
                               "Invalid LUT_3D_INPUT_RANGE on line " + std::to_string(lineNumber));
                }
                lut.domainMin = Vec3{lo, lo, lo};
                lut.domainMax = Vec3{hi, hi, hi};
            } else {
                // Must be a 3-float RGB data row
                float r = 0.0f;
                float g = 0.0f;
                float b = 0.0f;
                if (!parseFiniteFloat(tok0, r) ||
                    !parseFiniteFloat(nextToken(rest), g) ||
                    !parseFiniteFloat(nextToken(rest), b) ||
                    !trimAsciiWhitespace(rest).empty()) {
                    return Err(ErrorCode::ParseError,
                               "Malformed .cube line " + std::to_string(lineNumber) +
                                   " (expected header keyword or finite R G B triplet)");
                }
                if (!hasSize) {
                    return Err(ErrorCode::ParseError,
                               ".cube data encountered before LUT_3D_SIZE header (line " +
                                   std::to_string(lineNumber) + ")");
                }
                inDataSection = true;
                lut.table.push_back(Vec3{r, g, b});
            }
        }

        if (nlPos == std::string_view::npos) {
            break;
        }
        cursor = nlPos + 1U;
    }

    if (!hasSize) {
        return Err(ErrorCode::ParseError, "Missing required LUT_3D_SIZE header in .cube file");
    }

    if (!(lut.domainMax.x > lut.domainMin.x && lut.domainMax.y > lut.domainMin.y &&
          lut.domainMax.z > lut.domainMin.z)) {
        return Err(ErrorCode::ParseError,
                   "DOMAIN_MAX must be strictly greater than DOMAIN_MIN on all 3 channels");
    }

    const std::size_t expectedCount =
        static_cast<std::size_t>(lut.size) * lut.size * lut.size;
    if (lut.table.size() != expectedCount) {
        return Err(ErrorCode::ParseError,
                   ".cube entry count mismatch: expected " + std::to_string(expectedCount) +
                       " triplets for LUT_3D_SIZE " + std::to_string(lut.size) + ", got " +
                       std::to_string(lut.table.size()));
    }

    return lut;
}

Result<CubeLut> CubeLut::parseFromFile(const std::filesystem::path& filePath) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, ".cube file path is empty");
    }
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec)) {
        return Err(ErrorCode::NotFound, ".cube file does not exist");
    }

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::IoError, "Failed to open .cube file for reading");
    }

    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        return Err(ErrorCode::IoError, "I/O error while reading .cube file");
    }

    return parseFromString(oss.str());
}

} // namespace cutpro::core
