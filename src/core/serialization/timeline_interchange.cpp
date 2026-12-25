#include <cutpro/core/serialization/timeline_interchange.h>

#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/transition_handle_validator.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <variant>

namespace cutpro::core {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxAttributesPerElement = 32;
constexpr std::size_t kMaxTextNodeBytes = 65'536;
constexpr std::size_t kMaxKeyframesPerParameter = 2'000;
constexpr std::int64_t kMaxTimelineFrames = 10'000'000; // > 46 hours at 60 fps

[[nodiscard]] constexpr bool isAsciiSpace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

[[nodiscard]] std::string_view trimView(std::string_view sv) noexcept {
    while (!sv.empty() && isAsciiSpace(sv.front())) sv.remove_prefix(1);
    while (!sv.empty() && isAsciiSpace(sv.back())) sv.remove_suffix(1);
    return sv;
}

[[nodiscard]] std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

[[nodiscard]] bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

[[nodiscard]] std::string pathToUtf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string pathToGenericUtf8(const fs::path& p) {
    const std::u8string u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] fs::path utf8ToPath(std::string_view sv) {
    std::u8string u8;
    u8.reserve(sv.size());
    for (const char ch : sv) {
        u8.push_back(static_cast<char8_t>(ch));
    }
    return fs::path(u8);
}

// Validates well-formed UTF-8 and rejects embedded NUL bytes (`0x00`).
[[nodiscard]] bool isValidUtf8NoNull(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto b0 = static_cast<unsigned char>(s[i]);
        if (b0 == 0) return false;
        if (b0 < 0x80U) {
            ++i;
            continue;
        }
        std::size_t len = 0;
        std::uint32_t cp = 0;
        std::uint32_t minCp = 0;
        if ((b0 & 0xE0U) == 0xC0U) {
            len = 2;
            cp = b0 & 0x1FU;
            minCp = 0x80U;
        } else if ((b0 & 0xF0U) == 0xE0U) {
            len = 3;
            cp = b0 & 0x0FU;
            minCp = 0x800U;
        } else if ((b0 & 0xF8U) == 0xF0U) {
            len = 4;
            cp = b0 & 0x07U;
            minCp = 0x10000U;
        } else {
            return false;
        }
        if (i + len > s.size()) return false;
        for (std::size_t k = 1; k < len; ++k) {
            const auto bx = static_cast<unsigned char>(s[i + k]);
            if ((bx & 0xC0U) != 0x80U) return false;
            cp = (cp << 6U) | (bx & 0x3FU);
        }
        if (cp < minCp || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return false;
        }
        i += len;
    }
    return true;
}

void appendUtf8Codepoint(std::string& out, std::uint32_t cp) {
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

// Strips UTF-8 BOM or converts UTF-16 LE/BE with BOM to UTF-8 (strictly bounded).
[[nodiscard]] Result<std::string> normalizeInputTextToUtf8(std::string_view rawBytes,
                                                           std::size_t maxBytes) {
    if (rawBytes.size() > maxBytes) {
        return Err(ErrorCode::OutOfRange, "The timeline file exceeds the maximum allowed size.");
    }
    if (rawBytes.size() >= 3 &&
        static_cast<unsigned char>(rawBytes[0]) == 0xEFU &&
        static_cast<unsigned char>(rawBytes[1]) == 0xBBU &&
        static_cast<unsigned char>(rawBytes[2]) == 0xBFU) {
        rawBytes.remove_prefix(3);
    } else if (rawBytes.size() >= 2 &&
               ((static_cast<unsigned char>(rawBytes[0]) == 0xFFU &&
                 static_cast<unsigned char>(rawBytes[1]) == 0xFEU) ||
                (static_cast<unsigned char>(rawBytes[0]) == 0xFEU &&
                 static_cast<unsigned char>(rawBytes[1]) == 0xFFU))) {
        const bool bigEndian = static_cast<unsigned char>(rawBytes[0]) == 0xFEU;
        rawBytes.remove_prefix(2);
        if (rawBytes.size() % 2 != 0) {
            return Err(ErrorCode::ParseError, "Damaged UTF-16 text in timeline file.");
        }
        std::string utf8;
        utf8.reserve(rawBytes.size());
        auto readU16 = [&](std::size_t bytePos) -> std::uint16_t {
            const auto b0 = static_cast<std::uint16_t>(static_cast<unsigned char>(rawBytes[bytePos]));
            const auto b1 = static_cast<std::uint16_t>(static_cast<unsigned char>(rawBytes[bytePos + 1]));
            return bigEndian ? static_cast<std::uint16_t>((b0 << 8U) | b1)
                             : static_cast<std::uint16_t>((b1 << 8U) | b0);
        };
        for (std::size_t i = 0; i < rawBytes.size(); i += 2) {
            const std::uint16_t w1 = readU16(i);
            if (w1 == 0) {
                return Err(ErrorCode::ParseError, "Timeline file contains invalid null characters.");
            }
            if (w1 >= 0xD800U && w1 <= 0xDBFFU) {
                if (i + 2 >= rawBytes.size()) {
                    return Err(ErrorCode::ParseError, "Damaged UTF-16 surrogate pair in timeline file.");
                }
                const std::uint16_t w2 = readU16(i + 2);
                if (w2 < 0xDC00U || w2 > 0xDFFFU) {
                    return Err(ErrorCode::ParseError, "Invalid UTF-16 surrogate pair in timeline file.");
                }
                const std::uint32_t cp =
                    0x10000U + ((static_cast<std::uint32_t>(w1 - 0xD800U) << 10U) |
                                static_cast<std::uint32_t>(w2 - 0xDC00U));
                appendUtf8Codepoint(utf8, cp);
                i += 2;
            } else if (w1 >= 0xDC00U && w1 <= 0xDFFFU) {
                return Err(ErrorCode::ParseError, "Unpaired UTF-16 surrogate in timeline file.");
            } else {
                appendUtf8Codepoint(utf8, w1);
            }
            if (utf8.size() > maxBytes) {
                return Err(ErrorCode::OutOfRange, "The timeline file exceeds the maximum allowed size.");
            }
        }
        return utf8;
    }

    if (!isValidUtf8NoNull(rawBytes)) {
        return Err(ErrorCode::ParseError, "The timeline file is not valid UTF-8 text.");
    }
    return std::string(rawBytes);
}

[[nodiscard]] std::optional<std::int64_t> parseStrictInt64(std::string_view sv) noexcept {
    sv = trimView(sv);
    if (sv.empty()) return std::nullopt;
    if (sv.front() == '+') sv.remove_prefix(1);
    std::int64_t val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return std::nullopt;
    }
    return val;
}

[[nodiscard]] std::optional<double> parseStrictDouble(std::string_view sv) noexcept {
    sv = trimView(sv);
    if (sv.empty() || sv.size() > 64) return std::nullopt;
    std::array<char, 72> buf{};
    std::copy(sv.begin(), sv.end(), buf.begin());
    buf[sv.size()] = '\0';
    char* endPtr = nullptr;
    const double v = std::strtod(buf.data(), &endPtr);
    if (endPtr != buf.data() + sv.size() || !std::isfinite(v)) {
        return std::nullopt;
    }
    return v;
}

[[nodiscard]] std::string formatDoubleCompact(double v, int precision = 6) {
    if (!std::isfinite(v) || std::abs(v) < 1e-9) {
        return "0";
    }
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(precision) << v;
    std::string s = oss.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s.empty() || s == "-0" ? "0" : s;
}

[[nodiscard]] std::string xmlEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (const char ch : s) {
        const auto uc = static_cast<unsigned char>(ch);
        if (uc < 0x20U && ch != '\t' && ch != '\n' && ch != '\r') {
            continue;
        }
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

[[nodiscard]] int hexValue(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

[[nodiscard]] bool isUnreservedUrlByte(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~';
}

// ---- Safe Pure-C++20 XML Reader (Zero DTD / Zero External Entities / Bounded Depth & Count) ---

struct XmlNode {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::string text;
    std::vector<XmlNode> children;

    [[nodiscard]] std::optional<std::string_view> attr(std::string_view key) const noexcept {
        for (const auto& [k, v] : attributes) {
            if (k == key) return v;
        }
        return std::nullopt;
    }

    [[nodiscard]] const XmlNode* child(std::string_view childName) const noexcept {
        for (const XmlNode& c : children) {
            if (c.name == childName) return &c;
        }
        return nullptr;
    }

    [[nodiscard]] std::string_view childText(std::string_view childName) const noexcept {
        const XmlNode* c = child(childName);
        return c != nullptr ? trimView(c->text) : std::string_view{};
    }
};

class SafeXmlReader {
public:
    explicit SafeXmlReader(std::string_view src) : src_(src) {}

    [[nodiscard]] Result<XmlNode> parseDocument() {
        skipWhitespaceAndMisc(/*allowDoctype=*/true);
        if (error_.has_value()) return Err(error_->code, error_->message);
        if (pos_ >= src_.size() || src_[pos_] != '<') {
            return Err(ErrorCode::ParseError, "Not a valid XML timeline file.");
        }
        auto root = parseElement(1);
        if (!root.hasValue()) return root;
        skipWhitespaceAndMisc(/*allowDoctype=*/false);
        if (error_.has_value()) return Err(error_->code, error_->message);
        if (pos_ != src_.size()) {
            return Err(ErrorCode::ParseError, "Unexpected trailing content after XML root element.");
        }
        return root;
    }

private:
    static bool isNameStart(char c) noexcept {
        const auto u = static_cast<unsigned char>(c);
        return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || c == '_' || c == ':' || u >= 0x80U;
    }

    static bool isNameChar(char c) noexcept {
        return isNameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
    }

    bool startsWith(std::string_view prefix) const noexcept {
        return pos_ + prefix.size() <= src_.size() &&
               src_.substr(pos_, prefix.size()) == prefix;
    }

    void fail(ErrorCode code, std::string msg) {
        if (!error_.has_value()) {
            error_ = Error{code, std::move(msg)};
        }
    }

    void skipSpaces() noexcept {
        while (pos_ < src_.size() && isAsciiSpace(src_[pos_])) {
            ++pos_;
        }
    }

    void skipWhitespaceAndMisc(bool allowDoctype) {
        while (pos_ < src_.size() && !error_.has_value()) {
            skipSpaces();
            if (startsWith("<!--")) {
                pos_ += 4;
                const auto close = src_.find("-->", pos_);
                if (close == std::string_view::npos) {
                    fail(ErrorCode::ParseError, "Unclosed XML comment.");
                    return;
                }
                pos_ = close + 3;
            } else if (startsWith("<?")) {
                pos_ += 2;
                const auto close = src_.find("?>", pos_);
                if (close == std::string_view::npos) {
                    fail(ErrorCode::ParseError, "Unclosed XML processing instruction.");
                    return;
                }
                pos_ = close + 2;
            } else if (startsWith("<!DOCTYPE") || startsWith("<!doctype")) {
                if (!allowDoctype || seenDoctype_) {
                    fail(ErrorCode::ParseError, "Unexpected XML DOCTYPE declaration.");
                    return;
                }
                seenDoctype_ = true;
                pos_ += 9;
                const auto close = src_.find('>', pos_);
                if (close == std::string_view::npos) {
                    fail(ErrorCode::ParseError, "Unclosed XML DOCTYPE declaration.");
                    return;
                }
                const std::string_view body = trimView(src_.substr(pos_, close - pos_));
                // Strictly forbid internal DTD subsets `[...]`, `SYSTEM`, `PUBLIC`, or entities!
                if (body.find('[') != std::string_view::npos ||
                    body.find('<') != std::string_view::npos ||
                    !iequalsAscii(body, "xmeml")) {
                    fail(ErrorCode::ParseError,
                         "XML DTD loading and entity declarations are forbidden.");
                    return;
                }
                pos_ = close + 1;
            } else if (startsWith("<!")) {
                fail(ErrorCode::ParseError,
                     "Unsupported or unsafe XML declaration (DTD/ENTITY is forbidden).");
                return;
            } else {
                break;
            }
        }
    }

    [[nodiscard]] Result<std::string> decodeXmlText(std::string_view raw) {
        if (raw.size() > kMaxTextNodeBytes * 2U) {
            return Err(ErrorCode::OutOfRange, "XML text value is too long.");
        }
        std::string out;
        out.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] != '&') {
                if (raw[i] == '<') {
                    return Err(ErrorCode::ParseError, "Unescaped '<' inside XML text.");
                }
                out.push_back(raw[i]);
            } else {
                const auto semi = raw.find(';', i + 1);
                if (semi == std::string_view::npos || semi == i + 1 || semi - i > 16) {
                    return Err(ErrorCode::ParseError, "Malformed XML character reference.");
                }
                const std::string_view ent = raw.substr(i + 1, semi - i - 1);
                if (ent == "lt") out.push_back('<');
                else if (ent == "gt") out.push_back('>');
                else if (ent == "amp") out.push_back('&');
                else if (ent == "quot") out.push_back('"');
                else if (ent == "apos") out.push_back('\'');
                else if (ent.front() == '#') {
                    std::uint32_t cp = 0;
                    if (ent.size() >= 2 && (ent[1] == 'x' || ent[1] == 'X')) {
                        const auto hexPart = ent.substr(2);
                        if (hexPart.empty()) {
                            return Err(ErrorCode::ParseError, "Empty hex character reference.");
                        }
                        for (const char hc : hexPart) {
                            const int hv = hexValue(hc);
                            if (hv < 0 || cp > 0x10FFFFU) {
                                return Err(ErrorCode::ParseError, "Invalid hex character reference.");
                            }
                            cp = (cp << 4U) | static_cast<std::uint32_t>(hv);
                        }
                    } else {
                        const auto decPart = ent.substr(1);
                        if (decPart.empty()) {
                            return Err(ErrorCode::ParseError, "Empty decimal character reference.");
                        }
                        for (const char dc : decPart) {
                            if (dc < '0' || dc > '9' || cp > 0x10FFFFU) {
                                return Err(ErrorCode::ParseError, "Invalid decimal character reference.");
                            }
                            cp = cp * 10U + static_cast<std::uint32_t>(dc - '0');
                        }
                    }
                    const bool validXmlScalar =
                        (cp == 0x09U || cp == 0x0AU || cp == 0x0DU ||
                         (cp >= 0x20U && cp <= 0xD7FFU) ||
                         (cp >= 0xE000U && cp <= 0xFFFDUL) ||
                         (cp >= 0x10000U && cp <= 0x10FFFFU));
                    if (!validXmlScalar) {
                        return Err(ErrorCode::ParseError, "Disallowed Unicode codepoint in XML.");
                    }
                    appendUtf8Codepoint(out, cp);
                } else {
                    return Err(ErrorCode::ParseError,
                               "External or custom XML entities are not allowed.");
                }
                i = semi;
            }
            if (out.size() > kMaxTextNodeBytes) {
                return Err(ErrorCode::OutOfRange, "XML text value exceeds maximum length.");
            }
        }
        return out;
    }

    [[nodiscard]] std::string readName() {
        if (pos_ >= src_.size() || !isNameStart(src_[pos_])) return {};
        const std::size_t start = pos_++;
        while (pos_ < src_.size() && isNameChar(src_[pos_])) {
            ++pos_;
        }
        if (pos_ - start > 256) return {};
        return std::string(src_.substr(start, pos_ - start));
    }

    [[nodiscard]] Result<XmlNode> parseElement(int depth) {
        if (depth > kMaxXmlNestingDepth) {
            return Err(ErrorCode::OutOfRange,
                       "XML nesting is too deep (over " + std::to_string(kMaxXmlNestingDepth) + " levels).");
        }
        if (++elementCount_ > kMaxXmlElements) {
            return Err(ErrorCode::OutOfRange, "XML file contains too many elements.");
        }
        if (pos_ >= src_.size() || src_[pos_] != '<') {
            return Err(ErrorCode::ParseError, "Expected '<' starting XML element.");
        }
        ++pos_;
        XmlNode node;
        node.name = readName();
        if (node.name.empty()) {
            return Err(ErrorCode::ParseError, "Invalid or empty XML element tag name.");
        }

        for (;;) {
            skipSpaces();
            if (pos_ >= src_.size()) {
                return Err(ErrorCode::ParseError, "Unclosed XML start tag '<" + node.name + ">'.");
            }
            if (startsWith("/>")) {
                pos_ += 2;
                return node;
            }
            if (src_[pos_] == '>') {
                ++pos_;
                break;
            }
            if (node.attributes.size() >= kMaxAttributesPerElement) {
                return Err(ErrorCode::OutOfRange, "Too many attributes on XML element.");
            }
            std::string attrName = readName();
            if (attrName.empty()) {
                return Err(ErrorCode::ParseError, "Malformed XML attribute on '<" + node.name + ">'.");
            }
            skipSpaces();
            if (pos_ >= src_.size() || src_[pos_] != '=') {
                return Err(ErrorCode::ParseError, "Expected '=' after XML attribute name.");
            }
            ++pos_;
            skipSpaces();
            if (pos_ >= src_.size() || (src_[pos_] != '"' && src_[pos_] != '\'')) {
                return Err(ErrorCode::ParseError, "Expected quoted XML attribute value.");
            }
            const char quote = src_[pos_++];
            const auto closeQuote = src_.find(quote, pos_);
            if (closeQuote == std::string_view::npos) {
                return Err(ErrorCode::ParseError, "Unclosed XML attribute quote.");
            }
            auto decodedVal = decodeXmlText(src_.substr(pos_, closeQuote - pos_));
            if (!decodedVal.hasValue()) {
                return Err(decodedVal.error().code, decodedVal.error().message);
            }
            pos_ = closeQuote + 1;
            node.attributes.emplace_back(std::move(attrName), std::move(decodedVal.value()));
        }

        // Parse element children & text content until `</name>`
        for (;;) {
            const auto nextLt = src_.find('<', pos_);
            if (nextLt == std::string_view::npos) {
                return Err(ErrorCode::ParseError, "Missing closing tag '</" + node.name + ">'.");
            }
            if (nextLt > pos_) {
                auto chunk = decodeXmlText(src_.substr(pos_, nextLt - pos_));
                if (!chunk.hasValue()) {
                    return Err(chunk.error().code, chunk.error().message);
                }
                if (node.text.size() + chunk->size() > kMaxTextNodeBytes) {
                    return Err(ErrorCode::OutOfRange, "XML element text exceeds maximum length.");
                }
                node.text += chunk.value();
                pos_ = nextLt;
            }

            if (startsWith("</")) {
                pos_ += 2;
                const std::string closeName = readName();
                skipSpaces();
                if (closeName != node.name || pos_ >= src_.size() || src_[pos_] != '>') {
                    return Err(ErrorCode::ParseError,
                               "Mismatched closing tag for '<" + node.name + ">'.");
                }
                ++pos_;
                return node;
            }
            if (startsWith("<!--")) {
                pos_ += 4;
                const auto close = src_.find("-->", pos_);
                if (close == std::string_view::npos) {
                    return Err(ErrorCode::ParseError, "Unclosed XML comment.");
                }
                pos_ = close + 3;
                continue;
            }
            if (startsWith("<![CDATA[")) {
                pos_ += 9;
                const auto close = src_.find("]]>", pos_);
                if (close == std::string_view::npos) {
                    return Err(ErrorCode::ParseError, "Unclosed XML CDATA section.");
                }
                const std::string_view cdata = src_.substr(pos_, close - pos_);
                if (node.text.size() + cdata.size() > kMaxTextNodeBytes) {
                    return Err(ErrorCode::OutOfRange, "XML CDATA section exceeds maximum length.");
                }
                node.text.append(cdata.data(), cdata.size());
                pos_ = close + 3;
                continue;
            }
            if (startsWith("<?")) {
                pos_ += 2;
                const auto close = src_.find("?>", pos_);
                if (close == std::string_view::npos) {
                    return Err(ErrorCode::ParseError, "Unclosed XML processing instruction.");
                }
                pos_ = close + 2;
                continue;
            }
            if (startsWith("<!")) {
                return Err(ErrorCode::ParseError,
                           "XML DTD and ENTITY declarations inside elements are forbidden.");
            }

            auto childRes = parseElement(depth + 1);
            if (!childRes.hasValue()) {
                return childRes;
            }
            node.children.push_back(std::move(childRes.value()));
        }
    }

    std::string_view src_;
    std::size_t pos_ = 0;
    std::size_t elementCount_ = 0;
    bool seenDoctype_ = false;
    std::optional<Error> error_;
};

