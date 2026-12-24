#include <cutpro/ai/translation/text_translator.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>

namespace cutpro::ai {

namespace {

constexpr std::string_view kWordStart = "\xE2\x96\x81"; // U+2581

// Reads the protobuf wire format; every getter fails softly at the end of the data.
class ProtoReader {
public:
    explicit ProtoReader(std::string_view data) : data_(data) {}

    struct Field {
        std::uint64_t number = 0;
        std::uint64_t value = 0; // Varints and fixed32 bits
        std::string_view bytes;
    };

    [[nodiscard]] std::optional<Field> next() {
        std::uint64_t tag = 0;
        if (pos_ >= data_.size() || !varint(tag)) {
            return std::nullopt;
        }
        Field f;
        f.number = tag >> 3;
        std::uint64_t size = 0;
        switch (tag & 7U) {
            case 0:
                if (!varint(f.value)) return bad();
                break;
            case 1: size = 8; break;
            case 2:
                if (!varint(size)) return bad();
                break;
            case 5: size = 4; break;
            default: return bad();
        }
        if (size > data_.size() - pos_) {
            return bad();
        }
        f.bytes = data_.substr(pos_, static_cast<std::size_t>(size));
        pos_ += static_cast<std::size_t>(size);
        if ((tag & 7U) == 5U) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, f.bytes.data(), 4);
            f.value = bits;
        }
        return f;
    }
    [[nodiscard]] bool broken() const noexcept { return broken_; }

private:
    [[nodiscard]] std::optional<Field> bad() {
        broken_ = true;
        return std::nullopt;
    }
    [[nodiscard]] bool varint(std::uint64_t& out) {
        out = 0;
        for (int shift = 0; shift < 64 && pos_ < data_.size(); shift += 7) {
            const auto b = static_cast<std::uint8_t>(data_[pos_++]);
            out |= static_cast<std::uint64_t>(b & 0x7FU) << shift;
            if ((b & 0x80U) == 0) {
                return true;
            }
        }
        broken_ = true;
        return false;
    }

    std::string_view data_;
    std::size_t pos_ = 0;
    bool broken_ = false;
};

[[nodiscard]] std::size_t codepointLength(char lead) noexcept {
    const auto b = static_cast<unsigned char>(lead);
    return b < 0xC0 ? 1 : (b < 0xE0 ? 2 : (b < 0xF0 ? 3 : 4));
}

// The part of the usual text clean-up that shows in subtitles: typographic punctuation becomes plain,
// and any run of spaces a single one.
[[nodiscard]] std::string normalized(std::string_view text) {
    static constexpr std::pair<std::string_view, std::string_view> kPlain[] = {
        {"\xE2\x80\x98", "'"}, {"\xE2\x80\x99", "'"}, {"\xE2\x80\x9C", "\""}, {"\xE2\x80\x9D", "\""},
        {"\xE2\x80\xA6", "..."}, {"\xE2\x80\x93", "-"}, {"\xE2\x80\x94", "-"}, {"\xC2\xA0", " "},
        {"\xE3\x80\x80", " "}, {"\xE2\x80\x8B", ""}, {"\xEF\xBB\xBF", ""}};
    std::string plain;
    for (std::size_t i = 0; i < text.size();) {
        const std::string_view rest = text.substr(i);
        const auto* hit = std::find_if(std::begin(kPlain), std::end(kPlain), [&](const auto& p) {
            return rest.starts_with(p.first);
        });
        if (hit != std::end(kPlain)) {
            plain += hit->second;
            i += hit->first.size();
        } else {
            plain.push_back(text[i++]);
        }
    }
    std::string out;
    bool space = true; // The text starts like a new word
    for (const char c : plain) {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = true;
            continue;
        }
        if (space) {
            out += kWordStart;
            space = false;
        }
        out.push_back(c);
    }
    return out;
}

} // namespace

core::Result<SentencePieceModel> SentencePieceModel::load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return core::Err(core::ErrorCode::NotFound, "Could not open the tokenizer of the translation model");
    }
    const std::string data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    SentencePieceModel out;
    float lowest = std::numeric_limits<float>::max();
    ProtoReader model(data);
    while (const auto field = model.next()) {
        if (field->number == 1) { // SentencePiece { piece = 1; score = 2; type = 3 }
            std::string piece;
            float score = 0.0f;
            std::uint64_t type = 1;
            ProtoReader entry(field->bytes);
            while (const auto part = entry.next()) {
                if (part->number == 1) piece = std::string(part->bytes);
                if (part->number == 2) {
                    const auto bits = static_cast<std::uint32_t>(part->value);
                    std::memcpy(&score, &bits, 4);
                }
                if (part->number == 3) type = part->value;
            }
            if (!piece.empty() && (type == 1 || type == 4)) { // Normal and user-defined pieces
                lowest = std::min(lowest, score);
                out.longestPiece_ = std::max(out.longestPiece_, piece.size());
                out.scores_.emplace(std::move(piece), score);
            }
        } else if (field->number == 2) { // TrainerSpec { model_type = 3 }
            ProtoReader trainer(field->bytes);
            while (const auto part = trainer.next()) {
                if (part->number == 3 && part->value != 1) {
                    return core::Err(core::ErrorCode::InvalidArgument,
                                     "This translation model uses a tokenizer type that is not supported");
                }
            }
        }
    }
    if (model.broken() || out.scores_.empty()) {
        return core::Err(core::ErrorCode::ParseError, "The tokenizer of the translation model is damaged");
    }
    out.unknownScore_ = lowest - 10.0f;
    return out;
}

std::vector<std::string> SentencePieceModel::encode(std::string_view utf8Text) const {
    const std::string text = normalized(utf8Text);
    constexpr float kNever = -std::numeric_limits<float>::infinity();
    std::vector<float> best(text.size() + 1, kNever);
    std::vector<std::size_t> from(text.size() + 1, 0);
    best[0] = 0.0f;
    std::string piece;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (best[i] == kNever) {
            continue; // Inside a character
        }
        const std::size_t one = std::min(codepointLength(text[i]), text.size() - i);
        bool single = false;
        for (std::size_t n = one; n <= std::min(longestPiece_, text.size() - i);) {
            piece.assign(text, i, n);
            if (const auto it = scores_.find(piece); it != scores_.end()) {
                single = single || n == one;
                if (best[i] + it->second > best[i + n]) {
                    best[i + n] = best[i] + it->second;
                    from[i + n] = i;
                }
            }
            if (i + n >= text.size()) {
                break;
            }
            n += codepointLength(text[i + n]);
        }
        if (!single && best[i] + unknownScore_ > best[i + one]) {
            best[i + one] = best[i] + unknownScore_;
            from[i + one] = i;
        }
    }
    std::vector<std::string> out;
    for (std::size_t end = text.size(); end > 0; end = from[end]) {
        out.push_back(text.substr(from[end], end - from[end]));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::string SentencePieceModel::decode(const std::vector<std::string>& pieces) {
    std::string joined;
    for (const std::string& piece : pieces) joined += piece;
    std::string out;
    for (std::size_t i = 0; i < joined.size();) {
        if (std::string_view(joined).substr(i).starts_with(kWordStart)) {
            if (!out.empty()) out.push_back(' ');
            i += kWordStart.size();
        } else {
            out.push_back(joined[i++]);
        }
    }
    return out;
}

} // namespace cutpro::ai