// ---- Atomic File Write Helper (pure C++20 / Windows MoveFileExW) ------------------------------

[[nodiscard]] Result<void> writeStringToFileAtomically(const std::string& content,
                                                       const fs::path& finalPath,
                                                       bool allowOverwrite) {
    if (finalPath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Output path is empty.");
    }
    std::error_code ec;
    if (!allowOverwrite && fs::exists(finalPath, ec)) {
        return Err(ErrorCode::AlreadyExists,
                   "File already exists: " + pathToUtf8(finalPath.filename()));
    }
    if (const auto parent = finalPath.parent_path(); !parent.empty()) {
        fs::create_directories(parent, ec);
    }

    static std::atomic<std::uint64_t> sTempId{1};
    const std::string suffix =
        ".tmp." + std::to_string(sTempId.fetch_add(1, std::memory_order_relaxed));
    std::u8string tempU8 = finalPath.u8string();
    tempU8.append(suffix.begin(), suffix.end());
    const fs::path tempPath(tempU8);

    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            return Err(ErrorCode::IoError, "Could not open temporary file for writing.");
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tempPath, ec);
            return Err(ErrorCode::IoError, "Failed while writing timeline file.");
        }
    }

    if (!allowOverwrite && fs::exists(finalPath, ec)) {
        fs::remove(tempPath, ec);
        return Err(ErrorCode::AlreadyExists,
                   "File already exists: " + pathToUtf8(finalPath.filename()));
    }
    fs::rename(tempPath, finalPath, ec);
    if (ec) {
        std::error_code rmEc;
        fs::remove(tempPath, rmEc);
        return Err(ErrorCode::IoError, "Could not finalize timeline output file.");
    }
    return Result<void>::ok();
}

// ---- Model Feature Inspection Helpers ---------------------------------------------------------

[[nodiscard]] bool hasNonLinearKeyframes(const auto& prop) noexcept {
    for (const auto& kf : prop.keyframes()) {
        if (kf.interpolation != InterpolationMode::Linear) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool isPositionAnimated(const Transform2D& xf) noexcept {
    return xf.position.isAnimated() || xf.positionX.isAnimated() || xf.positionY.isAnimated();
}

[[nodiscard]] bool isScaleAnimated(const Transform2D& xf) noexcept {
    return xf.scale.isAnimated() || xf.scaleX.isAnimated() || xf.scaleY.isAnimated();
}

[[nodiscard]] bool isTransformNonIdentity(const Transform2D& xf) noexcept {
    if (isPositionAnimated(xf) || isScaleAnimated(xf) || xf.rotationDegrees.isAnimated()) {
        return true;
    }
    const Vec2 pos = xf.evaluatePosition(RationalTime{0, kRate30});
    const Vec2 scl = xf.evaluateScale(RationalTime{0, kRate30});
    const float rot = xf.rotationDegrees.staticValue();
    return std::abs(pos.x) > 1e-5f || std::abs(pos.y) > 1e-5f ||
           std::abs(scl.x - 1.0f) > 1e-5f || std::abs(scl.y - 1.0f) > 1e-5f ||
           std::abs(rot) > 1e-4f;
}

[[nodiscard]] bool isCropNonZero(const CropSettings& crop) noexcept {
    return crop.left.isAnimated() || crop.top.isAnimated() ||
           crop.right.isAnimated() || crop.bottom.isAnimated() ||
           std::abs(crop.left.staticValue()) > 1e-5f ||
           std::abs(crop.top.staticValue()) > 1e-5f ||
           std::abs(crop.right.staticValue()) > 1e-5f ||
           std::abs(crop.bottom.staticValue()) > 1e-5f;
}

[[nodiscard]] bool isChannelStripActive(const AudioChannelStrip& strip) noexcept {
    if (strip.muted || strip.gainDb.isAnimated() || std::abs(strip.gainDb.staticValue()) > 1e-3f ||
        strip.pan.isAnimated() || std::abs(strip.pan.staticValue()) > 1e-3f ||
        strip.compressor.enabled || strip.limiter.enabled ||
        strip.denoise.isEnabled() || strip.ducking.enabled) {
        return true;
    }
    if (strip.eqEnabled) {
        for (const ParametricEqBand& b : strip.eqBands) {
            if (b.enabled && std::abs(b.gainDb) > 1e-3f) return true;
        }
    }
    return false;
}

[[nodiscard]] bool isCrossDissolveTransition(const Transition& tr) noexcept {
    if (tr.shaderId.empty() || tr.shaderId == "cross_dissolve" ||
        tr.shaderId == "cutpro.transition.cross_dissolve") {
        return true;
    }
    const TransitionSpec* spec = TransitionCatalog::findTransition(tr.shaderId);
    return spec != nullptr && spec->id == "cross_dissolve";
}

void addReportItem(InterchangeReport& report, std::string category, std::string detail) {
    // Deduplicate identical messages
    for (const auto& existing : report.items) {
        if (existing.category == category && existing.detail == detail) {
            return;
        }
    }
    if (report.items.size() < 500) {
        report.items.push_back({std::move(category), std::move(detail)});
    }
}

void auditSequenceFeatures(const Project& project,
                           const Sequence& seq,
                           const TimelineExportOptions& options,
                           InterchangeReport& report) {
    const bool isEdl = (options.format == TimelineInterchangeFormat::Cmx3600Edl);
    const bool df = options.dropFrame && supportsDropFrame(seq.frameRate);

    auto tcStr = [&](const RationalTime& t) {
        return formatTimecodeAtRate(t, seq.frameRate, df);
    };

    if (seq.background.mode == CanvasBackgroundMode::BlurBackdrop ||
        seq.background.solidColor.r > 1e-4f ||
        seq.background.solidColor.g > 1e-4f ||
        seq.background.solidColor.b > 1e-4f) {
        addReportItem(report, "Canvas", "Sequence canvas background style is not carried.");
    }
    if (seq.design.has_value()) {
        addReportItem(report, "Canvas", "Sequence collage/design layout settings are not carried.");
    }
    if (isChannelStripActive(seq.masterBus)) {
        addReportItem(report, "Audio Mixer", "Master bus EQ, dynamics, and gain settings are not carried.");
    }
    if (isEdl) {
        std::size_t nonEmptyVideoTracks = 0;
        std::size_t nonEmptyAudioTracks = 0;
        for (const Track& t : seq.tracks) {
            if (t.type == TrackType::Video && !t.clips.empty()) ++nonEmptyVideoTracks;
            if (t.type == TrackType::Audio && !t.clips.empty()) ++nonEmptyAudioTracks;
        }
        if (nonEmptyVideoTracks > 1) {
            addReportItem(report,
                          "Tracks",
                          "CMX 3600 EDL holds one video track per file: " +
                              std::to_string(nonEmptyVideoTracks) +
                              " separate .edl files will be written.");
        }
        if (nonEmptyAudioTracks > 1) {
            addReportItem(report,
                          "Tracks",
                          "Additional audio tracks beyond A1 are not carried in a single CMX 3600 EDL.");
        }
    }

    for (std::size_t tIdx = 0; tIdx < seq.tracks.size(); ++tIdx) {
        const Track& track = seq.tracks[tIdx];
        const std::string trackLabel =
            track.name.empty() ? ("Track " + std::to_string(tIdx + 1)) : track.name;

        if (track.type == TrackType::Caption) {
            if (!track.captionCues.empty() || !track.clips.empty()) {
                addReportItem(report,
                              "Captions",
                              "Caption track '" + trackLabel +
                                  "' is not carried (export SRT/VTT subtitles separately).");
            }
            continue;
        }

        if (track.blendMode != BlendMode::Normal) {
            addReportItem(report, "Track", "Track '" + trackLabel + "' blend mode is not carried.");
        }
        if (track.opacity.isAnimated() || std::abs(track.opacity.staticValue() - 1.0f) > 1e-4f) {
            addReportItem(report, "Track", "Track '" + trackLabel + "' track-level opacity is not carried.");
        }
        if (track.solo) {
            addReportItem(report, "Track", "Track '" + trackLabel + "' solo state is not carried.");
        }
        if (isChannelStripActive(track.channelStrip)) {
            addReportItem(report,
                          "Audio Mixer",
                          "Track '" + trackLabel + "' mixer EQ, compressor, limiter, denoise, or ducking is not carried.");
        }
        if (isEdl && (track.locked || !track.visible || track.muted)) {
            addReportItem(report,
                          "Track",
                          "Track '" + trackLabel + "' lock/mute/visibility flags are not carried in EDL.");
        }

        for (const Clip& clip : track.clips) {
            const std::string cname = clip.name.empty() ? clip.id.value() : clip.name;
            const std::string atTc = tcStr(clip.timelineStart);

            if (std::holds_alternative<TextClipSource>(clip.source)) {
                addReportItem(report,
                              "Title",
                              "Title clip '" + cname + "' at " + atTc + " cannot be carried.");
                continue;
            }
            if (std::holds_alternative<StickerClipSource>(clip.source)) {
                addReportItem(report,
                              "Sticker",
                              "Sticker clip '" + cname + "' at " + atTc + " cannot be carried.");
                continue;
            }
            if (std::holds_alternative<AdjustmentLayerSource>(clip.source)) {
                addReportItem(report,
                              "Adjustment Layer",
                              "Adjustment layer '" + cname + "' at " + atTc + " cannot be carried.");
                continue;
            }
            if (std::holds_alternative<SolidColorSource>(clip.source)) {
                addReportItem(report,
                              "Generator",
                              "Solid color clip '" + cname + "' at " + atTc + " cannot be carried.");
                continue;
            }
            if (std::holds_alternative<SequenceClipSource>(clip.source)) {
                addReportItem(report,
                              "Nested Sequence",
                              "Nested sequence clip '" + cname + "' at " + atTc + " cannot be carried.");
                continue;
            }

            if (const auto* mediaSrc = std::get_if<MediaClipSource>(&clip.source)) {
                if (const auto aIt = project.assets.find(mediaSrc->assetId);
                    aIt != project.assets.end()) {
                    const MediaAsset& asset = aIt->second;
                    if (asset.video.has_value() && asset.video->isVfr) {
                        addReportItem(report,
                                      "VFR Media",
                                      "Clip '" + cname +
                                          "' uses variable frame rate (VFR) media; cut points are mapped by exact presentation time.");
                    }
                    const auto evalLog = resolveClipInputColor(&asset, clip.inputColor);
                    if (evalLog.active() || std::abs(evalLog.exposureEv) > 1e-4f) {
                        addReportItem(report,
                                      "Input Color",
                                      "Log input color profile / pre-exposure on clip '" + cname +
                                          "' is not carried.");
                    }
                }
            }

            if (isEdl && !clip.enabled) {
                addReportItem(report,
                              "Clip",
                              "Disabled clip '" + cname + "' at " + atTc + " is skipped in EDL.");
            }

            if (clip.timeRemap.isFreezeFrame()) {
                addReportItem(report,
                              "Freeze Frame",
                              "Freeze frame on clip '" + cname + "' at " + atTc + " is not carried.");
            } else if (clip.timeRemap.isSpeedRamp()) {
                addReportItem(report,
                              "Speed Ramp",
                              "Variable speed ramp curve on clip '" + cname + "' at " + atTc +
                                  " is simplified to constant average speed.");
            }
            if (clip.timeRemap.frameBlend != FrameBlendMode::Nearest) {
                addReportItem(report,
                              "Speed",
                              "Frame blending / optical flow setting on clip '" + cname + "' is not carried.");
            }

            if (hasStoredColorGradeAdjustments(clip.colorGrade)) {
                addReportItem(report,
                              "Color Grade",
                              "Color grade / LUT on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (!clip.masks.empty()) {
                addReportItem(report,
                              "Mask",
                              "Mask(s) on clip '" + cname + "' at " + atTc + " are not carried.");
            }
            if (!clip.effects.empty()) {
                addReportItem(report,
                              "Effect",
                              "Visual effect(s) / filter(s) on clip '" + cname + "' at " + atTc +
                                  " are not carried.");
            }
            if (clip.blendMode != BlendMode::Normal) {
                addReportItem(report,
                              "Blend Mode",
                              "Blend mode on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (!clip.animation.isIdentity()) {
                addReportItem(report,
                              "Animation",
                              "Preset clip animation on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.backgroundRemoval.enabled) {
                addReportItem(report,
                              "AI Cutout",
                              "AI background removal on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.stabilization.enabled) {
                addReportItem(report,
                              "Stabilization",
                              "Video stabilization on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.reframe.enabled) {
                addReportItem(report,
                              "Auto Reframe",
                              "Auto reframe on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.cleanup.active()) {
                addReportItem(report,
                              "Cleanup",
                              "Video denoise / deflicker on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.objectRemoval.active()) {
                addReportItem(report,
                              "Object Removal",
                              "Object removal on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.beauty.active()) {
                addReportItem(report,
                              "Retouch & Makeup",
                              "Face retouch, body retouch, and makeup on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.relight.active()) {
                addReportItem(report,
                              "Relight",
                              "Virtual relighting on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.follow.has_value()) {
                addReportItem(report,
                              "Object Follow",
                              "Object follow binding on clip '" + cname + "' at " + atTc + " is not carried.");
            }
            if (clip.multicam.has_value()) {
                addReportItem(report,
                              "Multicam",
                              "Multi-camera metadata on clip '" + cname + "' is exported as the active camera clip.");
            }

            if (isEdl) {
                if (clip.opacity.isAnimated() || std::abs(clip.opacity.staticValue() - 1.0f) > 1e-4f) {
                    addReportItem(report,
                                  "Opacity",
                                  "Opacity / keyframes on clip '" + cname + "' are not carried in EDL.");
                }
                if (isTransformNonIdentity(clip.transform)) {
                    addReportItem(report,
                                  "Transform",
                                  "Position, scale, or rotation on clip '" + cname + "' is not carried in EDL.");
                }
                if (clip.audioSettings.gainDb.isAnimated() ||
                    std::abs(clip.audioSettings.gainDb.staticValue()) > 1e-3f) {
                    addReportItem(report,
                                  "Volume",
                                  "Audio volume / keyframes on clip '" + cname + "' are not carried in EDL.");
                }
            } else {
                // FCP7 XML transform nuances
                const Vec2 staticScale = clip.transform.evaluateScale(RationalTime{0, seq.frameRate});
                if (std::abs(staticScale.x - staticScale.y) > 1e-4f) {
                    addReportItem(report,
                                  "Transform",
                                  "Non-uniform X/Y scale on clip '" + cname +
                                      "' is exported using horizontal scale.");
                }
                if (hasNonLinearKeyframes(clip.opacity) ||
                    hasNonLinearKeyframes(clip.audioSettings.gainDb) ||
                    hasNonLinearKeyframes(clip.transform.position) ||
                    hasNonLinearKeyframes(clip.transform.positionX) ||
                    hasNonLinearKeyframes(clip.transform.positionY) ||
                    hasNonLinearKeyframes(clip.transform.scale) ||
                    hasNonLinearKeyframes(clip.transform.scaleX) ||
                    hasNonLinearKeyframes(clip.transform.scaleY) ||
                    hasNonLinearKeyframes(clip.transform.rotationDegrees)) {
                    addReportItem(report,
                                  "Keyframes",
                                  "Bezier/Hold keyframe easing on clip '" + cname +
                                      "' is simplified to linear keyframes.");
                }
            }

            if (clip.transform.flipHorizontal || clip.transform.flipVertical ||
                isCropNonZero(clip.transform.crop) ||
                clip.transform.anchor.isAnimated() ||
                std::abs(clip.transform.anchor.staticValue().x - 0.5f) > 1e-4f ||
                std::abs(clip.transform.anchor.staticValue().y - 0.5f) > 1e-4f ||
                clip.transform.rotateXDegrees.isAnimated() ||
                clip.transform.rotateYDegrees.isAnimated() ||
                clip.transform.zDepthOffset.isAnimated() ||
                clip.transform.has3DPerspective(RationalTime{0, seq.frameRate})) {
                addReportItem(report,
                              "Transform",
                              "Flip, crop, custom anchor, or 3D perspective on clip '" + cname +
                                  "' is not carried.");
            }

            const AudioClipSettings& ac = clip.audioSettings;
            if (ac.pan.isAnimated() || std::abs(ac.pan.staticValue()) > 1e-3f ||
                ac.fadeInDuration.value() > 0 || ac.fadeOutDuration.value() > 0 ||
                ac.denoise.isEnabled() || ac.stem.isEnabled() || ac.enhance.isEnabled() ||
                ac.voiceChanger.isEnabled() || ac.loudness.enabled || ac.tone.isEnabled()) {
                addReportItem(report,
                              "Audio Effects",
                              "Clip pan, fades, denoise, voice effects, EQ, or loudness on '" + cname +
                                  "' are not carried.");
            }
        }

        for (const Transition& tr : track.transitions) {
            if (!isCrossDissolveTransition(tr)) {
                addReportItem(report,
                              "Transition",
                              "Transition '" + TransitionCatalog::displayNameFor(tr) +
                                  "' on '" + trackLabel + "' is not carried (only Cross Dissolve is supported).");
            } else {
                if (TransitionCatalog::readEasing(tr) != TransitionEasing::Linear ||
                    TransitionCatalog::readColorTint(tr).a > 1e-4f) {
                    addReportItem(report,
                                  "Transition",
                                  "Custom easing or color tint on Cross Dissolve on '" + trackLabel +
                                      "' is simplified to standard Cross Dissolve.");
                }
                if (isEdl && (tr.fromClipId.empty() || tr.toClipId.empty())) {
                    addReportItem(report,
                                  "Transition",
                                  "Single-clip fade transition on '" + trackLabel +
                                      "' is not carried in CMX 3600 EDL.");
                } else if (isEdl && tr.alignment != CutAlignment::Out) {
                    addReportItem(report,
                                  "Transition",
                                  "Cross Dissolve alignment on '" + trackLabel +
                                      "' is exported starting at the cut in CMX 3600 EDL.");
                }
            }
        }
    }
}

// Collects sorted unique local keyframe timestamps (in `[0, clipDuration]`) from one or two channels.
template <typename T>
void collectKeyframeTimes(const AnimatableProperty<T>& prop,
                          const RationalTime& maxDur,
                          std::vector<RationalTime>& outTimes) {
    const RationalTime zero{0, maxDur.rate()};
    for (const auto& kf : prop.keyframes()) {
        const RationalTime clamped =
            (kf.time < zero) ? zero : ((kf.time > maxDur) ? maxDur : kf.time);
        outTimes.push_back(clamped);
    }
}

void deduplicateSortedTimes(std::vector<RationalTime>& times, const Rational& rate) {
    for (RationalTime& t : times) {
        t = t.rescaledTo(rate, RoundingMode::Nearest);
    }
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
}

} // namespace

// ===============================================================================================
// Public Timecode & URL API
// ===============================================================================================

bool supportsDropFrame(const Rational& rate) noexcept {
    return (rate.num == 30000 && rate.den == 1001) ||
           (rate.num == 60000 && rate.den == 1001);
}

std::int64_t nominalTimebaseForRate(const Rational& rate) noexcept {
    if (rate.num <= 0 || rate.den <= 0) return 30;
    if (rate.den == 1001 && (rate.num % 1000) == 0) {
        return std::clamp<std::int64_t>(rate.num / 1000, 1, 240);
    }
    if (rate.den == 1) {
        return std::clamp<std::int64_t>(rate.num, 1, 240);
    }
    return std::clamp<std::int64_t>(std::llround(rate.toDouble()), 1, 240);
}

bool isNtscRate(const Rational& rate) noexcept {
    return rate.den == 1001 &&
           (rate.num == 24000 || rate.num == 30000 || rate.num == 60000);
}

Rational rateFromTimebaseAndNtsc(std::int64_t timebase, bool ntsc) noexcept {
    const std::int64_t clamped = std::clamp<std::int64_t>(timebase, 1, 240);
    if (ntsc && (clamped == 24 || clamped == 30 || clamped == 60)) {
        return Rational{clamped * 1000, 1001};
    }
    return Rational{clamped, 1};
}

SmpteTimecode frameIndexToSmpteTimecode(std::int64_t frameIndex,
                                        const Rational& rate,
                                        bool dropFrame) noexcept {
    const std::int64_t f = std::max<std::int64_t>(0, frameIndex);
    const std::int64_t base = nominalTimebaseForRate(rate);
    const bool df = dropFrame && supportsDropFrame(rate);

    std::int64_t labelIdx = f;
    if (df) {
        const std::int64_t dropCount = (base == 60) ? 4 : 2;
        const std::int64_t framesPer10Min = 600 * base - 9 * dropCount;
        const std::int64_t framesPerMin = 60 * base - dropCount;
        const std::int64_t q10 = f / framesPer10Min;
        const std::int64_t rem = f % framesPer10Min;
        const std::int64_t extraDrops =
            (rem < dropCount) ? 0 : dropCount * ((rem - dropCount) / framesPerMin);
        labelIdx = f + 9 * dropCount * q10 + extraDrops;
    }

    const int ff = static_cast<int>(labelIdx % base);
    const std::int64_t totalSeconds = labelIdx / base;
    const int ss = static_cast<int>(totalSeconds % 60);
    const int mm = static_cast<int>((totalSeconds / 60) % 60);
    const int hh = static_cast<int>(totalSeconds / 3600);
    return SmpteTimecode{hh, mm, ss, ff, df};
}

Result<std::int64_t> smpteTimecodeToFrameIndex(const SmpteTimecode& tc,
                                               const Rational& rate) noexcept {
    const std::int64_t base = nominalTimebaseForRate(rate);
    if (tc.hours < 0 || tc.hours > 999 ||
        tc.minutes < 0 || tc.minutes >= 60 ||
        tc.seconds < 0 || tc.seconds >= 60 ||
        tc.frames < 0 || tc.frames >= base) {
        return Err(ErrorCode::InvalidArgument, "Timecode field is out of range.");
    }

    const bool df = tc.dropFrame && supportsDropFrame(rate);
    const std::int64_t totalSeconds =
        static_cast<std::int64_t>(tc.hours) * 3600 +
        static_cast<std::int64_t>(tc.minutes) * 60 +
        static_cast<std::int64_t>(tc.seconds);

    if (!df) {
        return totalSeconds * base + tc.frames;
    }

    const std::int64_t dropCount = (base == 60) ? 4 : 2;
    if (tc.seconds == 0 && (tc.minutes % 10) != 0 && tc.frames < dropCount) {
        return Err(ErrorCode::InvalidArgument,
                   "Invalid drop-frame timecode at skipped frame number.");
    }
    const std::int64_t totalMinutes = static_cast<std::int64_t>(tc.hours) * 60 + tc.minutes;
    const std::int64_t dropped = dropCount * (totalMinutes - (totalMinutes / 10));
    return totalSeconds * base + tc.frames - dropped;
}

std::string formatSmpteTimecode(const SmpteTimecode& tc, bool forceColonSeparator) {
    const char frameSep = (tc.dropFrame && !forceColonSeparator) ? ';' : ':';
    std::ostringstream oss;
    oss << std::setfill('0')
        << std::setw(2) << std::max(0, tc.hours) << ':'
        << std::setw(2) << std::clamp(tc.minutes, 0, 59) << ':'
        << std::setw(2) << std::clamp(tc.seconds, 0, 59) << frameSep
        << std::setw(2) << std::max(0, tc.frames);
    return oss.str();
}

std::string formatTimecodeAtRate(const RationalTime& time,
                                 const Rational& rate,
                                 bool dropFrame,
                                 bool forceColonSeparator) {
    const std::int64_t f = std::max<std::int64_t>(0, time.toFrameIndex(rate, RoundingMode::Nearest));
    return formatSmpteTimecode(frameIndexToSmpteTimecode(f, rate, dropFrame), forceColonSeparator);
}

Result<SmpteTimecode> parseSmpteTimecodeString(std::string_view text, bool defaultDropFrame) {
    text = trimView(text);
    // Expected `HH:MM:SS:FF` or `HH:MM:SS;FF` (hours may be 2..3 digits)
    std::array<std::string_view, 4> parts{};
    std::array<char, 3> seps{};
    std::size_t partIdx = 0;
    std::size_t tokenStart = 0;

    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == ':' || text[i] == ';') {
            if (partIdx >= 3) {
                return Err(ErrorCode::ParseError, "Malformed SMPTE timecode: " + std::string(text));
            }
            parts[partIdx] = text.substr(tokenStart, i - tokenStart);
            seps[partIdx] = text[i];
            ++partIdx;
            tokenStart = i + 1;
        }
    }
    if (partIdx != 3) {
        return Err(ErrorCode::ParseError, "Malformed SMPTE timecode: " + std::string(text));
    }
    parts[3] = text.substr(tokenStart);

    std::array<int, 4> vals{};
    for (std::size_t k = 0; k < 4; ++k) {
        if (parts[k].empty() || parts[k].size() > 3) {
            return Err(ErrorCode::ParseError, "Invalid digits in timecode: " + std::string(text));
        }
        const auto parsed = parseStrictInt64(parts[k]);
        if (!parsed.has_value() || *parsed < 0 || *parsed > 999) {
            return Err(ErrorCode::ParseError, "Invalid number in timecode: " + std::string(text));
        }
        vals[k] = static_cast<int>(*parsed);
    }

    const bool hasSemicolon = (seps[0] == ';' || seps[1] == ';' || seps[2] == ';');
    return SmpteTimecode{
        vals[0],
        vals[1],
        vals[2],
        vals[3],
        hasSemicolon || defaultDropFrame,
    };
}

std::string pathToFileUrl(const fs::path& path) {
    if (path.empty()) return {};
    std::error_code ec;
    fs::path abs = path.is_absolute() ? path : fs::absolute(path, ec);
    if (ec || abs.empty()) abs = path;
    abs = abs.lexically_normal();

    const std::string generic = pathToGenericUtf8(abs);
    if (generic.empty()) return {};

    // UNC path `//server/share/...` -> `file://server/share/...`
    if (generic.size() >= 2 && generic[0] == '/' && generic[1] == '/') {
        std::string url = "file://";
        for (std::size_t i = 2; i < generic.size(); ++i) {
            const auto uc = static_cast<unsigned char>(generic[i]);
            if (generic[i] == '/' || isUnreservedUrlByte(uc)) {
                url.push_back(generic[i]);
            } else {
                constexpr char kHex[] = "0123456789ABCDEF";
                url.push_back('%');
                url.push_back(kHex[(uc >> 4U) & 0x0FU]);
                url.push_back(kHex[uc & 0x0FU]);
            }
        }
        return url;
    }

    std::string url = "file://localhost";
    if (generic.front() != '/') {
        url.push_back('/');
    }
    for (std::size_t i = 0; i < generic.size(); ++i) {
        const auto uc = static_cast<unsigned char>(generic[i]);
        const bool isDriveColon =
            (i == 1 && generic[1] == ':' &&
             ((generic[0] >= 'A' && generic[0] <= 'Z') ||
              (generic[0] >= 'a' && generic[0] <= 'z')));
        if (generic[i] == '/' || isDriveColon || isUnreservedUrlByte(uc)) {
            url.push_back(generic[i]);
        } else {
            constexpr char kHex[] = "0123456789ABCDEF";
            url.push_back('%');
            url.push_back(kHex[(uc >> 4U) & 0x0FU]);
            url.push_back(kHex[uc & 0x0FU]);
        }
    }
    return url;
}

Result<fs::path> fileUrlOrPathToPath(std::string_view urlOrPath,
                                     const fs::path& baseDirectory) {
    urlOrPath = trimView(urlOrPath);
    if (urlOrPath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Media path is empty.");
    }
    if (urlOrPath.find('\0') != std::string_view::npos) {
        return Err(ErrorCode::InvalidArgument, "Media path contains null byte.");
    }

    auto percentDecode = [](std::string_view encoded) -> Result<std::string> {
        std::string decoded;
        decoded.reserve(encoded.size());
        for (std::size_t i = 0; i < encoded.size(); ++i) {
            if (encoded[i] == '%' && i + 2 < encoded.size()) {
                const int hi = hexValue(encoded[i + 1]);
                const int lo = hexValue(encoded[i + 2]);
                if (hi >= 0 && lo >= 0) {
                    const auto byte = static_cast<unsigned char>((hi << 4) | lo);
                    if (byte == 0) {
                        return Err(ErrorCode::InvalidArgument, "Encoded null byte in media URL.");
                    }
                    decoded.push_back(static_cast<char>(byte));
                    i += 2;
                    continue;
                }
            }
            decoded.push_back(encoded[i]);
        }
        if (!isValidUtf8NoNull(decoded)) {
            return Err(ErrorCode::ParseError, "Decoded media URL is not valid UTF-8.");
        }
        return decoded;
    };

    // Detect URI scheme (length >= 2 before `:`, so Windows `D:\...` or `D:/...` is a drive, not a scheme!)
    const auto colonPos = urlOrPath.find(':');
    bool hasScheme = false;
    if (colonPos != std::string_view::npos && colonPos >= 2) {
        hasScheme = std::all_of(urlOrPath.begin(), urlOrPath.begin() + colonPos, [](char c) {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
        });
    }

    if (hasScheme) {
        const std::string_view scheme = urlOrPath.substr(0, colonPos);
        if (!iequalsAscii(scheme, "file")) {
            return Err(ErrorCode::InvalidArgument,
                       "Unsupported non-local URL scheme '" + std::string(scheme) + "://'.");
        }
        std::string_view rest = urlOrPath.substr(colonPos + 1);
        std::string combined;

        if (rest.starts_with("//")) {
            rest.remove_prefix(2);
            const auto slashPos = rest.find('/');
            const std::string_view authority =
                (slashPos == std::string_view::npos) ? rest : rest.substr(0, slashPos);
            const std::string_view pathPart =
                (slashPos == std::string_view::npos) ? std::string_view{} : rest.substr(slashPos);

            auto decAuth = percentDecode(authority);
            auto decPath = percentDecode(pathPart);
            if (!decAuth.hasValue()) return Err(decAuth.error().code, decAuth.error().message);
            if (!decPath.hasValue()) return Err(decPath.error().code, decPath.error().message);

            const bool authIsDrive =
                (decAuth->size() == 2 && (*decAuth)[1] == ':' &&
                 (((*decAuth)[0] >= 'A' && (*decAuth)[0] <= 'Z') ||
                  ((*decAuth)[0] >= 'a' && (*decAuth)[0] <= 'z')));

            if (decAuth->empty() || iequalsAscii(*decAuth, "localhost")) {
                combined = std::move(decPath.value());
            } else if (authIsDrive) {
                combined = *decAuth + *decPath;
            } else {
                // UNC path `//server/share/...`
                combined = "//" + *decAuth + *decPath;
            }
        } else {
            auto dec = percentDecode(rest);
            if (!dec.hasValue()) return Err(dec.error().code, dec.error().message);
            combined = std::move(dec.value());
        }

        // Strip leading `/` before Windows drive letter (`/D:/foo` -> `D:/foo`)
        if (combined.size() >= 3 && combined[0] == '/' && combined[2] == ':' &&
            ((combined[1] >= 'A' && combined[1] <= 'Z') ||
             (combined[1] >= 'a' && combined[1] <= 'z'))) {
            combined.erase(combined.begin());
        }
        if (combined.empty()) {
            return Err(ErrorCode::InvalidArgument, "Empty file path in URL.");
        }

        fs::path out = utf8ToPath(combined).lexically_normal();
        out.make_preferred();
        return out;
    }

    // Plain file path (absolute or relative)
    if (!isValidUtf8NoNull(urlOrPath)) {
        return Err(ErrorCode::ParseError, "Media path is not valid UTF-8.");
    }
    fs::path out = utf8ToPath(urlOrPath);
    if (out.is_relative() && !baseDirectory.empty()) {
        out = (baseDirectory / out).lexically_normal();
    } else {
        out = out.lexically_normal();
    }
    out.make_preferred();
    return out;
}

// ===============================================================================================
// Pre-Export Inspection & Export (`FCP7 XML` v5 + `CMX 3600 EDL`)
// ===============================================================================================

Result<InterchangeReport> inspectSequenceForInterchange(
    const Project& project,
    const SequenceId& sequenceId,
    const TimelineExportOptions& options) {
    const auto it = project.sequences.find(sequenceId);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found in project.");
    }
    InterchangeReport report;
    auditSequenceFeatures(project, it->second, options, report);
    return report;
}

namespace {

[[nodiscard]] std::string markerColorToXml(MarkerColor c, int channel /*0=R,1=G,2=B*/) noexcept {
    // 0..255 components matching Resolve / Premiere FCP7 XML marker colors
    static constexpr int kRgb[6][3] = {
        {59, 130, 246},  // Blue
        {34, 197, 94},   // Green
        {234, 179, 8},   // Yellow
        {249, 115, 22},  // Orange
        {239, 68, 68},   // Red
        {168, 85, 247},  // Purple
    };
    const auto idx = std::min<std::size_t>(static_cast<std::size_t>(c), 5U);
    return std::to_string(kRgb[idx][channel]);
}

[[nodiscard]] const char* markerColorToEdlName(MarkerColor c) noexcept {
    switch (c) {
        case MarkerColor::Green: return "GREEN";
        case MarkerColor::Yellow: return "YELLOW";
        case MarkerColor::Orange: return "RED";
        case MarkerColor::Red: return "RED";
        case MarkerColor::Purple: return "MAGENTA";
        case MarkerColor::Blue:
        default: return "BLUE";
    }
}

[[nodiscard]] MarkerColor edlNameToMarkerColor(std::string_view token) noexcept {
    if (iequalsAscii(token, "GREEN")) return MarkerColor::Green;
    if (iequalsAscii(token, "YELLOW")) return MarkerColor::Yellow;
    if (iequalsAscii(token, "ORANGE")) return MarkerColor::Orange;
    if (iequalsAscii(token, "RED")) return MarkerColor::Red;
    if (iequalsAscii(token, "PURPLE") || iequalsAscii(token, "MAGENTA") || iequalsAscii(token, "PINK")) {
        return MarkerColor::Purple;
    }
    return MarkerColor::Blue;
}

void writeRateXml(std::ostringstream& xml, const Rational& rate, const std::string& indent) {
    xml << indent << "<rate>\n"
        << indent << "  <timebase>" << nominalTimebaseForRate(rate) << "</timebase>\n"
        << indent << "  <ntsc>" << (isNtscRate(rate) ? "TRUE" : "FALSE") << "</ntsc>\n"
        << indent << "</rate>\n";
}

[[nodiscard]] std::string exportFcp7XmlString(const Project& project,
                                              const Sequence& seq,
                                              const TimelineExportOptions& options) {
    const Rational seqRate =
        (seq.frameRate.num > 0 && seq.frameRate.den > 0) ? seq.frameRate : kRate30;
    const bool df = options.dropFrame && supportsDropFrame(seqRate);

    // Compute total timeline duration in sequence frames
    std::int64_t seqTotalFrames = 0;
    for (const Track& trk : seq.tracks) {
        if (trk.type == TrackType::Caption) continue;
        for (const Clip& clip : trk.clips) {
            if (!std::holds_alternative<MediaClipSource>(clip.source)) continue;
            const std::int64_t endF =
                (clip.timelineStart + clip.duration).toFrameIndex(seqRate, RoundingMode::Nearest);
            seqTotalFrames = std::max(seqTotalFrames, endF);
        }
    }

    // Collect video & audio tracks and pre-assign `<clipitem id="...">` for `<link>` cross-references
    struct ExportClipRef {
        std::string xmlClipItemId;
        bool isVideo = true;
        std::size_t xmlTrackIndex1Based = 1; // 1-based within video or audio section
        std::size_t xmlClipIndex1Based = 1;  // 1-based clipitem index on that track
        const Clip* clip = nullptr;
    };

    std::vector<const Track*> videoTracks;
    std::vector<const Track*> audioTracks;
    for (const Track& t : seq.tracks) {
        if (t.type == TrackType::Video) videoTracks.push_back(&t);
        else if (t.type == TrackType::Audio) audioTracks.push_back(&t);
    }

    std::unordered_map<ClipId, ExportClipRef> clipRefsById;
    std::unordered_map<LinkGroupId, std::vector<ExportClipRef>> linkGroups;
    int nextXmlItemCounter = 1;

    auto registerTrackClips = [&](const std::vector<const Track*>& tracks, bool isVideo) {
        for (std::size_t tIdx = 0; tIdx < tracks.size(); ++tIdx) {
            std::size_t cIdx1 = 0;
            for (const Clip& c : tracks[tIdx]->clips) {
                if (!std::holds_alternative<MediaClipSource>(c.source)) continue;
                ++cIdx1;
                ExportClipRef ref;
                ref.xmlClipItemId = "clipitem-" + std::to_string(nextXmlItemCounter++);
                ref.isVideo = isVideo;
                ref.xmlTrackIndex1Based = tIdx + 1;
                ref.xmlClipIndex1Based = cIdx1;
                ref.clip = &c;
                clipRefsById.emplace(c.id, ref);
                if (c.linkGroupId.has_value() && !c.linkGroupId->empty()) {
                    linkGroups[*c.linkGroupId].push_back(ref);
                }
            }
        }
    };
    registerTrackClips(videoTracks, true);
    registerTrackClips(audioTracks, false);

    std::unordered_map<AssetId, std::string> emittedFileIds;
    int nextFileCounter = 1;

    auto writeFileElement = [&](std::ostringstream& xml,
                                const AssetId& assetId,
                                const std::string& indent) {
        if (const auto existing = emittedFileIds.find(assetId); existing != emittedFileIds.end()) {
            xml << indent << "<file id=\"" << xmlEscape(existing->second) << "\"/>\n";
            return;
        }
        const std::string fileXmlId = "file-" + std::to_string(nextFileCounter++);
        emittedFileIds.emplace(assetId, fileXmlId);

        const auto aIt = project.assets.find(assetId);
        if (aIt == project.assets.end()) {
            xml << indent << "<file id=\"" << xmlEscape(fileXmlId) << "\">\n"
                << indent << "  <name>" << xmlEscape(assetId.value()) << "</name>\n"
                << indent << "</file>\n";
            return;
        }
        const MediaAsset& asset = aIt->second;
        // Use sequence rate on `<file>` for VFR or matching media so frame durations align cleanly
        const Rational candidateRate =
            (asset.video.has_value() && !asset.video->isVfr &&
             asset.video->nominalFps.num > 0 && asset.video->nominalFps.den > 0)
                ? asset.video->nominalFps
                : seqRate;
        const Rational encodedCandidateRate = rateFromTimebaseAndNtsc(
            nominalTimebaseForRate(candidateRate), isNtscRate(candidateRate));
        const Rational fileRate =
            (encodedCandidateRate == candidateRate) ? candidateRate : seqRate;
        const std::int64_t fileDurFrames = std::max<std::int64_t>(
            1, asset.duration.toFrameIndex(fileRate, RoundingMode::Nearest));
        const std::string displayName =
            asset.name.empty() ? pathToUtf8(asset.filePath.filename()) : asset.name;

        xml << indent << "<file id=\"" << xmlEscape(fileXmlId) << "\">\n"
            << indent << "  <name>" << xmlEscape(displayName) << "</name>\n"
            << indent << "  <pathurl>" << xmlEscape(pathToFileUrl(asset.filePath)) << "</pathurl>\n";
        writeRateXml(xml, fileRate, indent + "  ");
        xml << indent << "  <duration>" << fileDurFrames << "</duration>\n"
            << indent << "  <media>\n";
        if (asset.video.has_value() || asset.kind == MediaKind::Image) {
            const std::uint32_t vw = asset.video.has_value() ? asset.video->width : seq.width;
            const std::uint32_t vh = asset.video.has_value() ? asset.video->height : seq.height;
            xml << indent << "    <video>\n"
                << indent << "      <samplecharacteristics>\n";
            writeRateXml(xml, fileRate, indent + "        ");
            xml << indent << "        <width>" << vw << "</width>\n"
                << indent << "        <height>" << vh << "</height>\n"
                << indent << "      </samplecharacteristics>\n"
                << indent << "    </video>\n";
        }
        if (asset.audio.has_value()) {
            xml << indent << "    <audio>\n"
                << indent << "      <samplecharacteristics>\n"
                << indent << "        <depth>16</depth>\n"
                << indent << "        <samplerate>" << asset.audio->sampleRate << "</samplerate>\n"
                << indent << "      </samplecharacteristics>\n"
                << indent << "      <channelcount>" << asset.audio->channels << "</channelcount>\n"
                << indent << "    </audio>\n";
        }
        xml << indent << "  </media>\n"
            << indent << "</file>\n";
    };

    auto writeClipItem = [&](std::ostringstream& xml,
                             const Clip& clip,
                             bool isVideoTrack,
                             const std::string& indent) {
        const auto refIt = clipRefsById.find(clip.id);
        if (refIt == clipRefsById.end()) return;
        const ExportClipRef& selfRef = refIt->second;
        const auto* mediaSrc = std::get_if<MediaClipSource>(&clip.source);
        if (mediaSrc == nullptr) return;

        const std::int64_t startF =
            std::max<std::int64_t>(0, clip.timelineStart.toFrameIndex(seqRate, RoundingMode::Nearest));
        const std::int64_t durF =
            std::max<std::int64_t>(1, clip.duration.toFrameIndex(seqRate, RoundingMode::Nearest));
        const std::int64_t endF = startF + durF;

        double effSpeed = 1.0;
        if (!clip.timeRemap.isFreezeFrame()) {
            effSpeed = clip.timeRemap.isSpeedRamp()
                           ? std::clamp(clip.timeRemap.averageNormalizedSpeed(), 0.1, 100.0)
                           : std::clamp(clip.timeRemap.rate, 0.1, 100.0);
        }
        const bool isReverse = clip.timeRemap.reverse && !clip.timeRemap.isFreezeFrame();

        const std::int64_t inF =
            std::max<std::int64_t>(0, clip.sourceIn.toFrameIndex(seqRate, RoundingMode::Nearest));
        const RationalTime srcSpan = clip.timeRemap.effectiveSourceSpan(clip.duration);
        const std::int64_t srcSpanF =
            std::max<std::int64_t>(1, srcSpan.toFrameIndex(seqRate, RoundingMode::Nearest));
        const std::int64_t outF = inF + srcSpanF;

        const bool clipEnabled =
            clip.enabled && (isVideoTrack || !clip.audioSettings.muted);
        const std::string cname = clip.name.empty() ? clip.id.value() : clip.name;

        xml << indent << "<clipitem id=\"" << xmlEscape(selfRef.xmlClipItemId) << "\">\n"
            << indent << "  <name>" << xmlEscape(cname) << "</name>\n"
            << indent << "  <enabled>" << (clipEnabled ? "TRUE" : "FALSE") << "</enabled>\n"
            << indent << "  <duration>" << outF << "</duration>\n";
        writeRateXml(xml, seqRate, indent + "  ");
        xml << indent << "  <start>" << startF << "</start>\n"
            << indent << "  <end>" << endF << "</end>\n"
            << indent << "  <in>" << inF << "</in>\n"
            << indent << "  <out>" << outF << "</out>\n";

        writeFileElement(xml, mediaSrc->assetId, indent + "  ");

        if (!isVideoTrack) {
            xml << indent << "  <sourcetrack>\n"
                << indent << "    <mediatype>audio</mediatype>\n"
                << indent << "    <trackindex>1</trackindex>\n"
                << indent << "  </sourcetrack>\n";
        }

        // Constant Speed / Reverse (`timeremap`)
        if (std::abs(effSpeed - 1.0) > 1e-4 || isReverse) {
            xml << indent << "  <filter>\n"
                << indent << "    <effect>\n"
                << indent << "      <name>Time Remap</name>\n"
                << indent << "      <effectid>timeremap</effectid>\n"
                << indent << "      <effectcategory>motion</effectcategory>\n"
                << indent << "      <effecttype>motion</effecttype>\n"
                << indent << "      <mediatype>" << (isVideoTrack ? "video" : "audio") << "</mediatype>\n"
                << indent << "      <parameter authoringApp=\"CutPro\">\n"
                << indent << "        <parameterid>speed</parameterid>\n"
                << indent << "        <name>speed</name>\n"
                << indent << "        <value>" << formatDoubleCompact(effSpeed * 100.0) << "</value>\n"
                << indent << "      </parameter>\n"
                << indent << "      <parameter authoringApp=\"CutPro\">\n"
                << indent << "        <parameterid>reverse</parameterid>\n"
                << indent << "        <name>reverse</name>\n"
                << indent << "        <value>" << (isReverse ? "TRUE" : "FALSE") << "</value>\n"
                << indent << "      </parameter>\n"
                << indent << "      <parameter authoringApp=\"CutPro\">\n"
                << indent << "        <parameterid>variablespeed</parameterid>\n"
                << indent << "        <name>variablespeed</name>\n"
                << indent << "        <value>0</value>\n"
                << indent << "      </parameter>\n"
                << indent << "    </effect>\n"
                << indent << "  </filter>\n";
        }

        auto localTimeToXmlWhen = [&](const RationalTime& localTime) -> std::int64_t {
            const std::int64_t localF =
                std::clamp<std::int64_t>(localTime.toFrameIndex(seqRate, RoundingMode::Nearest), 0, durF);
            const std::int64_t scaledOffset =
                static_cast<std::int64_t>(std::llround(static_cast<double>(localF) * effSpeed));
            return inF + scaledOffset;
        };

        if (isVideoTrack) {
            // Opacity (`0..100`)
            if (clip.opacity.isAnimated() || std::abs(clip.opacity.staticValue() - 1.0f) > 1e-5f) {
                const float baseOp = std::clamp(clip.opacity.staticValue(), 0.0f, 1.0f) * 100.0f;
                xml << indent << "  <filter>\n"
                    << indent << "    <effect>\n"
                    << indent << "      <name>Opacity</name>\n"
                    << indent << "      <effectid>opacity</effectid>\n"
                    << indent << "      <effectcategory>motion</effectcategory>\n"
                    << indent << "      <effecttype>motion</effecttype>\n"
                    << indent << "      <mediatype>video</mediatype>\n"
                    << indent << "      <parameter authoringApp=\"CutPro\">\n"
                    << indent << "        <parameterid>opacity</parameterid>\n"
                    << indent << "        <name>opacity</name>\n"
                    << indent << "        <valuemin>0</valuemin>\n"
                    << indent << "        <valuemax>100</valuemax>\n"
                    << indent << "        <value>" << formatDoubleCompact(baseOp) << "</value>\n";
                if (clip.opacity.isAnimated()) {
                    std::vector<RationalTime> times;
                    collectKeyframeTimes(clip.opacity, clip.duration, times);
                    deduplicateSortedTimes(times, seqRate);
                    for (const RationalTime& t : times) {
                        const float v = std::clamp(clip.opacity.evaluate(t), 0.0f, 1.0f) * 100.0f;
                        xml << indent << "        <keyframe>\n"
                            << indent << "          <when>" << localTimeToXmlWhen(t) << "</when>\n"
                            << indent << "          <value>" << formatDoubleCompact(v) << "</value>\n"
                            << indent << "        </keyframe>\n";
                    }
                }
                xml << indent << "      </parameter>\n"
                    << indent << "    </effect>\n"
                    << indent << "  </filter>\n";
            }

            // Basic Motion (`scale`, `rotation`, `center`)
            if (isTransformNonIdentity(clip.transform)) {
                const RationalTime t0{0, seqRate};
                const Vec2 staticPos = clip.transform.evaluatePosition(t0);
                const Vec2 staticScale = clip.transform.evaluateScale(t0);
                const float staticRot = clip.transform.rotationDegrees.staticValue();

                xml << indent << "  <filter>\n"
                    << indent << "    <effect>\n"
                    << indent << "      <name>Basic Motion</name>\n"
                    << indent << "      <effectid>basic</effectid>\n"
                    << indent << "      <effectcategory>motion</effectcategory>\n"
                    << indent << "      <effecttype>motion</effecttype>\n"
                    << indent << "      <mediatype>video</mediatype>\n";

                // Scale
                xml << indent << "      <parameter authoringApp=\"CutPro\">\n"
                    << indent << "        <parameterid>scale</parameterid>\n"
                    << indent << "        <name>Scale</name>\n"
                    << indent << "        <valuemin>0</valuemin>\n"
                    << indent << "        <valuemax>1000</valuemax>\n"
                    << indent << "        <value>" << formatDoubleCompact(staticScale.x * 100.0) << "</value>\n";
                if (isScaleAnimated(clip.transform)) {
                    std::vector<RationalTime> times;
                    collectKeyframeTimes(clip.transform.scale, clip.duration, times);
                    collectKeyframeTimes(clip.transform.scaleX, clip.duration, times);
                    collectKeyframeTimes(clip.transform.scaleY, clip.duration, times);
                    deduplicateSortedTimes(times, seqRate);
                    for (const RationalTime& t : times) {
                        const Vec2 s = clip.transform.evaluateScale(t);
                        xml << indent << "        <keyframe>\n"
                            << indent << "          <when>" << localTimeToXmlWhen(t) << "</when>\n"
                            << indent << "          <value>" << formatDoubleCompact(s.x * 100.0) << "</value>\n"
                            << indent << "        </keyframe>\n";
                    }
                }
                xml << indent << "      </parameter>\n";

                // Rotation
                xml << indent << "      <parameter authoringApp=\"CutPro\">\n"
                    << indent << "        <parameterid>rotation</parameterid>\n"
                    << indent << "        <name>Rotation</name>\n"
                    << indent << "        <valuemin>-8640</valuemin>\n"
                    << indent << "        <valuemax>8640</valuemax>\n"
                    << indent << "        <value>" << formatDoubleCompact(staticRot) << "</value>\n";
                if (clip.transform.rotationDegrees.isAnimated()) {
                    std::vector<RationalTime> times;
                    collectKeyframeTimes(clip.transform.rotationDegrees, clip.duration, times);
                    deduplicateSortedTimes(times, seqRate);
                    for (const RationalTime& t : times) {
                        const float r = clip.transform.rotationDegrees.evaluate(t);
                        xml << indent << "        <keyframe>\n"
                            << indent << "          <when>" << localTimeToXmlWhen(t) << "</when>\n"
                            << indent << "          <value>" << formatDoubleCompact(r) << "</value>\n"
                            << indent << "        </keyframe>\n";
                    }
                }
                xml << indent << "      </parameter>\n";

                // Center (`horiz`, `vert`)
                xml << indent << "      <parameter authoringApp=\"CutPro\">\n"
                    << indent << "        <parameterid>center</parameterid>\n"
                    << indent << "        <name>Center</name>\n"
                    << indent << "        <value>\n"
                    << indent << "          <horiz>" << formatDoubleCompact(staticPos.x) << "</horiz>\n"
                    << indent << "          <vert>" << formatDoubleCompact(staticPos.y) << "</vert>\n"
                    << indent << "        </value>\n";
                if (isPositionAnimated(clip.transform)) {
                    std::vector<RationalTime> times;
                    collectKeyframeTimes(clip.transform.position, clip.duration, times);
                    collectKeyframeTimes(clip.transform.positionX, clip.duration, times);
                    collectKeyframeTimes(clip.transform.positionY, clip.duration, times);
                    deduplicateSortedTimes(times, seqRate);
                    for (const RationalTime& t : times) {
                        const Vec2 p = clip.transform.evaluatePosition(t);
                        xml << indent << "        <keyframe>\n"
                            << indent << "          <when>" << localTimeToXmlWhen(t) << "</when>\n"
                            << indent << "          <value>\n"
                            << indent << "            <horiz>" << formatDoubleCompact(p.x) << "</horiz>\n"
                            << indent << "            <vert>" << formatDoubleCompact(p.y) << "</vert>\n"
                            << indent << "          </value>\n"
                            << indent << "        </keyframe>\n";
                    }
                }
                xml << indent << "      </parameter>\n"
                    << indent << "    </effect>\n"
                    << indent << "  </filter>\n";
            }
        } else {
            // Audio Levels (`level` linear gain)
            const auto& gainProp = clip.audioSettings.gainDb;
            if (gainProp.isAnimated() || std::abs(gainProp.staticValue()) > 1e-4f) {
                auto dbToLinear = [](float db) -> double {
                    return db <= -90.0f ? 0.0 : std::pow(10.0, static_cast<double>(db) / 20.0);
                };
                xml << indent << "  <filter>\n"
                    << indent << "    <effect>\n"
                    << indent << "      <name>Audio Levels</name>\n"
                    << indent << "      <effectid>audiolevels</effectid>\n"
                    << indent << "      <effectcategory>audiolevels</effectcategory>\n"
                    << indent << "      <effecttype>audiolevels</effecttype>\n"
                    << indent << "      <mediatype>audio</mediatype>\n"
                    << indent << "      <parameter authoringApp=\"CutPro\">\n"
                    << indent << "        <parameterid>level</parameterid>\n"
                    << indent << "        <name>Level</name>\n"
                    << indent << "        <valuemin>0</valuemin>\n"
                    << indent << "        <valuemax>3.98109</valuemax>\n"
                    << indent << "        <value>"
                    << formatDoubleCompact(dbToLinear(gainProp.staticValue())) << "</value>\n";
                if (gainProp.isAnimated()) {
                    std::vector<RationalTime> times;
                    collectKeyframeTimes(gainProp, clip.duration, times);
                    deduplicateSortedTimes(times, seqRate);
                    for (const RationalTime& t : times) {
                        xml << indent << "        <keyframe>\n"
                            << indent << "          <when>" << localTimeToXmlWhen(t) << "</when>\n"
                            << indent << "          <value>"
                            << formatDoubleCompact(dbToLinear(gainProp.evaluate(t))) << "</value>\n"
                            << indent << "        </keyframe>\n";
                    }
                }
                xml << indent << "      </parameter>\n"
                    << indent << "    </effect>\n"
                    << indent << "  </filter>\n";
            }
        }

        // Link group cross-references
        if (clip.linkGroupId.has_value()) {
            const auto lgIt = linkGroups.find(*clip.linkGroupId);
            if (lgIt != linkGroups.end() && lgIt->second.size() >= 2U) {
                for (const ExportClipRef& member : lgIt->second) {
                    xml << indent << "  <link>\n"
                        << indent << "    <linkclipref>" << xmlEscape(member.xmlClipItemId) << "</linkclipref>\n"
                        << indent << "    <mediatype>" << (member.isVideo ? "video" : "audio") << "</mediatype>\n"
                        << indent << "    <trackindex>" << member.xmlTrackIndex1Based << "</trackindex>\n"
                        << indent << "    <clipindex>" << member.xmlClipIndex1Based << "</clipindex>\n"
                        << indent << "  </link>\n";
                }
            }
        }

        xml << indent << "</clipitem>\n";
    };

    std::ostringstream xml;
    xml.imbue(std::locale::classic());
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<!DOCTYPE xmeml>\n"
        << "<xmeml version=\"5\">\n"
        << "  <sequence id=\"" << xmlEscape(seq.id.value().empty() ? "sequence-1" : seq.id.value()) << "\">\n"
        << "    <name>" << xmlEscape(seq.name.empty() ? "Sequence" : seq.name) << "</name>\n"
        << "    <duration>" << seqTotalFrames << "</duration>\n";
    writeRateXml(xml, seqRate, "    ");
    xml << "    <timecode>\n";
    writeRateXml(xml, seqRate, "      ");
    xml << "      <string>" << (df ? "00:00:00;00" : "00:00:00:00") << "</string>\n"
        << "      <frame>0</frame>\n"
        << "      <displayformat>" << (df ? "DF" : "NDF") << "</displayformat>\n"
        << "    </timecode>\n"
        << "    <media>\n"
        << "      <video>\n"
        << "        <format>\n"
        << "          <samplecharacteristics>\n";
    writeRateXml(xml, seqRate, "            ");
    xml << "            <width>" << seq.width << "</width>\n"
        << "            <height>" << seq.height << "</height>\n"
        << "            <anamorphic>FALSE</anamorphic>\n"
        << "            <pixelaspectratio>square</pixelaspectratio>\n"
        << "            <fielddominance>none</fielddominance>\n"
        << "          </samplecharacteristics>\n"
        << "        </format>\n";

    for (const Track* vTrack : videoTracks) {
        const bool trackEnabled = vTrack->visible && !vTrack->muted;
        xml << "        <track>\n"
            << "          <enabled>" << (trackEnabled ? "TRUE" : "FALSE") << "</enabled>\n"
            << "          <locked>" << (vTrack->locked ? "TRUE" : "FALSE") << "</locked>\n";

        std::vector<Clip> mediaClips;
        for (const Clip& c : vTrack->clips) {
            if (std::holds_alternative<MediaClipSource>(c.source)) {
                mediaClips.push_back(c);
            }
        }
        std::sort(mediaClips.begin(), mediaClips.end(), [](const Clip& a, const Clip& b) {
            return a.timelineStart < b.timelineStart;
        });

        auto emitTransitionXml = [&](const Transition& tr, const TimeRange& win) {
            const std::int64_t trStart =
                std::max<std::int64_t>(0, win.start().toFrameIndex(seqRate, RoundingMode::Nearest));
            const std::int64_t trEnd =
                std::max<std::int64_t>(trStart + 1, win.end().toFrameIndex(seqRate, RoundingMode::Nearest));
            const char* alignStr = "center";
            if (!tr.fromClipId.empty() && !tr.toClipId.empty()) {
                if (tr.alignment == CutAlignment::Out) alignStr = "start";
                else if (tr.alignment == CutAlignment::In) alignStr = "end";
            } else if (tr.fromClipId.empty()) {
                alignStr = "start";
            } else {
                alignStr = "end";
            }

            xml << "          <transitionitem>\n";
            writeRateXml(xml, seqRate, "            ");
            xml << "            <start>" << trStart << "</start>\n"
                << "            <end>" << trEnd << "</end>\n"
                << "            <alignment>" << alignStr << "</alignment>\n"
                << "            <effect>\n"
                << "              <name>Cross Dissolve</name>\n"
                << "              <effectid>Cross Dissolve</effectid>\n"
                << "              <effectcategory>Dissolve</effectcategory>\n"
                << "              <effecttype>transition</effecttype>\n"
                << "              <mediatype>video</mediatype>\n"
                << "            </effect>\n"
                << "          </transitionitem>\n";
        };

        for (std::size_t i = 0; i < mediaClips.size(); ++i) {
            const Clip& c = mediaClips[i];
            // Leading single-clip In Cross Dissolve on `c`
            for (const Transition& tr : vTrack->transitions) {
                if (isCrossDissolveTransition(tr) && tr.fromClipId.empty() && tr.toClipId == c.id) {
                    if (auto win = TransitionHandleValidator::computeTransitionWindow(mediaClips, tr)) {
                        emitTransitionXml(tr, *win);
                    }
                }
            }

            writeClipItem(xml, c, /*isVideoTrack=*/true, "          ");

            // Outgoing single-clip Out Cross Dissolve or Cross-Clip Cross Dissolve after `c`
            for (const Transition& tr : vTrack->transitions) {
                if (!isCrossDissolveTransition(tr)) continue;
                const bool isOutFade = (tr.fromClipId == c.id && tr.toClipId.empty());
                const bool isCross =
                    (i + 1 < mediaClips.size() && tr.fromClipId == c.id &&
                     tr.toClipId == mediaClips[i + 1].id);
                if (isOutFade || isCross) {
                    if (auto win = TransitionHandleValidator::computeTransitionWindow(mediaClips, tr)) {
                        emitTransitionXml(tr, *win);
                    }
                }
            }
        }
        xml << "        </track>\n";
    }
    xml << "      </video>\n"
        << "      <audio>\n"
        << "        <numOutputChannels>2</numOutputChannels>\n"
        << "        <format>\n"
        << "          <samplecharacteristics>\n"
        << "            <depth>16</depth>\n"
        << "            <samplerate>" << seq.sampleRate << "</samplerate>\n"
        << "          </samplecharacteristics>\n"
        << "        </format>\n";

    for (const Track* aTrack : audioTracks) {
        xml << "        <track>\n"
            << "          <enabled>" << (!aTrack->muted ? "TRUE" : "FALSE") << "</enabled>\n"
            << "          <locked>" << (aTrack->locked ? "TRUE" : "FALSE") << "</locked>\n";
        for (const Clip& c : aTrack->clips) {
            if (std::holds_alternative<MediaClipSource>(c.source)) {
                writeClipItem(xml, c, /*isVideoTrack=*/false, "          ");
            }
        }
        xml << "        </track>\n";
    }
    xml << "      </audio>\n"
        << "    </media>\n";

    for (const TimelineMarker& m : seq.markers) {
        const std::int64_t mf =
            std::max<std::int64_t>(0, m.time.toFrameIndex(seqRate, RoundingMode::Nearest));
        xml << "    <marker>\n"
            << "      <name>" << xmlEscape(m.name) << "</name>\n"
            << "      <comment>" << xmlEscape(m.note) << "</comment>\n"
            << "      <in>" << mf << "</in>\n"
            << "      <out>-1</out>\n"
            << "      <color>\n"
            << "        <alpha>0</alpha>\n"
            << "        <red>" << markerColorToXml(m.color, 0) << "</red>\n"
            << "        <green>" << markerColorToXml(m.color, 1) << "</green>\n"
            << "        <blue>" << markerColorToXml(m.color, 2) << "</blue>\n"
            << "      </color>\n"
            << "    </marker>\n";
    }

    xml << "  </sequence>\n"
        << "</xmeml>\n";
    return xml.str();
}

[[nodiscard]] std::vector<ExportedEdlFile> exportCmx3600EdlFiles(
    const Project& project,
    const Sequence& seq,
    const TimelineExportOptions& options) {
    const Rational seqRate =
        (seq.frameRate.num > 0 && seq.frameRate.den > 0) ? seq.frameRate : kRate30;
    const bool df = options.dropFrame && supportsDropFrame(seqRate);

    auto tcStr = [&](std::int64_t frameIdx) {
        return formatSmpteTimecode(frameIndexToSmpteTimecode(frameIdx, seqRate, df));
    };

    const Track* primaryAudioTrack = nullptr;
    for (const Track& t : seq.tracks) {
        if (t.type == TrackType::Audio && !t.clips.empty()) {
            primaryAudioTrack = &t;
            break;
        }
    }

    std::vector<const Track*> activeVideoTracks;
    for (const Track& t : seq.tracks) {
        if (t.type == TrackType::Video) {
            const bool hasMediaClip = std::any_of(t.clips.begin(), t.clips.end(), [](const Clip& c) {
                return c.enabled && std::holds_alternative<MediaClipSource>(c.source);
            });
            if (hasMediaClip) {
                activeVideoTracks.push_back(&t);
            }
        }
    }

    auto formatEventNum = [](int num) {
        std::ostringstream oss;
        oss << std::setfill('0') << std::setw(3) << std::min(num, 999);
        return oss.str();
    };

    auto reelNameForAsset = [](int idx) {
        std::ostringstream oss;
        oss << "AX" << std::setfill('0') << std::setw(2) << (idx % 100);
        std::string r = oss.str();
        r.resize(8, ' ');
        return r;
    };

    std::unordered_map<AssetId, std::string> reelByAsset;
    int nextReelIdx = 1;
    auto getReel = [&](const AssetId& id) -> std::string {
        auto it = reelByAsset.find(id);
        if (it != reelByAsset.end()) return it->second;
        std::string r = reelNameForAsset(nextReelIdx++);
        reelByAsset.emplace(id, r);
        return r;
    };

    auto buildSingleEdl = [&](const Track* vTrack,
                              std::size_t outIdx,
                              bool includePrimaryAudio) -> ExportedEdlFile {
        std::ostringstream edl;
        edl.imbue(std::locale::classic());
        std::string title = seq.name.empty() ? "Sequence" : seq.name;
        if (activeVideoTracks.size() > 1 && vTrack != nullptr && !vTrack->name.empty()) {
            title += " - " + vTrack->name;
        }
        edl << "TITLE: " << title << "\n"
            << "FCM: " << (df ? "DROP FRAME" : "NON-DROP FRAME") << "\n\n";

        std::set<ClipId> pairedAudioClips;
        int eventNum = 1;

        if (vTrack != nullptr) {
            std::vector<Clip> vClips;
            for (const Clip& c : vTrack->clips) {
                if (c.enabled && std::holds_alternative<MediaClipSource>(c.source)) {
                    vClips.push_back(c);
                }
            }
            std::sort(vClips.begin(), vClips.end(), [](const Clip& a, const Clip& b) {
                return a.timelineStart < b.timelineStart;
            });

            auto findLinkedAudioPartner = [&](const Clip& vc) -> const Clip* {
                if (!includePrimaryAudio || primaryAudioTrack == nullptr ||
                    !vc.linkGroupId.has_value()) {
                    return nullptr;
                }
                const auto* vMedia = std::get_if<MediaClipSource>(&vc.source);
                for (const Clip& ac : primaryAudioTrack->clips) {
                    if (!ac.enabled || ac.audioSettings.muted ||
                        ac.linkGroupId != vc.linkGroupId) {
                        continue;
                    }
                    const auto* aMedia = std::get_if<MediaClipSource>(&ac.source);
                    if (aMedia != nullptr && vMedia != nullptr &&
                        aMedia->assetId == vMedia->assetId &&
                        ac.timelineStart == vc.timelineStart &&
                        ac.duration == vc.duration &&
                        ac.sourceIn == vc.sourceIn) {
                        return &ac;
                    }
                }
                return nullptr;
            };

            auto findCrossDissolveBetween = [&](const Clip& prev,
                                                const Clip& curr) -> const Transition* {
                for (const Transition& tr : vTrack->transitions) {
                    if (isCrossDissolveTransition(tr) &&
                        tr.fromClipId == prev.id && tr.toClipId == curr.id) {
                        return &tr;
                    }
                }
                return nullptr;
            };

            auto emitM2SpeedIfNeeded = [&](const std::string& reel,
                                           const Clip& clip,
                                           std::int64_t srcStartFrames) {
                if (clip.timeRemap.isFreezeFrame()) return;
                const double speed = clip.timeRemap.isSpeedRamp()
                                         ? clip.timeRemap.averageNormalizedSpeed()
                                         : clip.timeRemap.rate;
                const bool rev = clip.timeRemap.reverse;
                if (std::abs(speed - 1.0) <= 1e-4 && !rev) return;
                const double signedFps =
                    (rev ? -1.0 : 1.0) * speed * static_cast<double>(nominalTimebaseForRate(seqRate));
                edl << "M2   " << reel << "      "
                    << std::fixed << std::setprecision(1) << std::setw(6) << signedFps << " "
                    << tcStr(srcStartFrames) << "\n";
            };

            for (std::size_t i = 0; i < vClips.size(); ++i) {
                const Clip& vc = vClips[i];
                const auto* mediaSrc = std::get_if<MediaClipSource>(&vc.source);
                const AssetId assetId = mediaSrc->assetId;
                const std::string reel = getReel(assetId);
                const Clip* linkedAudio = findLinkedAudioPartner(vc);
                if (linkedAudio != nullptr) {
                    pairedAudioClips.insert(linkedAudio->id);
                }
                const char* chanCode = (linkedAudio != nullptr) ? "AA/V  " : "V     ";

                const std::int64_t recStart =
                    std::max<std::int64_t>(0, vc.timelineStart.toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t recDur =
                    std::max<std::int64_t>(1, vc.duration.toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t recEnd = recStart + recDur;
                const std::int64_t srcIn =
                    std::max<std::int64_t>(0, vc.sourceIn.toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t srcSpan = std::max<std::int64_t>(
                    1,
                    vc.timeRemap.effectiveSourceSpan(vc.duration)
                        .toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t srcOut = srcIn + srcSpan;

                const Transition* incomingDissolve =
                    (i > 0) ? findCrossDissolveBetween(vClips[i - 1], vc) : nullptr;
                const std::string evStr = formatEventNum(eventNum++);

                if (incomingDissolve != nullptr) {
                    const Clip& prevClip = vClips[i - 1];
                    const auto* prevMedia = std::get_if<MediaClipSource>(&prevClip.source);
                    const std::string prevReel = getReel(prevMedia->assetId);
                    const std::int64_t prevSrcCut =
                        std::max<std::int64_t>(
                            0, prevClip.sourceIn.toFrameIndex(seqRate, RoundingMode::Nearest)) +
                        std::max<std::int64_t>(
                            1,
                            prevClip.timeRemap.effectiveSourceSpan(prevClip.duration)
                                .toFrameIndex(seqRate, RoundingMode::Nearest));
                    const std::int64_t dissFrames = std::clamp<std::int64_t>(
                        incomingDissolve->duration.toFrameIndex(seqRate, RoundingMode::Nearest),
                        1,
                        999);

                    edl << evStr << "  " << prevReel << " " << chanCode << "C        "
                        << tcStr(prevSrcCut) << " " << tcStr(prevSrcCut) << " "
                        << tcStr(recStart) << " " << tcStr(recStart) << "\n";
                    edl << evStr << "  " << reel << " " << chanCode << "D    "
                        << std::setfill('0') << std::setw(3) << dissFrames << " "
                        << tcStr(srcIn) << " " << tcStr(srcOut) << " "
                        << tcStr(recStart) << " " << tcStr(recEnd) << "\n";
                    emitM2SpeedIfNeeded(reel, vc, srcIn);
                    const std::string fromName =
                        prevClip.name.empty() ? prevClip.id.value() : prevClip.name;
                    const std::string toName = vc.name.empty() ? vc.id.value() : vc.name;
                    edl << "* FROM CLIP NAME: " << fromName << "\n"
                        << "* TO CLIP NAME: " << toName << "\n";
                } else {
                    edl << evStr << "  " << reel << " " << chanCode << "C        "
                        << tcStr(srcIn) << " " << tcStr(srcOut) << " "
                        << tcStr(recStart) << " " << tcStr(recEnd) << "\n";
                    emitM2SpeedIfNeeded(reel, vc, srcIn);
                    const std::string cname = vc.name.empty() ? vc.id.value() : vc.name;
                    edl << "* FROM CLIP NAME: " << cname << "\n";
                }

                if (const auto aIt = project.assets.find(assetId); aIt != project.assets.end() &&
                    !aIt->second.filePath.empty()) {
                    edl << "* SOURCE FILE: " << pathToUtf8(aIt->second.filePath) << "\n";
                }
                edl << "\n";
            }
        }

        // Unlinked standalone audio clips on primary audio track
        if (includePrimaryAudio && primaryAudioTrack != nullptr) {
            for (const Clip& ac : primaryAudioTrack->clips) {
                if (!ac.enabled || ac.audioSettings.muted ||
                    pairedAudioClips.contains(ac.id)) {
                    continue;
                }
                const auto* mediaSrc = std::get_if<MediaClipSource>(&ac.source);
                if (mediaSrc == nullptr) continue;

                const std::string reel = getReel(mediaSrc->assetId);
                const std::int64_t recStart =
                    std::max<std::int64_t>(0, ac.timelineStart.toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t recDur =
                    std::max<std::int64_t>(1, ac.duration.toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t recEnd = recStart + recDur;
                const std::int64_t srcIn =
                    std::max<std::int64_t>(0, ac.sourceIn.toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t srcSpan = std::max<std::int64_t>(
                    1,
                    ac.timeRemap.effectiveSourceSpan(ac.duration)
                        .toFrameIndex(seqRate, RoundingMode::Nearest));
                const std::int64_t srcOut = srcIn + srcSpan;

                edl << formatEventNum(eventNum++) << "  " << reel << " AA    C        "
                    << tcStr(srcIn) << " " << tcStr(srcOut) << " "
                    << tcStr(recStart) << " " << tcStr(recEnd) << "\n";
                const std::string cname = ac.name.empty() ? ac.id.value() : ac.name;
                edl << "* FROM CLIP NAME: " << cname << "\n";
                if (const auto aIt = project.assets.find(mediaSrc->assetId);
                    aIt != project.assets.end() && !aIt->second.filePath.empty()) {
                    edl << "* SOURCE FILE: " << pathToUtf8(aIt->second.filePath) << "\n";
                }
                edl << "\n";
            }
        }

        // Sequence markers on the first EDL file
        if (outIdx == 0) {
            for (const TimelineMarker& m : seq.markers) {
                const std::int64_t mf =
                    std::max<std::int64_t>(0, m.time.toFrameIndex(seqRate, RoundingMode::Nearest));
                std::string label = m.name.empty() ? "Marker" : m.name;
                if (!m.note.empty()) {
                    label += " - " + m.note;
                }
                edl << "* LOC: " << tcStr(mf) << " " << markerColorToEdlName(m.color)
                    << "    " << label << "\n";
            }
        }

        ExportedEdlFile file;
        file.trackName = (vTrack != nullptr && !vTrack->name.empty())
                             ? vTrack->name
                             : ("V" + std::to_string(outIdx + 1));
        file.videoTrackIndex = outIdx;
        file.content = edl.str();
        return file;
    };

    std::vector<ExportedEdlFile> out;
    if (activeVideoTracks.empty()) {
        out.push_back(buildSingleEdl(nullptr, 0, /*includePrimaryAudio=*/true));
    } else {
        for (std::size_t i = 0; i < activeVideoTracks.size(); ++i) {
            out.push_back(buildSingleEdl(activeVideoTracks[i], i, /*includePrimaryAudio=*/i == 0));
        }
    }
    return out;
}

} // namespace

Result<TimelineExportPackage> exportSequenceToInterchange(
    const Project& project,
    const SequenceId& sequenceId,
    const TimelineExportOptions& options) {
    const auto it = project.sequences.find(sequenceId);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "Sequence not found in project.");
    }

    TimelineExportPackage pkg;
    pkg.format = options.format;
    auditSequenceFeatures(project, it->second, options, pkg.report);

    if (options.format == TimelineInterchangeFormat::Fcp7Xml) {
        pkg.xmlContent = exportFcp7XmlString(project, it->second, options);
    } else {
        pkg.edlFiles = exportCmx3600EdlFiles(project, it->second, options);
    }
    return pkg;
}

// ===============================================================================================
// Import (`FCP7 XML` v5 + `CMX 3600 EDL`)
// ===============================================================================================

namespace {

struct ParsedXmlFileInfo {
    std::string id;
    std::string name;
    fs::path filePath;
    Rational rate = kRate30;
    std::int64_t durationFrames = 0;
    bool hasVideo = false;
    bool hasAudio = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t sampleRate = 48000;
    std::uint32_t audioChannels = 2;
};

[[nodiscard]] std::optional<Rational> parseRateNode(const XmlNode* rateNode) noexcept {
    if (rateNode == nullptr) return std::nullopt;
    const auto tb = parseStrictInt64(rateNode->childText("timebase"));
    if (!tb.has_value() || *tb <= 0 || *tb > 240) {
        return std::nullopt;
    }
    const std::string_view ntscStr = rateNode->childText("ntsc");
    const bool ntsc = iequalsAscii(ntscStr, "TRUE") || ntscStr == "1";
    return rateFromTimebaseAndNtsc(*tb, ntsc);
}

[[nodiscard]] bool parseBoolText(std::string_view s, bool defaultVal) noexcept {
    s = trimView(s);
    if (s.empty()) return defaultVal;
    if (iequalsAscii(s, "TRUE") || s == "1" || iequalsAscii(s, "YES")) return true;
    if (iequalsAscii(s, "FALSE") || s == "0" || iequalsAscii(s, "NO")) return false;
    return defaultVal;
}

void collectFileDefinitionsRecursive(const XmlNode& node,
                                     const fs::path& baseDir,
                                     std::unordered_map<std::string, ParsedXmlFileInfo>& outFiles,
                                     InterchangeReport& report) {
    if (node.name == "file") {
        const auto idAttr = node.attr("id");
        const std::string id = idAttr.has_value() ? std::string(*idAttr) : std::string{};
        const bool hasDetails = !node.children.empty();
        if (hasDetails) {
            ParsedXmlFileInfo info;
            if (!id.empty()) {
                if (const auto existing = outFiles.find(id); existing != outFiles.end()) {
                    info = existing->second;
                }
                info.id = id;
            }
            if (const auto nm = node.childText("name"); !nm.empty()) {
                info.name = std::string(nm);
            }
            if (const auto purl = node.childText("pathurl"); !purl.empty()) {
                auto pathRes = fileUrlOrPathToPath(purl, baseDir);
                if (pathRes.hasValue()) {
                    info.filePath = std::move(pathRes.value());
                } else {
                    addReportItem(report, "Media Path", pathRes.error().message);
                }
            }
            if (const auto r = parseRateNode(node.child("rate"))) {
                info.rate = *r;
            }
            if (const auto dur = parseStrictInt64(node.childText("duration"));
                dur.has_value() && *dur > 0 && *dur <= kMaxTimelineFrames) {
                info.durationFrames = *dur;
            }
            if (const XmlNode* mediaNode = node.child("media")) {
                if (const XmlNode* vNode = mediaNode->child("video")) {
                    info.hasVideo = true;
                    if (const XmlNode* sc = vNode->child("samplecharacteristics")) {
                        if (auto w = parseStrictInt64(sc->childText("width"));
                            w.has_value() && *w > 0 && *w <= 16384) {
                            info.width = static_cast<std::uint32_t>(*w);
                        }
                        if (auto h = parseStrictInt64(sc->childText("height"));
                            h.has_value() && *h > 0 && *h <= 16384) {
                            info.height = static_cast<std::uint32_t>(*h);
                        }
                    }
                }
                if (const XmlNode* aNode = mediaNode->child("audio")) {
                    info.hasAudio = true;
                    if (const XmlNode* sc = aNode->child("samplecharacteristics")) {
                        if (auto sr = parseStrictInt64(sc->childText("samplerate"));
                            sr.has_value() && *sr >= 8000 && *sr <= 192000) {
                            info.sampleRate = static_cast<std::uint32_t>(*sr);
                        }
                    }
                    if (auto ch = parseStrictInt64(aNode->childText("channelcount"));
                        ch.has_value() && *ch >= 1 && *ch <= 16) {
                        info.audioChannels = static_cast<std::uint32_t>(*ch);
                    }
                }
            }
            if (!id.empty()) {
                outFiles[id] = std::move(info);
            }
        }
    }
    for (const XmlNode& child : node.children) {
        collectFileDefinitionsRecursive(child, baseDir, outFiles, report);
    }
}

[[nodiscard]] const XmlNode* findFirstSequenceNode(const XmlNode& root) noexcept {
    if (root.name == "sequence") return &root;
    for (const XmlNode& c : root.children) {
        if (c.name == "sequence") return &c;
    }
    for (const XmlNode& c : root.children) {
        if (c.name == "project" || c.name == "bin" || c.name == "children") {
            if (const XmlNode* found = findFirstSequenceNode(c)) {
                return found;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] MarkerColor rgbToMarkerColor(int r, int g, int b) noexcept {
    if (r > 200 && g < 110 && b < 110) return MarkerColor::Red;
    if (r > 210 && g >= 100 && g < 160 && b < 90) return MarkerColor::Orange;
    if (r > 190 && g > 160 && b < 100) return MarkerColor::Yellow;
    if (g > 150 && g > r + 30) return MarkerColor::Green;
    if (r > 130 && b > 150 && g < 140) return MarkerColor::Purple;
    return MarkerColor::Blue;
}

} // namespace

Result<TimelineImportPackage> importSequenceFromFcp7Xml(
    std::string_view xmlBytes,
    const TimelineImportOptions& options) {
    auto utf8Res = normalizeInputTextToUtf8(xmlBytes, kMaxXmlFileBytes);
    if (!utf8Res.hasValue()) {
        return Err(utf8Res.error().code, utf8Res.error().message);
    }

    SafeXmlReader reader(*utf8Res);
    auto docRes = reader.parseDocument();
    if (!docRes.hasValue()) {
        return Err(docRes.error().code, docRes.error().message);
    }
    const XmlNode& root = docRes.value();
    if (root.name != "xmeml") {
        return Err(ErrorCode::ParseError,
                   "Not a Final Cut Pro 7 XML file (expected <xmeml> root element).");
    }
    if (const auto ver = root.attr("version");
        ver.has_value() && *ver != "5" && *ver != "4") {
        return Err(ErrorCode::UnsupportedSchemaVersion,
                   "Unsupported xmeml version '" + std::string(*ver) + "' (expected version 4 or 5).");
    }

    TimelineImportPackage pkg;
    std::unordered_map<std::string, ParsedXmlFileInfo> fileDefs;
    collectFileDefinitionsRecursive(root, options.baseDirectory, fileDefs, pkg.report);

    const XmlNode* seqNode = findFirstSequenceNode(root);
    if (seqNode == nullptr) {
        return Err(ErrorCode::SchemaMissingField,
                   "The XML file does not contain a <sequence> element.");
    }

    Sequence seq;
    seq.id = SequenceId{"seq_imported"};
    seq.name = std::string(seqNode->childText("name"));
    if (seq.name.empty()) seq.name = "Imported Sequence";

    Rational seqRate = options.fallbackFrameRate;
    if (const auto r = parseRateNode(seqNode->child("rate"))) {
        seqRate = *r;
    }
    seq.frameRate = seqRate;
    seq.width = options.fallbackWidth;
    seq.height = options.fallbackHeight;

    bool dfDisplay = supportsDropFrame(seqRate);
    if (const XmlNode* tcNode = seqNode->child("timecode")) {
        const std::string_view dfStr = tcNode->childText("displayformat");
        if (iequalsAscii(dfStr, "NDF")) dfDisplay = false;
        else if (iequalsAscii(dfStr, "DF") && supportsDropFrame(seqRate)) dfDisplay = true;
    }

    const XmlNode* mediaNode = seqNode->child("media");
    if (mediaNode != nullptr) {
        if (const XmlNode* videoNode = mediaNode->child("video")) {
            if (const XmlNode* fmtNode = videoNode->child("format")) {
                if (const XmlNode* scNode = fmtNode->child("samplecharacteristics")) {
                    if (const auto r = parseRateNode(scNode->child("rate"))) {
                        seqRate = *r;
                        seq.frameRate = seqRate;
                    }
                    if (const auto w = parseStrictInt64(scNode->childText("width"))) {
                        if (*w < 16 || *w > 16384) {
                            return Err(ErrorCode::InvalidArgument, "Invalid sequence width in XML.");
                        }
                        seq.width = static_cast<std::uint32_t>((*w + 1) & ~std::int64_t{1});
                    }
                    if (const auto h = parseStrictInt64(scNode->childText("height"))) {
                        if (*h < 16 || *h > 16384) {
                            return Err(ErrorCode::InvalidArgument, "Invalid sequence height in XML.");
                        }
                        seq.height = static_cast<std::uint32_t>((*h + 1) & ~std::int64_t{1});
                    }
                }
            }
        }
        if (const XmlNode* audioNode = mediaNode->child("audio")) {
            if (const XmlNode* fmtNode = audioNode->child("format")) {
                if (const XmlNode* scNode = fmtNode->child("samplecharacteristics")) {
                    if (const auto sr = parseStrictInt64(scNode->childText("samplerate"));
                        sr.has_value() && *sr >= 8000 && *sr <= 192000) {
                        seq.sampleRate = static_cast<std::uint32_t>(*sr);
                    }
                }
            }
        }
    }
    seq.aspectLabel = CanvasPresetCatalog::inferAspectLabel(seq.width, seq.height);

    // Map unique file paths / file IDs -> `AssetId` & `MediaAsset`
    std::unordered_map<std::string, AssetId> assetIdByKey;
    std::unordered_map<AssetId, std::size_t> assetIndexById;
    int nextAssetCounter = 1;

    auto ensureAsset = [&](const ParsedXmlFileInfo& info, bool usedAsVideo, bool usedAsAudio) -> AssetId {
        const std::string dedupKey =
            !info.filePath.empty() ? ("path:" + pathToGenericUtf8(info.filePath))
            : (!info.id.empty() ? ("id:" + info.id) : ("name:" + info.name));

        if (const auto existing = assetIdByKey.find(dedupKey); existing != assetIdByKey.end()) {
            MediaAsset& a = pkg.assets[assetIndexById.at(existing->second)];
            if (usedAsVideo && !a.video.has_value()) {
                VideoStreamInfo vs;
                vs.width = info.width > 0 ? info.width : seq.width;
                vs.height = info.height > 0 ? info.height : seq.height;
                vs.nominalFps = info.rate;
                a.video = vs;
            }
            if (usedAsAudio && !a.audio.has_value()) {
                AudioStreamInfo as;
                as.sampleRate = info.sampleRate;
                as.channels = info.audioChannels;
                a.audio = as;
            }
            if (a.video.has_value() && a.audio.has_value()) a.kind = MediaKind::VideoAudio;
            else if (a.video.has_value()) a.kind = MediaKind::Video;
            else if (a.audio.has_value()) a.kind = MediaKind::Audio;
            return existing->second;
        }

        const AssetId aid{"asset_imp_" + std::to_string(nextAssetCounter++)};
        MediaAsset asset;
        asset.id = aid;
        asset.filePath = info.filePath;
        asset.name = !info.name.empty()
                         ? info.name
                         : (!info.filePath.empty() ? pathToUtf8(info.filePath.filename()) : aid.value());
        asset.duration = info.durationFrames > 0
                             ? RationalTime{info.durationFrames, info.rate}
                             : RationalTime{3600 * nominalTimebaseForRate(seqRate), seqRate};

        const bool hasV = info.hasVideo || usedAsVideo;
        const bool hasA = info.hasAudio || usedAsAudio;
        if (hasV) {
            VideoStreamInfo vs;
            vs.width = info.width > 0 ? info.width : seq.width;
            vs.height = info.height > 0 ? info.height : seq.height;
            vs.nominalFps = info.rate;
            asset.video = vs;
        }
        if (hasA) {
            AudioStreamInfo as;
            as.sampleRate = info.sampleRate;
            as.channels = info.audioChannels;
            asset.audio = as;
        }
        asset.kind = (hasV && hasA) ? MediaKind::VideoAudio
                     : (hasV ? MediaKind::Video : MediaKind::Audio);

        assetIdByKey.emplace(dedupKey, aid);
        assetIndexById.emplace(aid, pkg.assets.size());
        pkg.assets.push_back(std::move(asset));
        return aid;
    };

    // Union-find / adjacency for `<link>` groups across video & audio clipitems
    std::unordered_map<std::string, std::vector<std::string>> xmlLinkEdges;
    std::unordered_map<std::string, ClipId> xmlIdToClipId;
    std::size_t totalImportedClips = 0;
    int nextClipCounter = 1;
    int nextTransCounter = 1;

    struct RawTrackElement {
        bool isTransition = false;
        const XmlNode* node = nullptr;
        // For transitionitem:
        std::int64_t trStart = 0;
        std::int64_t trEnd = 0;
        CutAlignment trAlignment = CutAlignment::Center;
        std::string trEffectName;
        // Computed cut point:
        std::int64_t trCutFrame = 0;
    };

    auto parseTrackItems = [&](const XmlNode& trackNode,
                               bool isVideoTrack,
                               std::size_t trackIdx1Based) -> Result<Track> {
        Track track;
        track.id = TrackId{(isVideoTrack ? "v_imp_" : "a_imp_") + std::to_string(trackIdx1Based)};
        track.name = (isVideoTrack ? "V" : "A") + std::to_string(trackIdx1Based);
        track.type = isVideoTrack ? TrackType::Video : TrackType::Audio;

        const bool enabledFlag = parseBoolText(trackNode.childText("enabled"), true);
        track.locked = parseBoolText(trackNode.childText("locked"), false);
        if (isVideoTrack) {
            track.visible = enabledFlag;
        } else {
            track.muted = !enabledFlag;
        }

        // First pass over track children so `<transitionitem>` cut frames can resolve `-1` start/end
        std::vector<RawTrackElement> rawElems;
        for (const XmlNode& child : trackNode.children) {
            if (child.name == "clipitem") {
                rawElems.push_back(RawTrackElement{false, &child});
            } else if (child.name == "transitionitem") {
                const auto st = parseStrictInt64(child.childText("start"));
                const auto en = parseStrictInt64(child.childText("end"));
                if (!st.has_value() || !en.has_value() || *st < 0 || *en <= *st ||
                    *en > kMaxTimelineFrames) {
                    continue;
                }
                RawTrackElement te;
                te.isTransition = true;
                te.node = &child;
                te.trStart = *st;
                te.trEnd = *en;
                const std::string_view alignStr = child.childText("alignment");
                if (iequalsAscii(alignStr, "start") || iequalsAscii(alignStr, "start-black")) {
                    te.trAlignment = CutAlignment::Out;
                    te.trCutFrame = te.trStart;
                } else if (iequalsAscii(alignStr, "end") || iequalsAscii(alignStr, "end-black")) {
                    te.trAlignment = CutAlignment::In;
                    te.trCutFrame = te.trEnd;
                } else {
                    te.trAlignment = CutAlignment::Center;
                    te.trCutFrame = te.trStart + (te.trEnd - te.trStart) / 2;
                }
                if (const XmlNode* eff = child.child("effect")) {
                    te.trEffectName = std::string(eff->childText("name"));
                    if (te.trEffectName.empty()) {
                        te.trEffectName = std::string(eff->childText("effectid"));
                    }
                }
                rawElems.push_back(std::move(te));
            } else if (child.name == "generatoritem") {
                const std::string gname(child.childText("name"));
                addReportItem(pkg.report,
                              "Generator / Title",
                              "Generator or title item '" +
                                  (gname.empty() ? std::string("Untitled") : gname) +
                                  "' on track " + track.name + " was skipped.");
            } else if (child.name == "filter") {
                std::string fname;
                if (const XmlNode* eff = child.child("effect")) {
                    fname = std::string(eff->childText("name"));
                }
                addReportItem(pkg.report,
                              "Track Effect",
                              "Track filter '" + (fname.empty() ? std::string("Effect") : fname) +
                                  "' on track " + track.name + " was skipped.");
            }
        }

        struct BuiltClipRecord {
            std::size_t rawElemIdx = 0;
            ClipId clipId;
        };
        std::vector<BuiltClipRecord> builtClips;

        for (std::size_t idx = 0; idx < rawElems.size(); ++idx) {
            if (rawElems[idx].isTransition) continue;
            if (++totalImportedClips > kMaxInterchangeClips) {
                return Err(ErrorCode::OutOfRange, "Timeline contains too many clips.");
            }
            const XmlNode& ci = *rawElems[idx].node;
            const std::string cname(ci.childText("name"));

            if (ci.child("sequence") != nullptr) {
                addReportItem(pkg.report,
                              "Nested Sequence",
                              "Nested sequence clip '" +
                                  (cname.empty() ? std::string("Nested") : cname) +
                                  "' on track " + track.name + " was skipped.");
                continue;
            }

            const auto rawStartOpt = parseStrictInt64(ci.childText("start"));
            const auto rawEndOpt = parseStrictInt64(ci.childText("end"));
            const auto rawInOpt = parseStrictInt64(ci.childText("in"));
            const auto rawOutOpt = parseStrictInt64(ci.childText("out"));
            if (!rawStartOpt.has_value() || !rawEndOpt.has_value() ||
                !rawInOpt.has_value() || !rawOutOpt.has_value()) {
                return Err(ErrorCode::ParseError,
                           "Clip item '" + cname + "' is missing start/end/in/out numbers.");
            }

            std::int64_t startF = *rawStartOpt;
            std::int64_t endF = *rawEndOpt;
            std::int64_t inF = *rawInOpt;
            std::int64_t outF = *rawOutOpt;

            // Resolve FCP7 `-1` transition-bridged start/end frames
            if (startF == -1 && idx > 0 && rawElems[idx - 1].isTransition) {
                const auto& prevTr = rawElems[idx - 1];
                startF = prevTr.trCutFrame;
                if (endF > startF && (outF - inF) == (endF - prevTr.trStart)) {
                    inF += (prevTr.trCutFrame - prevTr.trStart);
                }
            }
            if (endF == -1 && idx + 1 < rawElems.size() && rawElems[idx + 1].isTransition) {
                const auto& nextTr = rawElems[idx + 1];
                endF = nextTr.trCutFrame;
                if (startF >= 0 && (outF - inF) == (nextTr.trEnd - startF)) {
                    outF -= (nextTr.trEnd - nextTr.trCutFrame);
                }
            }

            if (startF < 0 || endF <= startF || endF > kMaxTimelineFrames || inF < 0 || outF < inF ||
                outF > kMaxTimelineFrames * 10) {
                return Err(ErrorCode::InvalidArgument,
                           "Invalid or out-of-range frame numbers on clip '" + cname + "'.");
            }

            Rational clipItemRate = seqRate;
            if (const auto r = parseRateNode(ci.child("rate"))) {
                clipItemRate = *r;
            }

            // Resolve `<file>`
            ParsedXmlFileInfo fileInfo;
            fileInfo.name = cname;
            fileInfo.rate = clipItemRate;
            if (const XmlNode* fNode = ci.child("file")) {
                if (const auto fid = fNode->attr("id")) {
                    if (const auto defIt = fileDefs.find(std::string(*fid));
                        defIt != fileDefs.end()) {
                        fileInfo = defIt->second;
                    } else {
                        fileInfo.id = std::string(*fid);
                    }
                }
                if (const auto purl = fNode->childText("pathurl"); !purl.empty()) {
                    if (auto pr = fileUrlOrPathToPath(purl, options.baseDirectory); pr.hasValue()) {
                        fileInfo.filePath = std::move(pr.value());
                    }
                }
                if (const auto fnm = fNode->childText("name"); !fnm.empty()) {
                    fileInfo.name = std::string(fnm);
                }
            }

            const AssetId aid = ensureAsset(fileInfo, isVideoTrack, !isVideoTrack);

            if (const auto compMode = ci.childText("compositemode");
                !compMode.empty() && !iequalsAscii(compMode, "normal")) {
                addReportItem(pkg.report,
                              "Blend Mode",
                              "Composite mode '" + std::string(compMode) + "' on clip '" +
                                  (cname.empty() ? aid.value() : cname) + "' was not applied.");
            }

            Clip clip;
            clip.id = ClipId{"clip_imp_" + std::to_string(nextClipCounter++)};
            clip.name = cname.empty() ? fileInfo.name : cname;
            clip.enabled = parseBoolText(ci.childText("enabled"), true);
            clip.source = MediaClipSource{aid};
            clip.timelineStart = RationalTime{startF, seqRate};
            clip.duration = RationalTime{endF - startF, seqRate};

            // First scan filters for `timeremap` so `effSpeed` is known before mapping `<when>` keyframes
            double effSpeed = 1.0;
            bool isReverse = false;
            for (const XmlNode& child : ci.children) {
                if (child.name != "filter") continue;
                const XmlNode* eff = child.child("effect");
                if (eff == nullptr) continue;
                const std::string effId = toLowerAscii(eff->childText("effectid"));
                if (effId == "timeremap") {
                    bool variableSpeed = false;
                    for (const XmlNode& param : eff->children) {
                        if (param.name != "parameter") continue;
                        const std::string pid = toLowerAscii(param.childText("parameterid"));
                        if (pid == "speed") {
                            if (const auto sv = parseStrictDouble(param.childText("value"))) {
                                if (*sv < 0.0) isReverse = true;
                                effSpeed = std::clamp(std::abs(*sv) / 100.0, 0.1, 100.0);
                            }
                            if (param.child("keyframe") != nullptr) variableSpeed = true;
                        } else if (pid == "reverse") {
                            if (parseBoolText(param.childText("value"), false)) {
                                isReverse = true;
                            }
                        } else if (pid == "variablespeed") {
                            if (parseBoolText(param.childText("value"), false)) {
                                variableSpeed = true;
                            }
                        } else if (pid == "graphdict") {
                            variableSpeed = true;
                        }
                    }
                    if (variableSpeed) {
                        addReportItem(pkg.report,
                                      "Speed Ramp",
                                      "Variable speed ramp on clip '" + clip.name +
                                          "' is not supported; imported with constant speed.");
                    }
                }
            }

            // Distinguish unscaled `[in, out]` vs FCP7 speed-scaled `[in, out]`
            std::int64_t resolvedSourceInFrames = inF;
            if (std::abs(effSpeed - 1.0) > 1e-4) {
                const double inOutSpan = static_cast<double>(outF - inF);
                const double tlDurInClipRate =
                    RationalTime{endF - startF, seqRate}.toSecondsDouble() * clipItemRate.toDouble();
                const double diffUnscaled = std::abs(inOutSpan - tlDurInClipRate * effSpeed);
                const double diffScaled = std::abs(inOutSpan - tlDurInClipRate);
                if (diffScaled + 0.5 < diffUnscaled) {
                    resolvedSourceInFrames =
                        static_cast<std::int64_t>(std::llround(static_cast<double>(inF) * effSpeed));
                }
            }

            clip.sourceIn = RationalTime{resolvedSourceInFrames, clipItemRate};
            clip.timeRemap.mode = TimeRemapMode::Constant;
            clip.timeRemap.rate = effSpeed;
            clip.timeRemap.reverse = isReverse;
            if (std::abs(effSpeed - 1.0) > 1e-4 || isReverse) {
                const auto spanFrames = static_cast<std::int64_t>(
                    std::max(1.0, std::round(static_cast<double>(endF - startF) * effSpeed)));
                clip.timeRemap.constantSourceSpan = RationalTime{spanFrames, seqRate};
            }

            // Ensure fallback asset duration covers the used media range
            {
                MediaAsset& targetAsset = pkg.assets[assetIndexById.at(aid)];
                const RationalTime minNeeded =
                    clip.sourceIn + clip.timeRemap.effectiveSourceSpan(clip.duration);
                if (targetAsset.duration < minNeeded) {
                    targetAsset.duration = minNeeded;
                }
            }

            const std::int64_t maxClipFrames = std::max<std::int64_t>(
                0, RationalTime{endF - startF, seqRate}.toFrameIndex(clipItemRate, RoundingMode::Nearest));
            auto xmlWhenToLocalTime = [&](std::int64_t whenVal) -> RationalTime {
                const double delta = static_cast<double>(whenVal - inF) / std::max(0.1, effSpeed);
                const auto localF = std::clamp<std::int64_t>(
                    static_cast<std::int64_t>(std::llround(delta)), 0, maxClipFrames);
                return RationalTime{localF, clipItemRate}.rescaledTo(seqRate, RoundingMode::Nearest);
            };

            // Parse remaining `<filter>` blocks (Opacity, Basic Motion, Audio Levels, or report unsupported)
            bool hasPosX = false;
            bool hasPosY = false;
            float staticPosX = 0.0f;
            float staticPosY = 0.0f;

            for (const XmlNode& child : ci.children) {
                if (child.name == "link") {
                    const std::string selfXmlId =
                        ci.attr("id").has_value() ? std::string(*ci.attr("id")) : std::string{};
                    const std::string targetXmlId(child.childText("linkclipref"));
                    if (!selfXmlId.empty() && !targetXmlId.empty() && selfXmlId != targetXmlId) {
                        xmlLinkEdges[selfXmlId].push_back(targetXmlId);
                        xmlLinkEdges[targetXmlId].push_back(selfXmlId);
                    }
                    continue;
                }
                if (child.name != "filter") continue;
                const XmlNode* eff = child.child("effect");
                if (eff == nullptr) continue;

                const std::string effId = toLowerAscii(eff->childText("effectid"));
                const std::string effName(eff->childText("name"));
                if (effId == "timeremap") {
                    continue; // Already handled above
                }

                if (effId == "opacity") {
                    for (const XmlNode& param : eff->children) {
                        if (param.name != "parameter") continue;
                        if (toLowerAscii(param.childText("parameterid")) != "opacity") continue;
                        if (const auto v = parseStrictDouble(param.childText("value"))) {
                            clip.opacity.setStaticValue(
                                std::clamp(static_cast<float>(*v / 100.0), 0.0f, 1.0f));
                        }
                        std::vector<Keyframe<float>> kfs;
                        for (const XmlNode& kn : param.children) {
                            if (kn.name != "keyframe" || kfs.size() >= kMaxKeyframesPerParameter) continue;
                            const auto w = parseStrictInt64(kn.childText("when"));
                            const auto kv = parseStrictDouble(kn.childText("value"));
                            if (!w.has_value() || !kv.has_value()) continue;
                            Keyframe<float> kf;
                            kf.time = xmlWhenToLocalTime(*w);
                            kf.value = std::clamp(static_cast<float>(*kv / 100.0), 0.0f, 1.0f);
                            kf.interpolation = InterpolationMode::Linear;
                            kfs.push_back(kf);
                        }
                        if (!kfs.empty()) clip.opacity.setKeyframes(std::move(kfs));
                    }
                } else if (effId == "basic") {
                    for (const XmlNode& param : eff->children) {
                        if (param.name != "parameter") continue;
                        const std::string pid = toLowerAscii(param.childText("parameterid"));
                        if (pid == "scale") {
                            if (const auto v = parseStrictDouble(param.childText("value"))) {
                                const float s = std::clamp(static_cast<float>(*v / 100.0), 0.0f, 100.0f);
                                clip.transform.scale.setStaticValue(Vec2{s, s});
                                clip.transform.scaleX.setStaticValue(s);
                                clip.transform.scaleY.setStaticValue(s);
                            }
                            std::vector<Keyframe<Vec2>> kfs;
                            for (const XmlNode& kn : param.children) {
                                if (kn.name != "keyframe" || kfs.size() >= kMaxKeyframesPerParameter) continue;
                                const auto w = parseStrictInt64(kn.childText("when"));
                                const auto kv = parseStrictDouble(kn.childText("value"));
                                if (!w.has_value() || !kv.has_value()) continue;
                                const float s = std::clamp(static_cast<float>(*kv / 100.0), 0.0f, 100.0f);
                                Keyframe<Vec2> kf;
                                kf.time = xmlWhenToLocalTime(*w);
                                kf.value = Vec2{s, s};
                                kf.interpolation = InterpolationMode::Linear;
                                kfs.push_back(kf);
                            }
                            if (!kfs.empty()) clip.transform.scale.setKeyframes(std::move(kfs));
                        } else if (pid == "rotation") {
                            if (const auto v = parseStrictDouble(param.childText("value"))) {
                                clip.transform.rotationDegrees.setStaticValue(
                                    std::clamp(static_cast<float>(*v), -8640.0f, 8640.0f));
                            }
                            std::vector<Keyframe<float>> kfs;
                            for (const XmlNode& kn : param.children) {
                                if (kn.name != "keyframe" || kfs.size() >= kMaxKeyframesPerParameter) continue;
                                const auto w = parseStrictInt64(kn.childText("when"));
                                const auto kv = parseStrictDouble(kn.childText("value"));
                                if (!w.has_value() || !kv.has_value()) continue;
                                Keyframe<float> kf;
                                kf.time = xmlWhenToLocalTime(*w);
                                kf.value = std::clamp(static_cast<float>(*kv), -8640.0f, 8640.0f);
                                kf.interpolation = InterpolationMode::Linear;
                                kfs.push_back(kf);
                            }
                            if (!kfs.empty()) clip.transform.rotationDegrees.setKeyframes(std::move(kfs));
                        } else if (pid == "center") {
                            if (const XmlNode* valNode = param.child("value")) {
                                if (const auto hx = parseStrictDouble(valNode->childText("horiz"))) {
                                    staticPosX = std::clamp(static_cast<float>(*hx), -20.0f, 20.0f);
                                    hasPosX = true;
                                }
                                if (const auto vy = parseStrictDouble(valNode->childText("vert"))) {
                                    staticPosY = std::clamp(static_cast<float>(*vy), -20.0f, 20.0f);
                                    hasPosY = true;
                                }
                            }
                            std::vector<Keyframe<Vec2>> kfs;
                            for (const XmlNode& kn : param.children) {
                                if (kn.name != "keyframe" || kfs.size() >= kMaxKeyframesPerParameter) continue;
                                const auto w = parseStrictInt64(kn.childText("when"));
                                const XmlNode* kvNode = kn.child("value");
                                if (!w.has_value() || kvNode == nullptr) continue;
                                const auto hx = parseStrictDouble(kvNode->childText("horiz"));
                                const auto vy = parseStrictDouble(kvNode->childText("vert"));
                                if (!hx.has_value() || !vy.has_value()) continue;
                                Keyframe<Vec2> kf;
                                kf.time = xmlWhenToLocalTime(*w);
                                kf.value = Vec2{
                                    std::clamp(static_cast<float>(*hx), -20.0f, 20.0f),
                                    std::clamp(static_cast<float>(*vy), -20.0f, 20.0f),
                                };
                                kf.interpolation = InterpolationMode::Linear;
                                kfs.push_back(kf);
                            }
                            if (!kfs.empty()) clip.transform.position.setKeyframes(std::move(kfs));
                        } else if (pid == "anchor") {
                            if (const XmlNode* valNode = param.child("value")) {
                                const auto ax = parseStrictDouble(valNode->childText("horiz"));
                                const auto ay = parseStrictDouble(valNode->childText("vert"));
                                if ((ax.has_value() && std::abs(*ax) > 1e-4) ||
                                    (ay.has_value() && std::abs(*ay) > 1e-4)) {
                                    addReportItem(pkg.report,
                                                  "Transform",
                                                  "Custom anchor offset on clip '" + clip.name +
                                                      "' was not applied.");
                                }
                            }
                        }
                    }
                } else if (effId == "audiolevels") {
                    auto linearToDb = [](double lin) -> float {
                        if (lin <= 1e-5) return -96.0f;
                        return std::clamp(static_cast<float>(20.0 * std::log10(lin)), -96.0f, 24.0f);
                    };
                    for (const XmlNode& param : eff->children) {
                        if (param.name != "parameter") continue;
                        if (toLowerAscii(param.childText("parameterid")) != "level") continue;
                        if (const auto v = parseStrictDouble(param.childText("value"))) {
                            clip.audioSettings.gainDb.setStaticValue(linearToDb(*v));
                        }
                        std::vector<Keyframe<float>> kfs;
                        for (const XmlNode& kn : param.children) {
                            if (kn.name != "keyframe" || kfs.size() >= kMaxKeyframesPerParameter) continue;
                            const auto w = parseStrictInt64(kn.childText("when"));
                            const auto kv = parseStrictDouble(kn.childText("value"));
                            if (!w.has_value() || !kv.has_value()) continue;
                            Keyframe<float> kf;
                            kf.time = xmlWhenToLocalTime(*w);
                            kf.value = linearToDb(*kv);
                            kf.interpolation = InterpolationMode::Linear;
                            kfs.push_back(kf);
                        }
                        if (!kfs.empty()) clip.audioSettings.gainDb.setKeyframes(std::move(kfs));
                    }
                } else if (effId == "audiopan") {
                    // Neutral pan (`0`) is often emitted by default by Premiere/Resolve; only warn if non-zero!
                    bool nonZeroPan = false;
                    for (const XmlNode& param : eff->children) {
                        if (param.name != "parameter") continue;
                        if (const auto pv = parseStrictDouble(param.childText("value"));
                            pv.has_value() && std::abs(*pv) > 1e-3) {
                            nonZeroPan = true;
                        }
                        if (param.child("keyframe") != nullptr) nonZeroPan = true;
                    }
                    if (nonZeroPan) {
                        addReportItem(pkg.report,
                                      "Audio Pan",
                                      "Audio pan setting on clip '" + clip.name + "' was skipped.");
                    }
                } else {
                    const std::string label = !effName.empty() ? effName : effId;
                    addReportItem(pkg.report,
                                  "Unsupported Effect",
                                  "Effect '" + (label.empty() ? std::string("Unknown") : label) +
                                      "' on clip '" + clip.name + "' was skipped.");
                }
            }

            if (hasPosX || hasPosY) {
                clip.transform.position.setStaticValue(Vec2{staticPosX, staticPosY});
                clip.transform.positionX.setStaticValue(staticPosX);
                clip.transform.positionY.setStaticValue(staticPosY);
            }

            if (const auto cidAttr = ci.attr("id"); cidAttr.has_value() && !cidAttr->empty()) {
                xmlIdToClipId.emplace(std::string(*cidAttr), clip.id);
            }
            builtClips.push_back(BuiltClipRecord{idx, clip.id});
            track.clips.push_back(std::move(clip));
        }

        // Enforce sorted non-overlapping clips on the track
        std::sort(track.clips.begin(), track.clips.end(), [](const Clip& a, const Clip& b) {
            return a.timelineStart < b.timelineStart;
        });
        for (std::size_t i = 1; i < track.clips.size();) {
            const RationalTime prevEnd = track.clips[i - 1].timelineRange().end();
            if (track.clips[i].timelineStart < prevEnd) {
                const RationalTime currEnd = track.clips[i].timelineRange().end();
                if (currEnd <= prevEnd) {
                    track.clips.erase(track.clips.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
                const RationalTime trimDelta = prevEnd - track.clips[i].timelineStart;
                track.clips[i].timelineStart = prevEnd;
                track.clips[i].duration = currEnd - prevEnd;
                track.clips[i].sourceIn = track.clips[i].sourceIn + trimDelta;
            }
            ++i;
        }

        // Parse `<transitionitem>`s on video tracks into Cross Dissolve `Transition`s
        for (std::size_t idx = 0; idx < rawElems.size(); ++idx) {
            if (!rawElems[idx].isTransition) continue;
            const auto& te = rawElems[idx];
            if (!isVideoTrack) {
                addReportItem(pkg.report,
                              "Audio Transition",
                              "Audio transition '" +
                                  (te.trEffectName.empty() ? std::string("Crossfade") : te.trEffectName) +
                                  "' on track " + track.name + " was skipped.");
                continue;
            }

            const std::string lowerEff = toLowerAscii(te.trEffectName);
            const bool isDissolve =
                lowerEff.empty() || lowerEff.find("dissolve") != std::string::npos ||
                lowerEff == "cross fade" || lowerEff == "fade";
            if (!isDissolve) {
                addReportItem(pkg.report,
                              "Transition",
                              "Unsupported transition '" + te.trEffectName + "' on track " +
                                  track.name + " was replaced with Cross Dissolve.");
            }

            // Locate adjacent clips before/after `idx`
            ClipId fromId;
            ClipId toId;
            for (const BuiltClipRecord& bc : builtClips) {
                if (bc.rawElemIdx < idx) fromId = bc.clipId;
                if (bc.rawElemIdx > idx && toId.empty()) toId = bc.clipId;
            }

            const auto findClip = [&](const ClipId& cid) -> const Clip* {
                for (const Clip& c : track.clips) {
                    if (c.id == cid) return &c;
                }
                return nullptr;
            };
            const Clip* fc = findClip(fromId);
            const Clip* tc = findClip(toId);

            Transition tr;
            tr.id = TransitionId{"tr_imp_" + std::to_string(nextTransCounter++)};
            tr.shaderId = "cutpro.transition.cross_dissolve";
            tr.duration = RationalTime{te.trEnd - te.trStart, seqRate};
            tr.alignment = te.trAlignment;

            if (fc != nullptr && tc != nullptr && fc->timelineRange().end() == tc->timelineStart) {
                tr.fromClipId = fc->id;
                tr.toClipId = tc->id;
                track.transitions.push_back(std::move(tr));
            } else if (tc != nullptr && tc->timelineStart == RationalTime{te.trStart, seqRate}) {
                tr.toClipId = tc->id;
                tr.alignment = CutAlignment::Out;
                track.transitions.push_back(std::move(tr));
            } else if (fc != nullptr && fc->timelineRange().end() == RationalTime{te.trEnd, seqRate}) {
                tr.fromClipId = fc->id;
                tr.alignment = CutAlignment::In;
                track.transitions.push_back(std::move(tr));
            }
        }

        return track;
    };

    if (mediaNode != nullptr) {
        if (const XmlNode* videoNode = mediaNode->child("video")) {
            std::size_t vCount = 0;
            for (const XmlNode& child : videoNode->children) {
                if (child.name != "track") continue;
                if (++vCount > kMaxInterchangeTracks) {
                    return Err(ErrorCode::OutOfRange, "XML sequence has too many video tracks.");
                }
                auto tRes = parseTrackItems(child, /*isVideoTrack=*/true, vCount);
                if (!tRes.hasValue()) return Err(tRes.error().code, tRes.error().message);
                seq.tracks.push_back(std::move(tRes.value()));
            }
        }
        if (const XmlNode* audioNode = mediaNode->child("audio")) {
            std::size_t aCount = 0;
            for (const XmlNode& child : audioNode->children) {
                if (child.name != "track") continue;
                if (++aCount > kMaxInterchangeTracks) {
                    return Err(ErrorCode::OutOfRange, "XML sequence has too many audio tracks.");
                }
                auto tRes = parseTrackItems(child, /*isVideoTrack=*/false, aCount);
                if (!tRes.hasValue()) return Err(tRes.error().code, tRes.error().message);
                seq.tracks.push_back(std::move(tRes.value()));
            }
        }
    }

    // Ensure at least one video and one audio track exist so the imported sequence is ready to edit
    if (std::none_of(seq.tracks.begin(), seq.tracks.end(),
                     [](const Track& t) { return t.type == TrackType::Video; })) {
        Track vt;
        vt.id = TrackId{"v_imp_1"};
        vt.name = "V1";
        vt.type = TrackType::Video;
        seq.tracks.insert(seq.tracks.begin(), std::move(vt));
    }
    if (std::none_of(seq.tracks.begin(), seq.tracks.end(),
                     [](const Track& t) { return t.type == TrackType::Audio; })) {
        Track at;
        at.id = TrackId{"a_imp_1"};
        at.name = "A1";
        at.type = TrackType::Audio;
        seq.tracks.push_back(std::move(at));
    }

    // Assign connected-component `LinkGroupId`s from `<link>` edges
    std::unordered_map<ClipId, LinkGroupId> assignedLinkByClip;
    std::set<std::string> visitedXmlIds;
    int nextLinkGroupCounter = 1;

    for (const auto& [startXmlId, _] : xmlLinkEdges) {
        if (!visitedXmlIds.insert(startXmlId).second) continue;
        std::vector<std::string> queue{startXmlId};
        std::vector<ClipId> componentClips;
        for (std::size_t q = 0; q < queue.size(); ++q) {
            const std::string cur = queue[q];
            if (const auto cidIt = xmlIdToClipId.find(cur); cidIt != xmlIdToClipId.end()) {
                componentClips.push_back(cidIt->second);
            }
            if (const auto edgeIt = xmlLinkEdges.find(cur); edgeIt != xmlLinkEdges.end()) {
                for (const std::string& nb : edgeIt->second) {
                    if (visitedXmlIds.insert(nb).second) {
                        queue.push_back(nb);
                    }
                }
            }
        }
        if (componentClips.size() >= 2U) {
            const LinkGroupId lgId{"lg_imp_" + std::to_string(nextLinkGroupCounter++)};
            for (const ClipId& cid : componentClips) {
                assignedLinkByClip.emplace(cid, lgId);
            }
        }
    }

    for (Track& t : seq.tracks) {
        for (Clip& c : t.clips) {
            if (const auto it = assignedLinkByClip.find(c.id); it != assignedLinkByClip.end()) {
                c.linkGroupId = it->second;
            }
        }
    }

    // Parse `<sequence><marker>` elements
    int nextMarkerCounter = 1;
    for (const XmlNode& child : seqNode->children) {
        if (child.name != "marker") continue;
        if (seq.markers.size() >= TimelineMarker::kMaxPerSequence) break;
        const auto inOpt = parseStrictInt64(child.childText("in"));
        if (!inOpt.has_value() || *inOpt < 0 || *inOpt > kMaxTimelineFrames) continue;

        TimelineMarker m;
        m.id = MarkerId{"m_imp_" + std::to_string(nextMarkerCounter++)};
        m.time = RationalTime{*inOpt, seqRate};
        m.name = std::string(child.childText("name"));
        m.note = std::string(child.childText("comment"));
        if (const XmlNode* col = child.child("color")) {
            const auto r = parseStrictInt64(col->childText("red")).value_or(59);
            const auto g = parseStrictInt64(col->childText("green")).value_or(130);
            const auto b = parseStrictInt64(col->childText("blue")).value_or(246);
            m.color = rgbToMarkerColor(static_cast<int>(r), static_cast<int>(g), static_cast<int>(b));
        }
        seq.markers.push_back(std::move(m));
    }
    std::sort(seq.markers.begin(), seq.markers.end(),
              [](const TimelineMarker& a, const TimelineMarker& b) { return a.time < b.time; });
    seq.markers.erase(
        std::unique(seq.markers.begin(),
                    seq.markers.end(),
                    [](const TimelineMarker& a, const TimelineMarker& b) { return a.time == b.time; }),
        seq.markers.end());

    (void)dfDisplay;
    pkg.sequence = std::move(seq);
    return pkg;
}

// ---- CMX 3600 EDL Importer --------------------------------------------------------------------

Result<TimelineImportPackage> importSequenceFromCmx3600Edl(
    std::string_view edlBytes,
    const TimelineImportOptions& options) {
    auto utf8Res = normalizeInputTextToUtf8(edlBytes, kMaxEdlFileBytes);
    if (!utf8Res.hasValue()) {
        return Err(utf8Res.error().code, utf8Res.error().message);
    }

    const std::string& text = utf8Res.value();
    std::vector<std::string_view> lines;
    {
        std::size_t pos = 0;
        while (pos <= text.size()) {
            const auto nl = text.find('\n', pos);
            std::string_view line = (nl == std::string::npos)
                                        ? std::string_view(text).substr(pos)
                                        : std::string_view(text).substr(pos, nl - pos);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            lines.push_back(line);
            if (lines.size() > 200'000) {
                return Err(ErrorCode::OutOfRange, "EDL file has too many lines.");
            }
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }

    // Pre-scan for `FCM: DROP FRAME` so if fallbackFrameRate is integer 30/60, we adapt cleanly
    bool seenDropFrameHeader = false;
    for (std::string_view rawLine : lines) {
        const std::string_view l = trimView(rawLine);
        if (l.starts_with("FCM:")) {
            const std::string_view mode = trimView(l.substr(4));
            if (iequalsAscii(mode, "DROP FRAME")) {
                seenDropFrameHeader = true;
                break;
            }
        }
    }

    Rational seqRate =
        (options.fallbackFrameRate.num > 0 && options.fallbackFrameRate.den > 0)
            ? options.fallbackFrameRate
            : kRate30;
    if (seenDropFrameHeader && !supportsDropFrame(seqRate)) {
        seqRate = (nominalTimebaseForRate(seqRate) == 60) ? kRate59_94 : kRate29_97;
    }

    TimelineImportPackage pkg;
    Sequence seq;
    seq.id = SequenceId{"seq_imported_edl"};
    seq.name = "Imported EDL";
    seq.frameRate = seqRate;
    seq.width = std::clamp<std::uint32_t>((options.fallbackWidth + 1U) & ~1U, 16U, 16384U);
    seq.height = std::clamp<std::uint32_t>((options.fallbackHeight + 1U) & ~1U, 16U, 16384U);
    seq.aspectLabel = CanvasPresetCatalog::inferAspectLabel(seq.width, seq.height);

    Track vTrack;
    vTrack.id = TrackId{"v_edl_1"};
    vTrack.name = "V1";
    vTrack.type = TrackType::Video;

    Track aTrack;
    aTrack.id = TrackId{"a_edl_1"};
    aTrack.name = "A1";
    aTrack.type = TrackType::Audio;

    struct PendingEdlEvent {
        std::string eventNum;
        std::string reel;
        bool hasVideo = false;
        bool hasAudio = false;
        bool isDissolve = false;
        std::int64_t dissolveFrames = 0;
        std::int64_t srcIn = 0;
        std::int64_t srcOut = 0;
        std::int64_t recIn = 0;
        std::int64_t recOut = 0;
        double speedMultiplier = 1.0;
        bool reverse = false;
        std::string fromClipName;
        std::string toClipName;
        std::string sourceFileText;
    };

    std::vector<PendingEdlEvent> events;
    bool currentDropFrame = seenDropFrameHeader && supportsDropFrame(seqRate);
    bool recognizedAnyEdlConstruct = false;
    int nextMarkerCounter = 1;

    auto splitWhitespaceTokens = [](std::string_view line) {
        std::vector<std::string_view> out;
        std::size_t i = 0;
        while (i < line.size()) {
            while (i < line.size() && isAsciiSpace(line[i])) ++i;
            if (i >= line.size()) break;
            const std::size_t start = i;
            while (i < line.size() && !isAsciiSpace(line[i])) ++i;
            out.push_back(line.substr(start, i - start));
        }
        return out;
    };

    for (std::string_view rawLine : lines) {
        const std::string_view l = trimView(rawLine);
        if (l.empty()) continue;

        if (l.starts_with("TITLE:")) {
            recognizedAnyEdlConstruct = true;
            const std::string_view t = trimView(l.substr(6));
            if (!t.empty()) seq.name = std::string(t);
            continue;
        }
        if (l.starts_with("FCM:")) {
            recognizedAnyEdlConstruct = true;
            const std::string_view mode = trimView(l.substr(4));
            if (iequalsAscii(mode, "DROP FRAME")) {
                currentDropFrame = supportsDropFrame(seqRate);
            } else if (iequalsAscii(mode, "NON-DROP FRAME")) {
                currentDropFrame = false;
            }
            continue;
        }

        // Comment / metadata lines (`* ...`)
        if (l.front() == '*') {
            recognizedAnyEdlConstruct = true;
            const std::string_view body = trimView(l.substr(1));
            if (iequalsAscii(body.substr(0, std::min<std::size_t>(15, body.size())), "FROM CLIP NAME:")) {
                const std::string_view name = trimView(body.substr(15));
                if (!events.empty() && !name.empty()) {
                    events.back().fromClipName = std::string(name);
                }
            } else if (iequalsAscii(body.substr(0, std::min<std::size_t>(13, body.size())), "TO CLIP NAME:")) {
                const std::string_view name = trimView(body.substr(13));
                if (!events.empty() && !name.empty()) {
                    events.back().toClipName = std::string(name);
                }
            } else if (iequalsAscii(body.substr(0, std::min<std::size_t>(12, body.size())), "SOURCE FILE:")) {
                const std::string_view sf = trimView(body.substr(12));
                if (!events.empty() && !sf.empty()) {
                    events.back().sourceFileText = std::string(sf);
                }
            } else if (iequalsAscii(body.substr(0, std::min<std::size_t>(4, body.size())), "LOC:")) {
                const auto toks = splitWhitespaceTokens(body.substr(4));
                if (toks.size() >= 2 && seq.markers.size() < TimelineMarker::kMaxPerSequence) {
                    const auto tcRes = parseSmpteTimecodeString(toks[0], currentDropFrame);
                    if (tcRes.hasValue()) {
                        const auto fRes = smpteTimecodeToFrameIndex(*tcRes, seqRate);
                        if (fRes.hasValue()) {
                            TimelineMarker m;
                            m.id = MarkerId{"m_edl_" + std::to_string(nextMarkerCounter++)};
                            m.time = RationalTime{*fRes, seqRate};
                            m.color = edlNameToMarkerColor(toks[1]);
                            if (toks.size() >= 3) {
                                const auto labelPos = body.find(toks[2].data(),
                                                                static_cast<std::size_t>(toks[2].data() - body.data()));
                                if (labelPos != std::string_view::npos) {
                                    m.name = std::string(trimView(body.substr(labelPos)));
                                }
                            }
                            if (m.name.empty()) m.name = "Marker";
                            seq.markers.push_back(std::move(m));
                        }
                    }
                }
            } else if (iequalsAscii(body.substr(0, std::min<std::size_t>(7, body.size())), "ASC_SOP") ||
                       iequalsAscii(body.substr(0, std::min<std::size_t>(7, body.size())), "ASC_SAT") ||
                       iequalsAscii(body.substr(0, std::min<std::size_t>(12, body.size())), "EFFECT NAME:")) {
                const std::string_view tag = body.substr(0, std::min<std::size_t>(24, body.find(' ')));
                addReportItem(pkg.report,
                              "EDL Metadata",
                              "Unsupported EDL effect/color directive '" + std::string(tag) + "' was skipped.");
            }
            continue;
        }

        // `M2` constant speed line: `M2   REEL   060.0   00:00:00:00`
        if (l.starts_with("M2 ") || l.starts_with("M2\t")) {
            recognizedAnyEdlConstruct = true;
            const auto toks = splitWhitespaceTokens(l);
            if (toks.size() >= 3 && !events.empty()) {
                if (const auto fpsVal = parseStrictDouble(toks[2])) {
                    const double base = static_cast<double>(nominalTimebaseForRate(seqRate));
                    if (std::abs(*fpsVal) > 0.01) {
                        events.back().reverse = (*fpsVal < 0.0);
                        events.back().speedMultiplier =
                            std::clamp(std::abs(*fpsVal) / base, 0.1, 100.0);
                    } else {
                        addReportItem(pkg.report,
                                      "Freeze Frame",
                                      "Zero-speed M2 freeze frame on EDL event " +
                                          events.back().eventNum + " is not supported.");
                    }
                }
            }
            continue;
        }

        // Ignore auxiliary `AUD` channel list lines with report if >2 channels
        if (l.starts_with("AUD ")) {
            addReportItem(pkg.report,
                          "Audio Channels",
                          "Extra EDL audio channel mapping ('AUD') beyond stereo was skipped.");
            continue;
        }

        // Standard CMX 3600 event line starts with digits (`001` .. `999999`)
        if (std::isdigit(static_cast<unsigned char>(l.front()))) {
            const auto toks = splitWhitespaceTokens(l);
            if (toks.size() < 8) {
                return Err(ErrorCode::ParseError,
                           "Damaged CMX 3600 EDL event line: " + std::string(l));
            }
            recognizedAnyEdlConstruct = true;
            if (events.size() >= kMaxInterchangeClips * 2U) {
                return Err(ErrorCode::OutOfRange, "EDL file has too many edit events.");
            }

            const std::string evNum(toks[0]);
            const std::string reel(toks[1]);
            const std::string chan = toLowerAscii(toks[2]);
            const std::string trans = toLowerAscii(toks[3]);

            const bool hasV = (chan.find('v') != std::string::npos || chan == "b");
            const bool hasA = (chan.find('a') != std::string::npos || chan == "b");

            bool isDissolve = false;
            std::int64_t dissFrames = 0;
            std::size_t tcStartIdx = 4;

            if (trans == "c") {
                tcStartIdx = 4;
            } else if (trans == "d") {
                isDissolve = true;
                if (toks.size() < 9) {
                    return Err(ErrorCode::ParseError,
                               "Damaged EDL dissolve line (missing duration): " + std::string(l));
                }
                const auto dfOpt = parseStrictInt64(toks[4]);
                if (!dfOpt.has_value() || *dfOpt < 0 || *dfOpt > 9999) {
                    return Err(ErrorCode::ParseError,
                               "Invalid EDL dissolve frame count on event " + evNum + ".");
                }
                dissFrames = *dfOpt;
                tcStartIdx = 5;
            } else if (!trans.empty() && (trans.front() == 'w' || trans.front() == 'k')) {
                addReportItem(pkg.report,
                              "EDL Transition",
                              "Unsupported EDL wipe/key '" + std::string(toks[3]) +
                                  "' on event " + evNum + " was imported as a cut.");
                tcStartIdx = (toks.size() >= 9) ? 5 : 4;
            } else {
                return Err(ErrorCode::ParseError,
                           "Unknown EDL transition code '" + std::string(toks[3]) + "'.");
            }

            if (toks.size() < tcStartIdx + 4) {
                return Err(ErrorCode::ParseError,
                           "Missing timecode columns on EDL event " + evNum + ".");
            }

            std::array<std::int64_t, 4> frames{};
            for (std::size_t k = 0; k < 4; ++k) {
                auto tcRes = parseSmpteTimecodeString(toks[tcStartIdx + k], currentDropFrame);
                if (!tcRes.hasValue()) {
                    return Err(tcRes.error().code, tcRes.error().message);
                }
                auto fRes = smpteTimecodeToFrameIndex(*tcRes, seqRate);
                if (!fRes.hasValue()) {
                    return Err(fRes.error().code, fRes.error().message);
                }
                frames[k] = *fRes;
            }

            // Skip zero-length outgoing `C` placeholder lines (they precede a `D nnn` line with same event number)
            if (!isDissolve && frames[2] == frames[3]) {
                continue;
            }
            if (frames[3] < frames[2] || frames[3] > kMaxTimelineFrames) {
                return Err(ErrorCode::InvalidArgument,
                           "Invalid record in/out timecode range on EDL event " + evNum + ".");
            }
            // Skip `BL` (black filler gap) events cleanly
            if (iequalsAscii(reel, "BL") || iequalsAscii(reel, "BLK")) {
                continue;
            }

            PendingEdlEvent ev;
            ev.eventNum = evNum;
            ev.reel = reel;
            ev.hasVideo = hasV;
            ev.hasAudio = hasA;
            ev.isDissolve = isDissolve;
            ev.dissolveFrames = dissFrames;
            ev.srcIn = frames[0];
            ev.srcOut = frames[1];
            ev.recIn = frames[2];
            ev.recOut = frames[3];
            events.push_back(std::move(ev));
            continue;
        }

        if (!recognizedAnyEdlConstruct) {
            return Err(ErrorCode::ParseError,
                       "Not a valid CMX 3600 EDL file (unrecognized line: '" +
                           std::string(l.substr(0, 48)) + "').");
        }
    }

    if (!recognizedAnyEdlConstruct) {
        return Err(ErrorCode::ParseError, "The EDL file is empty or invalid.");
    }

    // Build assets and clips from parsed EDL events
    std::unordered_map<std::string, AssetId> assetByKey;
    std::unordered_map<AssetId, std::size_t> assetIndexById;
    int nextAssetId = 1;
    int nextClipId = 1;
    int nextLinkId = 1;
    int nextTransId = 1;

    ClipId prevVideoClipId;
    std::int64_t prevVideoEndFrame = -1;

    for (const PendingEdlEvent& ev : events) {
        const std::string clipName =
            (ev.isDissolve && !ev.toClipName.empty()) ? ev.toClipName
            : (!ev.fromClipName.empty() ? ev.fromClipName : ev.reel);

        fs::path mediaPath;
        if (!ev.sourceFileText.empty()) {
            if (auto pr = fileUrlOrPathToPath(ev.sourceFileText, options.baseDirectory);
                pr.hasValue()) {
                mediaPath = std::move(pr.value());
            }
        } else if (!clipName.empty() && clipName.find('.') != std::string::npos &&
                   !options.baseDirectory.empty()) {
            mediaPath = (options.baseDirectory / utf8ToPath(clipName)).lexically_normal();
            mediaPath.make_preferred();
        }

        const std::string dedupKey =
            !mediaPath.empty() ? ("path:" + pathToGenericUtf8(mediaPath))
                               : ("name:" + clipName + "|" + ev.reel);

        AssetId aid;
        if (const auto it = assetByKey.find(dedupKey); it != assetByKey.end()) {
            aid = it->second;
            MediaAsset& a = pkg.assets[assetIndexById.at(aid)];
            if (ev.hasVideo && !a.video.has_value()) {
                a.video = VideoStreamInfo{seq.width, seq.height, seqRate};
            }
            if (ev.hasAudio && !a.audio.has_value()) {
                a.audio = AudioStreamInfo{seq.sampleRate, 2, {}};
            }
            a.kind = (a.video.has_value() && a.audio.has_value()) ? MediaKind::VideoAudio
                     : (a.video.has_value() ? MediaKind::Video : MediaKind::Audio);
        } else {
            aid = AssetId{"asset_edl_" + std::to_string(nextAssetId++)};
            MediaAsset a;
            a.id = aid;
            a.name = clipName;
            a.filePath = mediaPath;
            a.duration = RationalTime{std::max<std::int64_t>(ev.srcOut, 30), seqRate};
            if (ev.hasVideo) a.video = VideoStreamInfo{seq.width, seq.height, seqRate};
            if (ev.hasAudio) a.audio = AudioStreamInfo{seq.sampleRate, 2, {}};
            a.kind = (ev.hasVideo && ev.hasAudio) ? MediaKind::VideoAudio
                     : (ev.hasVideo ? MediaKind::Video : MediaKind::Audio);
            assetByKey.emplace(dedupKey, aid);
            assetIndexById.emplace(aid, pkg.assets.size());
            pkg.assets.push_back(std::move(a));
        }

        MediaAsset& targetAsset = pkg.assets[assetIndexById.at(aid)];
        const RationalTime reqEnd{std::max(ev.srcIn, ev.srcOut) + 1, seqRate};
        if (targetAsset.duration < reqEnd) {
            targetAsset.duration = reqEnd;
        }

        std::optional<LinkGroupId> linkGroup;
        if (ev.hasVideo && ev.hasAudio) {
            linkGroup = LinkGroupId{"lg_edl_" + std::to_string(nextLinkId++)};
        }

        auto makeClip = [&](const char* prefix) -> Clip {
            Clip c;
            c.id = ClipId{std::string(prefix) + std::to_string(nextClipId++)};
            c.name = clipName;
            c.source = MediaClipSource{aid};
            c.timelineStart = RationalTime{ev.recIn, seqRate};
            c.duration = RationalTime{std::max<std::int64_t>(1, ev.recOut - ev.recIn), seqRate};
            c.sourceIn = RationalTime{std::max<std::int64_t>(0, ev.srcIn), seqRate};
            c.linkGroupId = linkGroup;
            c.timeRemap.mode = TimeRemapMode::Constant;
            c.timeRemap.rate = ev.speedMultiplier;
            c.timeRemap.reverse = ev.reverse;
            if (std::abs(ev.speedMultiplier - 1.0) > 1e-4 || ev.reverse) {
                const auto spanF = static_cast<std::int64_t>(std::max(
                    1.0,
                    std::round(static_cast<double>(ev.recOut - ev.recIn) * ev.speedMultiplier)));
                c.timeRemap.constantSourceSpan = RationalTime{spanF, seqRate};
            }
            return c;
        };

        if (ev.hasVideo) {
            Clip vc = makeClip("clip_edl_v_");
            const ClipId currVidId = vc.id;
            vTrack.clips.push_back(std::move(vc));

            if (ev.isDissolve && ev.dissolveFrames > 0 && !prevVideoClipId.empty() &&
                prevVideoEndFrame == ev.recIn) {
                Transition tr;
                tr.id = TransitionId{"tr_edl_" + std::to_string(nextTransId++)};
                tr.fromClipId = prevVideoClipId;
                tr.toClipId = currVidId;
                tr.alignment = CutAlignment::Out; // CMX 3600 `D nnn` starts at `recIn`!
                tr.duration = RationalTime{ev.dissolveFrames, seqRate};
                tr.shaderId = "cutpro.transition.cross_dissolve";
                vTrack.transitions.push_back(std::move(tr));
            }
            prevVideoClipId = currVidId;
            prevVideoEndFrame = ev.recOut;
        }
        if (ev.hasAudio) {
            aTrack.clips.push_back(makeClip("clip_edl_a_"));
        }
    }

    auto sortAndTrimOverlaps = [](Track& track) {
        std::sort(track.clips.begin(), track.clips.end(), [](const Clip& a, const Clip& b) {
            return a.timelineStart < b.timelineStart;
        });
        for (std::size_t i = 1; i < track.clips.size();) {
            const RationalTime prevEnd = track.clips[i - 1].timelineRange().end();
            if (track.clips[i].timelineStart < prevEnd) {
                const RationalTime currEnd = track.clips[i].timelineRange().end();
                if (currEnd <= prevEnd) {
                    track.clips.erase(track.clips.begin() + static_cast<std::ptrdiff_t>(i));
                    continue;
                }
                const RationalTime delta = prevEnd - track.clips[i].timelineStart;
                track.clips[i].timelineStart = prevEnd;
                track.clips[i].duration = currEnd - prevEnd;
                track.clips[i].sourceIn = track.clips[i].sourceIn + delta;
            }
            ++i;
        }
    };
    sortAndTrimOverlaps(vTrack);
    sortAndTrimOverlaps(aTrack);

    std::sort(seq.markers.begin(), seq.markers.end(),
              [](const TimelineMarker& a, const TimelineMarker& b) { return a.time < b.time; });
    seq.markers.erase(
        std::unique(seq.markers.begin(),
                    seq.markers.end(),
                    [](const TimelineMarker& a, const TimelineMarker& b) { return a.time == b.time; }),
        seq.markers.end());

    seq.tracks.push_back(std::move(vTrack));
    seq.tracks.push_back(std::move(aTrack));
    pkg.sequence = std::move(seq);
    return pkg;
}

// ===============================================================================================
// File-Based Load & Save Helpers
// ===============================================================================================

Result<TimelineImportPackage> loadTimelineInterchangeFile(
    const fs::path& filePath,
    const TimelineImportOptions& options) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Choose a timeline file to import.");
    }
    std::error_code ec;
    if (!fs::exists(filePath, ec) || !fs::is_regular_file(filePath, ec)) {
        return Err(ErrorCode::NotFound, "The chosen timeline file was not found.");
    }

    const std::string extLower = toLowerAscii(pathToUtf8(filePath.extension()));
    const bool looksEdl = (extLower == ".edl");
    const std::size_t maxBytes = looksEdl ? kMaxEdlFileBytes : kMaxXmlFileBytes;

    const auto fileBytes = fs::file_size(filePath, ec);
    if (ec) {
        return Err(ErrorCode::IoError, "Could not read the timeline file size.");
    }
    if (fileBytes > maxBytes) {
        return Err(ErrorCode::OutOfRange,
                   "The timeline file is too large (maximum " +
                       std::to_string(maxBytes / (1024ULL * 1024ULL)) + " MB).");
    }

    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        return Err(ErrorCode::IoError, "Could not open the timeline file.");
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (raw.size() > maxBytes) {
        return Err(ErrorCode::OutOfRange, "The timeline file exceeds the maximum allowed size.");
    }

    TimelineImportOptions resolvedOpts = options;
    if (resolvedOpts.baseDirectory.empty()) {
        resolvedOpts.baseDirectory = filePath.parent_path();
    }

    if (looksEdl) {
        return importSequenceFromCmx3600Edl(raw, resolvedOpts);
    }
    if (extLower == ".xml" || trimView(raw).starts_with("<")) {
        return importSequenceFromFcp7Xml(raw, resolvedOpts);
    }
    // Auto-detect XML vs EDL when extension is unusual
    const std::string_view trimmed = trimView(raw);
    if (!trimmed.empty() && trimmed.front() == '<') {
        return importSequenceFromFcp7Xml(raw, resolvedOpts);
    }
    return importSequenceFromCmx3600Edl(raw, resolvedOpts);
}

std::vector<fs::path> resolveEdlOutputPaths(
    const fs::path& primaryPath,
    const std::vector<ExportedEdlFile>& edlFiles) {
    std::vector<fs::path> out;
    if (primaryPath.empty() || edlFiles.empty()) {
        return out;
    }
    out.push_back(primaryPath);
    if (edlFiles.size() == 1U) {
        return out;
    }
    const fs::path dir = primaryPath.parent_path();
    const std::string stem = pathToUtf8(primaryPath.stem());
    std::string ext = pathToUtf8(primaryPath.extension());
    if (ext.empty()) ext = ".edl";

    for (std::size_t i = 1; i < edlFiles.size(); ++i) {
        std::string safeTrack;
        for (const char c : edlFiles[i].trackName) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
                safeTrack.push_back(c);
            }
        }
        if (safeTrack.empty()) {
            safeTrack = "V" + std::to_string(i + 1);
        }
        out.push_back(dir / utf8ToPath(stem + "_" + safeTrack + ext));
    }
    return out;
}

Result<std::vector<fs::path>> saveTimelineInterchangeFiles(
    const TimelineExportPackage& package,
    const fs::path& primaryOutputPath,
    bool allowOverwrite) {
    if (primaryOutputPath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Choose where to save the timeline file.");
    }

    if (package.format == TimelineInterchangeFormat::Fcp7Xml) {
        auto wr = writeStringToFileAtomically(package.xmlContent, primaryOutputPath, allowOverwrite);
        if (!wr.hasValue()) return Err(wr.error().code, wr.error().message);
        return std::vector<fs::path>{primaryOutputPath};
    }

    const std::vector<fs::path> targets = resolveEdlOutputPaths(primaryOutputPath, package.edlFiles);
    if (targets.empty()) {
        return Err(ErrorCode::InvalidState, "No EDL content to write.");
    }
    if (!allowOverwrite) {
        std::error_code ec;
        for (const fs::path& t : targets) {
            if (fs::exists(t, ec)) {
                return Err(ErrorCode::AlreadyExists,
                           "File already exists: " + pathToUtf8(t.filename()));
            }
        }
    }
    for (std::size_t i = 0; i < targets.size(); ++i) {
        auto wr = writeStringToFileAtomically(package.edlFiles[i].content, targets[i], allowOverwrite);
        if (!wr.hasValue()) return Err(wr.error().code, wr.error().message);
    }
    return targets;
}

} // namespace cutpro::core
