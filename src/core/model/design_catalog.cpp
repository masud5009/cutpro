#include <cutpro/core/model/design_catalog.h>

#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/model/text_preset.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <unordered_set>

namespace cutpro::core {

namespace {

using E = DesignElement;

constexpr const char* kPhotoPrefix = "_photo_";
constexpr const char* kTextPrefix = "_text_";
constexpr const char* kShapePrefix = "_shape_";
const RationalTime kDesignDuration{150, kRate30};

[[nodiscard]] E photo(RectF box, DesignShape shape = DesignShape::Rectangle, float corner = 0.0f) {
    E e;
    e.type = DesignElementType::Photo;
    e.box = box;
    e.shape = shape;
    e.corner = corner;
    return e;
}

[[nodiscard]] E shape(DesignShape s, RectF box, DesignColor color, float opacity = 1.0f, float corner = 0.0f) {
    E e;
    e.box = box;
    e.shape = s;
    e.color = color;
    e.opacity = opacity;
    e.corner = corner;
    return e;
}

[[nodiscard]] E bar(RectF box, DesignColor color, float opacity = 1.0f) {
    return shape(DesignShape::Rectangle, box, color, opacity);
}

[[nodiscard]] E text(std::string sample,
                     RectF box,
                     DesignColor color,
                     TextAlignment align = TextAlignment::Center,
                     int maxLines = 1) {
    E e;
    e.type = DesignElementType::Text;
    e.sample = std::move(sample);
    e.box = box;
    e.color = color;
    e.align = align;
    e.maxLines = maxLines;
    return e;
}

[[nodiscard]] E font(E e, std::string family, bool bold = true, float letterSpacing = 0.0f) {
    e.font = std::move(family);
    e.bold = bold;
    e.letterSpacing = letterSpacing;
    return e;
}

[[nodiscard]] E turned(E e, float degrees) {
    e.rotation = degrees;
    return e;
}

[[nodiscard]] E blended(E e, BlendMode mode, float opacity) {
    e.blend = mode;
    e.opacity = opacity;
    return e;
}

// Outlined capitals over a picture
[[nodiscard]] E memeLine(std::string sample, RectF box) {
    E e = font(text(std::move(sample), box, DesignColor::White, TextAlignment::Center, 2), "Impact", false);
    e.upperCase = true;
    e.stroke = 7.0f;
    return e;
}

[[nodiscard]] E grid(int column, int row, int columns, int rows, int width = 1, int height = 1) {
    const auto c = static_cast<float>(columns);
    const auto r = static_cast<float>(rows);
    return photo(RectF{static_cast<float>(column) / c, static_cast<float>(row) / r,
                       static_cast<float>(width) / c, static_cast<float>(height) / r});
}

[[nodiscard]] std::vector<DesignTemplate> makeTemplates() {
    using C = DesignColor;
    using S = DesignShape;
    constexpr TextAlignment kLeft = TextAlignment::Left;
    constexpr RectF kFull{0.0f, 0.0f, 1.0f, 1.0f};
    std::vector<DesignTemplate> out;
    const auto add = [&out](std::string id, std::string name, DesignKind kind, std::uint32_t w, std::uint32_t h,
                            std::string palette, std::vector<E> elements) {
        out.push_back(DesignTemplate{std::move(id), std::move(name), kind, w, h, std::move(palette), std::move(elements)});
    };

    constexpr DesignKind kCollage = DesignKind::Collage;
    add("collage_2_side", "2 side by side", kCollage, 1080, 1080, "clean", {grid(0, 0, 2, 1), grid(1, 0, 2, 1)});
    add("collage_2_stack", "2 stacked", kCollage, 1080, 1080, "clean", {grid(0, 0, 1, 2), grid(0, 1, 1, 2)});
    add("collage_3_left", "1 large, 2 small", kCollage, 1080, 1080, "clean",
        {grid(0, 0, 5, 2, 3, 2), grid(3, 0, 5, 2, 2), grid(3, 1, 5, 2, 2)});
    add("collage_3_columns", "3 columns", kCollage, 1920, 1080, "clean",
        {grid(0, 0, 3, 1), grid(1, 0, 3, 1), grid(2, 0, 3, 1)});
    add("collage_3_rows", "3 rows", kCollage, 1080, 1920, "clean", {grid(0, 0, 1, 3), grid(0, 1, 1, 3), grid(0, 2, 1, 3)});
    add("collage_4_grid", "4 in a grid", kCollage, 1080, 1080, "clean",
        {grid(0, 0, 2, 2), grid(1, 0, 2, 2), grid(0, 1, 2, 2), grid(1, 1, 2, 2)});
    add("collage_4_top", "1 wide, 3 below", kCollage, 1080, 1350, "clean",
        {grid(0, 0, 3, 5, 3, 3), grid(0, 3, 3, 5, 1, 2), grid(1, 3, 3, 5, 1, 2), grid(2, 3, 3, 5, 1, 2)});
    add("collage_5", "2 above, 3 below", kCollage, 1080, 1080, "clean",
        {grid(0, 0, 6, 2, 3), grid(3, 0, 6, 2, 3), grid(0, 1, 6, 2, 2), grid(2, 1, 6, 2, 2), grid(4, 1, 6, 2, 2)});
    add("collage_6_grid", "6 in a grid", kCollage, 1080, 1350, "clean",
        {grid(0, 0, 2, 3), grid(1, 0, 2, 3), grid(0, 1, 2, 3), grid(1, 1, 2, 3), grid(0, 2, 2, 3), grid(1, 2, 2, 3)});
    {
        std::vector<E> nine;
        for (int i = 0; i < 9; ++i) {
            nine.push_back(grid(i % 3, i / 3, 3, 3));
        }
        add("collage_9_grid", "9 in a grid", kCollage, 1080, 1080, "clean", std::move(nine));
    }
    add("collage_shapes", "Heart and circles", kCollage, 1080, 1080, "berry",
        {photo({0.20f, 0.03f, 0.60f, 0.60f}, S::Heart), photo({0.05f, 0.60f, 0.36f, 0.36f}, S::Ellipse),
         photo({0.59f, 0.60f, 0.36f, 0.36f}, S::Ellipse)});

    constexpr DesignKind kCombine = DesignKind::Combine;
    add("combine_side", "Join side by side", kCombine, 1920, 1080, "clean", {grid(0, 0, 2, 1), grid(1, 0, 2, 1)});
    add("combine_stack", "Join top to bottom", kCombine, 1080, 1920, "clean", {grid(0, 0, 1, 2), grid(0, 1, 1, 2)});
    add("combine_inset", "Picture in picture", kCombine, 1920, 1080, "clean",
        {photo(kFull), shape(S::Rounded, {0.655f, 0.60f, 0.305f, 0.335f}, C::White, 1.0f, 0.035f),
         photo({0.66f, 0.609f, 0.295f, 0.317f}, S::Rounded, 0.027f)});
    add("combine_double", "Double exposure", kCombine, 1080, 1350, "clean",
        {photo(kFull), blended(photo(kFull), BlendMode::Screen, 0.85f)});

    constexpr DesignKind kPoster = DesignKind::Poster;
    add("poster_sale", "Sale", kPoster, 1080, 1350, "sunset",
        {photo({0.0f, 0.0f, 1.0f, 0.58f}), bar({0.0f, 0.58f, 1.0f, 0.42f}, C::Primary),
         shape(S::Ellipse, {0.66f, 0.45f, 0.29f, 0.232f}, C::Accent),
         font(text("Big Summer Sale", {0.06f, 0.62f, 0.66f, 0.18f}, C::OnPrimary, kLeft, 2), "Segoe UI Black"),
         text("This weekend only, in every store", {0.06f, 0.83f, 0.80f, 0.045f}, C::OnPrimary, kLeft),
         turned(font(text("-50%", {0.69f, 0.52f, 0.23f, 0.09f}, C::Background), "Segoe UI Black"), -8.0f)});
    add("poster_event", "Event", kPoster, 1080, 1350, "night",
        {blended(photo(kFull), BlendMode::Normal, 0.55f), bar({0.08f, 0.115f, 0.16f, 0.008f}, C::Accent),
         font(text("Live Music Night", {0.08f, 0.15f, 0.84f, 0.30f}, C::White, kLeft, 3), "Segoe UI Black"),
         text("Friday 8 pm", {0.08f, 0.78f, 0.60f, 0.06f}, C::Accent, kLeft),
         text("Riverside Hall, doors open at 7", {0.08f, 0.86f, 0.84f, 0.04f}, C::White, kLeft)});
    add("poster_movie", "Movie", kPoster, 1080, 1620, "night",
        {photo(kFull), bar({0.0f, 0.70f, 1.0f, 0.30f}, C::Black, 0.72f),
         font(text("THE LONG ROAD", {0.08f, 0.735f, 0.84f, 0.11f}, C::White, TextAlignment::Center, 2), "Georgia", true, 6.0f),
         font(text("Every journey has a price", {0.12f, 0.865f, 0.76f, 0.03f}, C::Accent), "Georgia", false, 2.0f),
         font(text("IN CINEMAS THIS WINTER", {0.12f, 0.925f, 0.76f, 0.022f}, C::White), "Segoe UI", false, 6.0f)});
    add("poster_minimal", "Minimal", kPoster, 1080, 1350, "clean",
        {photo({0.10f, 0.08f, 0.80f, 0.60f}), font(text("Less is more", {0.10f, 0.73f, 0.80f, 0.10f}, C::Ink, kLeft), "Georgia", false),
         bar({0.10f, 0.855f, 0.10f, 0.005f}, C::Primary),
         font(text("Design exhibition, 4 to 20 May", {0.10f, 0.88f, 0.80f, 0.035f}, C::Ink, kLeft), "Segoe UI", false)});
    add("poster_quote", "Quote", kPoster, 1080, 1080, "berry",
        {shape(S::Rounded, {0.07f, 0.07f, 0.86f, 0.86f}, C::Primary, 1.0f, 0.05f),
         font(text("Start before you feel ready", {0.15f, 0.22f, 0.70f, 0.42f}, C::OnPrimary, TextAlignment::Center, 4), "Georgia"),
         bar({0.44f, 0.70f, 0.12f, 0.006f}, C::Accent), text("Your name", {0.25f, 0.75f, 0.50f, 0.05f}, C::OnPrimary)});

    constexpr DesignKind kThumb = DesignKind::Thumbnail;
    const auto headline = [](std::string sample, RectF box, DesignColor color, int lines) {
        E e = font(text(std::move(sample), box, color, TextAlignment::Left, lines), "Segoe UI Black");
        e.upperCase = true;
        e.stroke = 6.0f;
        return e;
    };
    add("thumb_bold", "Bold headline", kThumb, 1280, 720, "sunset",
        {photo({0.42f, 0.0f, 0.58f, 1.0f}), bar({0.41f, 0.0f, 0.012f, 1.0f}, C::Accent),
         headline("I tried this for 30 days", {0.03f, 0.10f, 0.38f, 0.62f}, C::White, 4),
         shape(S::Rounded, {0.03f, 0.79f, 0.30f, 0.13f}, C::Accent, 1.0f, 0.03f),
         text("The result", {0.045f, 0.805f, 0.27f, 0.10f}, C::Background)});
    add("thumb_versus", "Versus", kThumb, 1280, 720, "night",
        {photo({0.0f, 0.0f, 0.5f, 1.0f}), photo({0.5f, 0.0f, 0.5f, 1.0f}), bar({0.495f, 0.0f, 0.01f, 1.0f}, C::White),
         shape(S::Ellipse, {0.41f, 0.34f, 0.18f, 0.32f}, C::Accent),
         font(text("VS", {0.435f, 0.40f, 0.13f, 0.20f}, C::Black), "Segoe UI Black"),
         headline("Old", {0.03f, 0.78f, 0.40f, 0.17f}, C::White, 1), headline("New", {0.60f, 0.78f, 0.37f, 0.17f}, C::White, 1)});
    add("thumb_tutorial", "Tutorial", kThumb, 1280, 720, "ocean",
        {shape(S::Rounded, {0.52f, 0.10f, 0.45f, 0.80f}, C::White, 1.0f, 0.05f),
         photo({0.53f, 0.118f, 0.43f, 0.764f}, S::Rounded, 0.04f),
         font(text("How to edit faster", {0.04f, 0.14f, 0.45f, 0.48f}, C::Ink, kLeft, 3), "Segoe UI Black"),
         shape(S::Rounded, {0.04f, 0.72f, 0.28f, 0.14f}, C::Accent, 1.0f, 0.07f),
         text("Step by step", {0.06f, 0.745f, 0.24f, 0.09f}, C::Black)});
    add("thumb_reaction", "Reaction", kThumb, 1280, 720, "sunset",
        {photo(kFull), shape(S::Ellipse, {0.665f, 0.375f, 0.33f, 0.587f}, C::Accent),
         photo({0.675f, 0.393f, 0.31f, 0.551f}, S::Ellipse), headline("You won't believe it", {0.03f, 0.05f, 0.62f, 0.36f}, C::White, 2)});

    constexpr DesignKind kMeme = DesignKind::Meme;
    add("meme_classic", "Top and bottom text", kMeme, 1080, 1080, "night",
        {photo(kFull), memeLine("When the code works", {0.04f, 0.03f, 0.92f, 0.20f}),
         memeLine("And you don't know why", {0.04f, 0.77f, 0.92f, 0.20f})});
    add("meme_caption", "Caption above", kMeme, 1080, 1080, "clean",
        {photo({0.0f, 0.22f, 1.0f, 0.78f}),
         font(text("Me explaining one more small change", {0.04f, 0.03f, 0.92f, 0.16f}, C::Black, kLeft, 2), "Segoe UI", false)});
    add("meme_choices", "No and yes", kMeme, 1080, 1080, "clean",
        {photo({0.0f, 0.0f, 0.5f, 0.495f}), photo({0.0f, 0.505f, 0.5f, 0.495f}), bar({0.0f, 0.495f, 1.0f, 0.01f}, C::Black),
         text("Reading the manual", {0.53f, 0.08f, 0.44f, 0.34f}, C::Black, TextAlignment::Center, 3),
         text("Pressing every button", {0.53f, 0.58f, 0.44f, 0.34f}, C::Black, TextAlignment::Center, 3)});
    add("meme_two_panel", "Two panels", kMeme, 1080, 1350, "night",
        {photo({0.0f, 0.0f, 1.0f, 0.497f}), photo({0.0f, 0.503f, 1.0f, 0.497f}), memeLine("Expectation", {0.04f, 0.38f, 0.92f, 0.10f}),
         memeLine("Reality", {0.04f, 0.88f, 0.92f, 0.10f})});

    constexpr DesignKind kLogo = DesignKind::Logo;
    add("logo_monogram", "Monogram", kLogo, 1080, 1080, "ocean",
        {shape(S::Rounded, {0.27f, 0.12f, 0.46f, 0.46f}, C::Primary, 1.0f, 0.10f),
         font(text("CP", {0.33f, 0.22f, 0.34f, 0.26f}, C::OnPrimary), "Segoe UI Black"),
         font(text("Company", {0.12f, 0.64f, 0.76f, 0.15f}, C::Ink), "Segoe UI Semibold"),
         font(text("SLOGAN GOES HERE", {0.20f, 0.82f, 0.60f, 0.045f}, C::Primary), "Segoe UI", false, 8.0f)});
    add("logo_badge", "Round badge", kLogo, 1080, 1080, "sunset",
        {shape(S::Ellipse, {0.08f, 0.08f, 0.84f, 0.84f}, C::Primary), shape(S::Ellipse, {0.105f, 0.105f, 0.79f, 0.79f}, C::OnPrimary),
         shape(S::Ellipse, {0.125f, 0.125f, 0.75f, 0.75f}, C::Primary), shape(S::Star, {0.42f, 0.18f, 0.16f, 0.16f}, C::Accent),
         font(text("ROASTERS", {0.18f, 0.38f, 0.64f, 0.18f}, C::OnPrimary), "Segoe UI Black"), bar({0.30f, 0.60f, 0.40f, 0.006f}, C::OnPrimary),
         font(text("SINCE 2015", {0.30f, 0.65f, 0.40f, 0.06f}, C::OnPrimary), "Segoe UI", false, 8.0f)});
    add("logo_shield", "Shield", kLogo, 1080, 1080, "night",
        {shape(S::Shield, {0.26f, 0.08f, 0.48f, 0.56f}, C::Primary), shape(S::Shield, {0.285f, 0.105f, 0.43f, 0.505f}, C::Background),
         shape(S::Star, {0.39f, 0.22f, 0.22f, 0.22f}, C::Accent),
         font(text("FALCONS", {0.12f, 0.70f, 0.76f, 0.15f}, C::Ink), "Segoe UI Black"),
         font(text("CITY LEAGUE", {0.25f, 0.88f, 0.50f, 0.045f}, C::Accent), "Segoe UI", false, 10.0f)});
    add("logo_wordmark", "Mark and name", kLogo, 1600, 600, "forest",
        {shape(S::Drop, {0.06f, 0.18f, 0.21f, 0.64f}, C::Primary), shape(S::Ellipse, {0.115f, 0.48f, 0.10f, 0.267f}, C::Accent),
         font(text("greenleaf", {0.31f, 0.24f, 0.65f, 0.36f}, C::Ink, kLeft), "Segoe UI Semibold"),
         font(text("natural products", {0.315f, 0.64f, 0.60f, 0.12f}, C::Primary, kLeft), "Segoe UI", false, 4.0f)});
    add("logo_hexagon", "Hexagon", kLogo, 1080, 1080, "berry",
        {shape(S::Hexagon, {0.29f, 0.10f, 0.42f, 0.4850f}, C::Primary), shape(S::Triangle, {0.41f, 0.235f, 0.18f, 0.17f}, C::OnPrimary),
         font(text("Summit", {0.15f, 0.64f, 0.70f, 0.16f}, C::Ink), "Georgia"),
         font(text("STUDIO", {0.30f, 0.83f, 0.40f, 0.05f}, C::Primary), "Segoe UI", false, 14.0f)});
    return out;
}

[[nodiscard]] constexpr ColorRGBA hex(std::uint32_t rgb) noexcept {
    return ColorRGBA{static_cast<float>((rgb >> 16U) & 0xFFU) / 255.0f, static_cast<float>((rgb >> 8U) & 0xFFU) / 255.0f,
                     static_cast<float>(rgb & 0xFFU) / 255.0f, 1.0f};
}

[[nodiscard]] std::string numbered(const SequenceId& id, const char* part, std::size_t n) {
    return id.value() + part + std::to_string(n);
}

// Number of a clip that the design made; 0 when it is not one of `part`.
[[nodiscard]] std::size_t designNumber(const Sequence& design, const ClipId& clip, const char* part) {
    const std::string prefix = design.id.value() + part;
    const std::string& id = clip.value();
    std::size_t n = 0;
    if (id.starts_with(prefix)) {
        const auto [end, ec] = std::from_chars(id.data() + prefix.size(), id.data() + id.size(), n);
        return ec == std::errc{} && end == id.data() + id.size() ? n : 0;
    }
    return 0;
}

[[nodiscard]] const Clip* findNumbered(const Sequence& design, const char* part, std::size_t n) {
    for (const Track& t : design.tracks) {
        for (const Clip& c : t.clips) {
            if (designNumber(design, c.id, part) == n) {
                return &c;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] std::size_t countNumbered(const Sequence& design, const char* part) {
    std::size_t last = 0;
    for (const Track& t : design.tracks) {
        for (const Clip& c : t.clips) {
            last = std::max(last, designNumber(design, c.id, part));
        }
    }
    return last;
}

[[nodiscard]] std::string onOneLine(const std::string& s) {
    std::string out;
    for (const std::string_view w : splitWords(s)) {
        out.append(out.empty() ? "" : " ").append(w);
    }
    return out;
}

// Breaks `words` into `lines` lines whose longest line is as short as possible.
[[nodiscard]] std::string balanced(const std::vector<std::string_view>& words, std::size_t lines) {
    std::size_t low = 0;
    std::size_t high = 0;
    for (const std::string_view w : words) {
        low = std::max(low, countCodepoints(w));
        high += countCodepoints(w) + 1;
    }
    const auto wrap = [&words](std::size_t width) {
        std::string out;
        std::size_t used = 0;
        std::size_t rows = 1;
        for (const std::string_view w : words) {
            const std::size_t n = countCodepoints(w);
            if (used > 0 && used + 1 + n > width) {
                out.push_back('\n');
                ++rows;
                used = 0;
            } else if (used > 0) {
                out.push_back(' ');
                ++used;
            }
            out.append(w);
            used += n;
        }
        return std::pair{std::move(out), rows};
    };
    while (low < high) {
        const std::size_t mid = (low + high) / 2;
        if (wrap(mid).second <= lines) {
            high = mid;
        } else {
            low = mid + 1;
        }
    }
    return wrap(high).first;
}

[[nodiscard]] Vec2 estimateText(const TextClipSource& s, std::uint32_t width, std::uint32_t height) {
    std::size_t longest = 0;
    std::size_t line = 0;
    std::size_t rows = 1;
    for (const char c : s.text) {
        if (c == '\n') {
            ++rows;
            line = 0;
        } else if ((static_cast<unsigned char>(c) & 0xC0U) != 0x80U) {
            longest = std::max(longest, ++line);
        }
    }
    const float size = s.style.fontSize * static_cast<float>(height) / 1080.0f;
    return Vec2{static_cast<float>(longest) * (0.58f * size + s.style.letterSpacing) / static_cast<float>(width),
                static_cast<float>(rows) * size * s.style.lineHeight / static_cast<float>(height)};
}

// Finds the line breaks and the size with which the text fills `box` best.
Vec2 fitText(TextClipSource& source, const RectF& box, int maxLines, std::uint32_t width, std::uint32_t height,
             const DesignTextMeasure& measure) {
    const std::string plain = source.text;
    const std::vector<std::string_view> words = splitWords(plain);
    TextClipSource best = source;
    Vec2 bestSize{};
    best.style.fontSize = 0.0f;
    const std::size_t lines = std::clamp<std::size_t>(words.size(), 1, static_cast<std::size_t>(std::max(1, maxLines)));
    for (std::size_t n = 1; n <= lines; ++n) {
        TextClipSource candidate = source;
        candidate.text = balanced(words, n);
        candidate.style.fontSize =
            std::clamp(box.height * 1080.0f / (static_cast<float>(n) * candidate.style.lineHeight), 6.0f, 600.0f);
        // Outlines and spacing do not scale with the text, so one correction is not always enough
        Vec2 size{};
        for (int pass = 0; pass < 4; ++pass) {
            size = measure ? measure(candidate, width, height) : estimateText(candidate, width, height);
            const float over = std::max(size.x / box.width, size.y / box.height);
            if (over <= 1.0f || candidate.style.fontSize <= 6.0f) {
                break;
            }
            candidate.style.fontSize = std::max(6.0f, candidate.style.fontSize * 0.995f / over);
        }
        if (candidate.style.fontSize > best.style.fontSize * 1.02f) {
            best = candidate;
            bestSize = size;
        }
    }
    source = std::move(best);
    return bestSize;
}

void place(Clip& clip, float centerX, float centerY) {
    clip.transform.position = AnimatableProperty<Vec2>{Vec2{centerX - 0.5f, centerY - 0.5f}};
}

void setShapeMask(Clip& clip, const RectF& uv, DesignShape shape, float cornerX, float cornerY) {
    std::erase_if(clip.masks, [](const Mask& m) { return m.id.value() == "design_shape"; });
    if (shape == DesignShape::Rectangle || (shape == DesignShape::Rounded && cornerX <= 0.0f)) {
        return;
    }
    Mask mask;
    mask.id = MaskId{"design_shape"};
    mask.name = "Shape";
    BezierPath path = designShapePath(shape, cornerX, cornerY);
    for (BezierVertex& v : path.vertices) {
        v.position = Vec2{uv.x + v.position.x * uv.width, uv.y + v.position.y * uv.height};
        v.inTangent = Vec2{v.inTangent.x * uv.width, v.inTangent.y * uv.height};
        v.outTangent = Vec2{v.outTangent.x * uv.width, v.outTangent.y * uv.height};
    }
    mask.shapeType = MaskShapeType::BezierPath;
    mask.path = AnimatableProperty<BezierPath>{std::move(path)};
    mask.rect = AnimatableProperty<RectF>{uv};
    clip.masks.insert(clip.masks.begin(), std::move(mask));
}

[[nodiscard]] ImageSize pictureSize(const MediaAsset& asset) {
    if (!asset.video.has_value() || asset.video->width == 0 || asset.video->height == 0) {
        return {};
    }
    const bool turned = std::abs(asset.video->rotationDegrees % 180) == 90;
    return turned ? ImageSize{asset.video->height, asset.video->width} : ImageSize{asset.video->width, asset.video->height};
}

[[nodiscard]] Vec2 fittedBase(float mediaW, float mediaH, float canvasW, float canvasH) noexcept {
    const float s = std::min(canvasW / mediaW, canvasH / mediaH);
    return Vec2{mediaW * s, mediaH * s};
}

[[nodiscard]] bool isStill(const MediaAsset& asset) {
    return asset.kind == MediaKind::Image || asset.duration.toSecondsDouble() < 0.2;
}

} // namespace

ColorRGBA DesignPalette::color(DesignColor role) const noexcept {
    switch (role) {
    case DesignColor::Background: return background;
    case DesignColor::Primary: return primary;
    case DesignColor::Accent: return accent;
    case DesignColor::Ink: return ink;
    case DesignColor::OnPrimary: return onPrimary;
    case DesignColor::White: return hex(0xFFFFFF);
    case DesignColor::Black: return hex(0x111111);
    }
    return ink;
}

int DesignTemplate::photoCount() const noexcept {
    return static_cast<int>(std::count_if(elements.begin(), elements.end(),
                                          [](const E& e) { return e.type == DesignElementType::Photo; }));
}

int DesignTemplate::textCount() const noexcept {
    return static_cast<int>(std::count_if(elements.begin(), elements.end(),
                                          [](const E& e) { return e.type == DesignElementType::Text; }));
}

const std::vector<DesignTemplate>& DesignCatalog::templates() {
    static const std::vector<DesignTemplate> kTemplates = makeTemplates();
    return kTemplates;
}

const DesignTemplate* DesignCatalog::find(std::string_view id) noexcept {
    for (const DesignTemplate& t : templates()) {
        if (t.id == id) {
            return &t;
        }
    }
    return nullptr;
}

const std::vector<DesignPalette>& DesignCatalog::palettes() {
    static const std::vector<DesignPalette> kPalettes = {
        {"clean", "Clean", hex(0xFFFFFF), hex(0x2F6BFF), hex(0xFFB400), hex(0x16181D), hex(0xFFFFFF)},
        {"night", "Night", hex(0x0E1118), hex(0x6C5CE7), hex(0xFFD166), hex(0xF4F6FB), hex(0xFFFFFF)},
        {"sunset", "Sunset", hex(0x2B1220), hex(0xE4442F), hex(0xFFC93C), hex(0xFFF3E6), hex(0xFFF6EE)},
        {"ocean", "Ocean", hex(0xE8F4F8), hex(0x0B5C7A), hex(0x38C6B4), hex(0x0C2A36), hex(0xFFFFFF)},
        {"forest", "Forest", hex(0xF6F5EC), hex(0x2C6E49), hex(0xC7E05C), hex(0x1B3A2A), hex(0xFFFFFF)},
        {"berry", "Berry", hex(0xFFF0F5), hex(0x9B1D5A), hex(0xFF8FB1), hex(0x3A0F26), hex(0xFFFFFF)},
        {"mono", "Black and white", hex(0xFFFFFF), hex(0x141414), hex(0x8A8A8A), hex(0x141414), hex(0xFFFFFF)},
    };
    return kPalettes;
}

const DesignPalette& DesignCatalog::palette(std::string_view id) noexcept {
    for (const DesignPalette& p : palettes()) {
        if (p.id == id) {
            return p;
        }
    }
    return palettes().front();
}

std::string DesignCatalog::kindName(DesignKind kind) {
    switch (kind) {
    case DesignKind::Collage: return "Collage";
    case DesignKind::Combine: return "Combine";
    case DesignKind::Poster: return "Poster";
    case DesignKind::Thumbnail: return "Thumbnail";
    case DesignKind::Meme: return "Meme";
    case DesignKind::Logo: return "Logo";
    }
    return {};
}

BezierPath designShapePath(DesignShape shape, float cornerX, float cornerY) {
    BezierPath path;
    const auto corner = [&path](float x, float y, Vec2 in = {}, Vec2 out = {}) {
        path.vertices.push_back(BezierVertex{Vec2{x, y}, in, out});
    };
    constexpr float k = 0.5522847498f;
    constexpr auto pi = std::numbers::pi_v<float>;
    switch (shape) {
    case DesignShape::Rectangle:
        corner(0.0f, 0.0f);
        corner(1.0f, 0.0f);
        corner(1.0f, 1.0f);
        corner(0.0f, 1.0f);
        break;
    case DesignShape::Rounded: {
        const float x = std::clamp(cornerX, 0.0f, 0.5f);
        const float y = std::clamp(cornerY, 0.0f, 0.5f);
        corner(x, 0.0f, {-k * x, 0.0f}, {});
        corner(1.0f - x, 0.0f, {}, {k * x, 0.0f});
        corner(1.0f, y, {0.0f, -k * y}, {});
        corner(1.0f, 1.0f - y, {}, {0.0f, k * y});
        corner(1.0f - x, 1.0f, {k * x, 0.0f}, {});
        corner(x, 1.0f, {}, {-k * x, 0.0f});
        corner(0.0f, 1.0f - y, {0.0f, k * y}, {});
        corner(0.0f, y, {}, {0.0f, -k * y});
        break;
    }
    case DesignShape::Ellipse:
        corner(0.5f, 0.0f, {-0.5f * k, 0.0f}, {0.5f * k, 0.0f});
        corner(1.0f, 0.5f, {0.0f, -0.5f * k}, {0.0f, 0.5f * k});
        corner(0.5f, 1.0f, {0.5f * k, 0.0f}, {-0.5f * k, 0.0f});
        corner(0.0f, 0.5f, {0.0f, 0.5f * k}, {0.0f, -0.5f * k});
        break;
    case DesignShape::Triangle:
        corner(0.5f, 0.0f);
        corner(1.0f, 1.0f);
        corner(0.0f, 1.0f);
        break;
    case DesignShape::Hexagon:
        corner(0.5f, 0.0f);
        corner(1.0f, 0.25f);
        corner(1.0f, 0.75f);
        corner(0.5f, 1.0f);
        corner(0.0f, 0.75f);
        corner(0.0f, 0.25f);
        break;
    case DesignShape::Star:
        for (int i = 0; i < 10; ++i) {
            const float r = i % 2 == 0 ? 0.5f : 0.2f;
            const float a = pi * (static_cast<float>(i) / 5.0f - 0.5f);
            corner(0.5f + r * std::cos(a), 0.5f + r * std::sin(a));
        }
        break;
    case DesignShape::Heart:
        corner(0.5f, 0.27f, {0.05f, -0.16f}, {-0.05f, -0.16f});
        corner(0.0f, 0.32f, {0.0f, -0.36f}, {0.0f, 0.26f});
        corner(0.5f, 1.0f, {-0.10f, -0.14f}, {0.10f, -0.14f});
        corner(1.0f, 0.32f, {0.0f, 0.26f}, {0.0f, -0.36f});
        break;
    case DesignShape::Shield:
        corner(0.5f, 0.0f, {-0.14f, 0.10f}, {0.14f, 0.10f});
        corner(1.0f, 0.12f, {-0.18f, 0.02f}, {0.0f, 0.0f});
        corner(1.0f, 0.50f, {0.0f, -0.05f}, {0.0f, 0.24f});
        corner(0.5f, 1.0f, {0.24f, -0.10f}, {-0.24f, -0.10f});
        corner(0.0f, 0.50f, {0.0f, 0.24f}, {0.0f, -0.05f});
        corner(0.0f, 0.12f, {0.0f, 0.0f}, {0.18f, 0.02f});
        break;
    case DesignShape::Drop:
        corner(0.5f, 0.0f, {-0.06f, 0.16f}, {0.06f, 0.16f});
        corner(1.0f, 0.66f, {0.0f, -0.20f}, {0.0f, 0.19f});
        corner(0.5f, 1.0f, {0.28f, 0.0f}, {-0.28f, 0.0f});
        corner(0.0f, 0.66f, {0.0f, 0.19f}, {0.0f, -0.20f});
        break;
    }
    return path;
}

void fitPhotoToCell(Clip& clip, std::uint32_t mediaWidth, std::uint32_t mediaHeight, std::uint32_t canvasWidth,
                    std::uint32_t canvasHeight, const RectF& cell, DesignShape shape, float cornerPx) {
    const auto cw = static_cast<float>(std::max(1U, canvasWidth));
    const auto ch = static_cast<float>(std::max(1U, canvasHeight));
    const Vec2 base = fittedBase(static_cast<float>(std::max(1U, mediaWidth)), static_cast<float>(std::max(1U, mediaHeight)), cw, ch);
    const float w = std::max(1.0f, cell.width * cw);
    const float h = std::max(1.0f, cell.height * ch);
    const float scale = std::max(w / base.x, h / base.y);
    const float seenX = std::min(1.0f, w / (base.x * scale));
    const float seenY = std::min(1.0f, h / (base.y * scale));

    clip.transform.scale = AnimatableProperty<Vec2>{Vec2{scale, scale}};
    clip.transform.scaleX = AnimatableProperty<float>{1.0f};
    clip.transform.scaleY = AnimatableProperty<float>{1.0f};
    clip.transform.positionX = AnimatableProperty<float>{0.0f};
    clip.transform.positionY = AnimatableProperty<float>{0.0f};
    clip.transform.anchor = AnimatableProperty<Vec2>{Vec2{0.5f, 0.5f}};
    place(clip, cell.x + cell.width * 0.5f, cell.y + cell.height * 0.5f);
    const float cropX = (1.0f - seenX) * 0.5f;
    const float cropY = (1.0f - seenY) * 0.5f;
    clip.transform.crop.left = AnimatableProperty<float>{cropX};
    clip.transform.crop.right = AnimatableProperty<float>{cropX};
    clip.transform.crop.top = AnimatableProperty<float>{cropY};
    clip.transform.crop.bottom = AnimatableProperty<float>{cropY};
    setShapeMask(clip, RectF{cropX, cropY, seenX, seenY}, shape, cornerPx / w, cornerPx / h);
}

std::vector<AssetId> designPhotos(const Sequence& design) {
    std::vector<AssetId> out;
    for (std::size_t n = 1; n <= countNumbered(design, kPhotoPrefix); ++n) {
        const Clip* clip = findNumbered(design, kPhotoPrefix, n);
        const auto* media = clip != nullptr ? std::get_if<MediaClipSource>(&clip->source) : nullptr;
        out.push_back(media != nullptr && !isOpenDesignPhoto(*clip) ? media->assetId : AssetId{});
    }
    return out;
}

std::vector<std::string> designTexts(const Sequence& design) {
    std::vector<std::string> out;
    for (std::size_t n = 1; n <= countNumbered(design, kTextPrefix); ++n) {
        const Clip* clip = findNumbered(design, kTextPrefix, n);
        const auto* text = clip != nullptr ? std::get_if<TextClipSource>(&clip->source) : nullptr;
        out.push_back(text != nullptr ? onOneLine(text->text) : std::string{});
    }
    return out;
}

bool isOpenDesignPhoto(const Clip& clip) {
    const auto* media = std::get_if<MediaClipSource>(&clip.source);
    return media != nullptr && media->assetId.value().starts_with("placeholder_");
}

Result<BuiltDesign> buildDesign(const Project& project, const DesignRequest& request, SequenceId id,
                                const DesignTextMeasure& measure, const Sequence* previous) {
    const DesignTemplate* design = DesignCatalog::find(request.settings.templateId);
    if (design == nullptr) {
        return Err(ErrorCode::NotFound, "Unknown design: " + request.settings.templateId);
    }
    if (id.empty()) {
        return Err(ErrorCode::InvalidArgument, "A design needs a sequence id");
    }
    const DesignPalette& palette =
        DesignCatalog::palette(request.settings.paletteId.empty() ? design->paletteId : request.settings.paletteId);
    const bool loose = design->kind == DesignKind::Collage || design->kind == DesignKind::Combine;

    BuiltDesign out;
    Sequence& seq = out.sequence;
    if (previous != nullptr) {
        seq = *previous;
        seq.tracks.clear();
    } else {
        seq.name = design->name;
        seq.frameRate = kRate30;
    }
    seq.id = std::move(id);
    seq.design = request.settings;
    seq.design->gap = std::clamp(seq.design->gap, 0.0f, DesignSettings::kMaxGap);
    seq.design->corner = std::clamp(seq.design->corner, 0.0f, DesignSettings::kMaxCorner);
    seq.width = request.width > 0 ? request.width : design->width;
    seq.height = request.height > 0 ? request.height : design->height;

    std::vector<const MediaAsset*> photos;
    for (const AssetId& a : request.photos) {
        const auto it = project.assets.find(a);
        photos.push_back(it != project.assets.end() && pictureSize(it->second).width > 0 ? &it->second : nullptr);
    }
    const auto photoAt = [&photos](std::size_t i) { return i < photos.size() ? photos[i] : nullptr; };

    // Joined pictures keep their whole contents, so the canvas follows them
    std::vector<E> elements = design->elements;
    const bool side = design->id == "combine_side";
    if ((side || design->id == "combine_stack") && request.width == 0 && request.height == 0 &&
        photoAt(0) != nullptr && photoAt(1) != nullptr) {
        const ImageSize a = pictureSize(*photoAt(0));
        const ImageSize b = pictureSize(*photoAt(1));
        const double ra = side ? static_cast<double>(a.width) / a.height : static_cast<double>(a.height) / a.width;
        const double rb = side ? static_cast<double>(b.width) / b.height : static_cast<double>(b.height) / b.width;
        double across = std::min<double>(2160.0, side ? std::max(a.height, b.height) : std::max(a.width, b.width));
        across = std::min(across, 7680.0 / (ra + rb));
        const auto even = [](double v) { return std::max<std::uint32_t>(16U, 2U * static_cast<std::uint32_t>(std::lround(v / 2.0))); };
        seq.width = side ? even(across * (ra + rb)) : even(across);
        seq.height = side ? even(across) : even(across * (ra + rb));
        const auto share = static_cast<float>(ra / (ra + rb));
        elements[0].box = side ? RectF{0.0f, 0.0f, share, 1.0f} : RectF{0.0f, 0.0f, 1.0f, share};
        elements[1].box = side ? RectF{share, 0.0f, 1.0f - share, 1.0f} : RectF{0.0f, share, 1.0f, 1.0f - share};
    }
    seq.aspectLabel = CanvasPresetCatalog::inferAspectLabel(seq.width, seq.height);
    seq.background = CanvasBackgroundSettings{};
    seq.background.solidColor = request.settings.background.value_or(palette.background);

    const bool sameLook = previous != nullptr && previous->design.has_value() &&
                          previous->design->templateId == request.settings.templateId &&
                          previous->width == seq.width && previous->height == seq.height;
    const bool sameCells = sameLook && previous->design->gap == seq.design->gap && previous->design->corner == seq.design->corner;
    const bool sameColors = sameLook && previous->design->paletteId == request.settings.paletteId;

    const auto cw = static_cast<float>(seq.width);
    const auto ch = static_cast<float>(seq.height);
    const float unit = std::min(cw, ch);
    const RationalTime length = kDesignDuration.rescaledTo(seq.frameRate);
    std::size_t shapeNo = 0;
    std::size_t photoNo = 0;
    std::size_t textNo = 0;

    for (const E& e : elements) {
        Clip clip;
        std::string label;
        if (e.type == DesignElementType::Photo) {
            const MediaAsset* asset = photoAt(photoNo++);
            label = "Photo " + std::to_string(photoNo);
            const Clip* old = previous != nullptr ? findNumbered(*previous, kPhotoPrefix, photoNo) : nullptr;
            const AssetId wanted = asset != nullptr ? asset->id : AssetId{"placeholder_" + numbered(seq.id, kPhotoPrefix, photoNo)};
            if (old != nullptr) {
                clip = *old;
            }
            clip.id = ClipId{numbered(seq.id, kPhotoPrefix, photoNo)};
            const auto* oldMedia = old != nullptr ? std::get_if<MediaClipSource>(&old->source) : nullptr;
            const bool untouched = sameCells && oldMedia != nullptr && oldMedia->assetId == wanted;
            if (!untouched) {
                MediaAsset open;
                if (asset == nullptr) {
                    open.id = wanted;
                    open.name = label;
                    open.kind = MediaKind::Image;
                    open.duration = kDesignDuration;
                    open.video = VideoStreamInfo{seq.width, seq.height, kRate30, false, "nv12", "placeholder", ColorSpace::bt709Limited()};
                    out.placeholders.push_back(open);
                    asset = &out.placeholders.back();
                }
                clip.name = asset->name;
                clip.source = MediaClipSource{wanted};
                clip.sourceIn = RationalTime{0, seq.frameRate};
                clip.timelineStart = RationalTime{0, seq.frameRate};
                clip.duration = isStill(*asset) ? length : std::min(length, asset->duration.rescaledTo(seq.frameRate, RoundingMode::Floor));
                RectF cell = e.box;
                float corner = e.corner;
                DesignShape form = e.shape;
                if (loose && design->id != "combine_inset" && design->id != "combine_double") {
                    // Half of the gap on every side of a cell, and the other half around the canvas
                    const float gx = seq.design->gap * unit / cw;
                    const float gy = seq.design->gap * unit / ch;
                    cell = RectF{gx * 0.5f + e.box.x * (1.0f - gx) + gx * 0.5f, gy * 0.5f + e.box.y * (1.0f - gy) + gy * 0.5f,
                                 e.box.width * (1.0f - gx) - gx, e.box.height * (1.0f - gy) - gy};
                    if (e.shape == DesignShape::Rectangle && seq.design->corner > 0.0f) {
                        form = DesignShape::Rounded;
                        corner = seq.design->corner;
                    }
                }
                const ImageSize size = pictureSize(*asset);
                fitPhotoToCell(clip, size.width, size.height, seq.width, seq.height, cell, form,
                               std::min(corner * unit, 0.5f * std::min(cell.width * cw, cell.height * ch)));
                clip.transform.rotationDegrees = AnimatableProperty<float>{e.rotation};
                clip.blendMode = e.blend;
                clip.opacity = AnimatableProperty<float>{e.opacity};
            }
        } else if (e.type == DesignElementType::Text) {
            ++textNo;
            label = "Text " + std::to_string(textNo);
            const std::string given = textNo <= request.texts.size() ? onOneLine(request.texts[textNo - 1]) : std::string{};
            const Clip* old = previous != nullptr ? findNumbered(*previous, kTextPrefix, textNo) : nullptr;
            const auto* oldText = old != nullptr ? std::get_if<TextClipSource>(&old->source) : nullptr;
            if (sameColors && oldText != nullptr && onOneLine(oldText->text) == given) {
                clip = *old; // With the changes made by hand
                clip.id = ClipId{numbered(seq.id, kTextPrefix, textNo)};
            } else {
                clip.id = ClipId{numbered(seq.id, kTextPrefix, textNo)};
                TextClipSource source;
                source.text = given.empty() ? e.sample : given;
                if (e.upperCase) {
                    std::transform(source.text.begin(), source.text.end(), source.text.begin(),
                                   [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
                }
                CaptionStyle& style = source.style;
                style.fontFamily = e.font;
                style.bold = e.bold;
                style.fillColor = palette.color(e.color);
                style.alignment = e.align;
                style.letterSpacing = e.letterSpacing;
                style.lineHeight = 1.05f;
                style.strokeEnabled = e.stroke > 0.0f;
                style.strokeWidth = e.stroke;
                style.shadow.enabled = false;
                const Vec2 size = fitText(source, e.box, e.maxLines, seq.width, seq.height, measure);
                const float edge = e.align == TextAlignment::Left    ? e.box.x
                                   : e.align == TextAlignment::Right ? e.box.x + e.box.width
                                                                     : e.box.x + e.box.width * 0.5f;
                place(clip, textCenterFromAlignedEdge(e.align, edge, size.x), e.box.y + e.box.height * 0.5f);
                clip.name = source.text;
                std::replace(clip.name.begin(), clip.name.end(), '\n', ' ');
                clip.source = std::move(source);
                clip.duration = length;
                clip.transform.rotationDegrees = AnimatableProperty<float>{e.rotation};
            }
        } else {
            ++shapeNo;
            label = "Shape " + std::to_string(shapeNo);
            const Clip* old = previous != nullptr ? findNumbered(*previous, kShapePrefix, shapeNo) : nullptr;
            if (sameColors && old != nullptr) {
                clip = *old;
            } else {
                clip.name = label;
                clip.source = SolidColorSource{palette.color(e.color)};
                clip.duration = length;
                clip.opacity = AnimatableProperty<float>{e.opacity};
                clip.transform.scale = AnimatableProperty<Vec2>{Vec2{e.box.width, e.box.height}};
                clip.transform.rotationDegrees = AnimatableProperty<float>{e.rotation};
                place(clip, e.box.x + e.box.width * 0.5f, e.box.y + e.box.height * 0.5f);
                const float w = e.box.width * cw;
                const float h = e.box.height * ch;
                const float corner = std::min(e.corner * unit, 0.5f * std::min(w, h));
                setShapeMask(clip, RectF{0.0f, 0.0f, 1.0f, 1.0f}, e.shape, corner / w, corner / h);
            }
            clip.id = ClipId{numbered(seq.id, kShapePrefix, shapeNo)};
        }
        Track track;
        track.id = TrackId{"layer_" + std::to_string(seq.tracks.size() + 1)};
        track.name = label;
        track.clips.push_back(std::move(clip));
        seq.tracks.push_back(std::move(track));
    }

    std::unordered_set<std::string> used;
    for (const Track& t : seq.tracks) {
        used.insert(t.id.value());
    }
    if (previous != nullptr) {
        for (Track t : previous->tracks) {
            const std::size_t before = t.clips.size();
            std::erase_if(t.clips, [previous](const Clip& c) {
                return designNumber(*previous, c.id, kPhotoPrefix) + designNumber(*previous, c.id, kTextPrefix) +
                           designNumber(*previous, c.id, kShapePrefix) > 0;
            });
            if (t.clips.empty() && (before > 0 || t.id.value().starts_with("layer_"))) {
                continue; // Held nothing but the design
            }
            t.transitions.clear();
            while (!used.insert(t.id.value()).second) {
                t.id = TrackId{t.id.value() + "_own"};
            }
            seq.tracks.push_back(std::move(t));
        }
    } else {
        Track audio;
        audio.id = TrackId{"a1"};
        audio.name = "Audio 1";
        audio.type = TrackType::Audio;
        seq.tracks.push_back(std::move(audio));
    }
    return out;
}

Result<void> replaceDesignPhoto(const Project& project, Sequence& design, const ClipId& clipId, const AssetId& photo) {
    const auto next = project.assets.find(photo);
    if (next == project.assets.end() || pictureSize(next->second).width == 0) {
        return Err(ErrorCode::NotFound, "The picture is not in the project");
    }
    for (Track& t : design.tracks) {
        for (Clip& c : t.clips) {
            if (c.id != clipId) {
                continue;
            }
            const auto* media = std::get_if<MediaClipSource>(&c.source);
            const auto now = media != nullptr ? project.assets.find(media->assetId) : project.assets.end();
            if (now == project.assets.end() || pictureSize(now->second).width == 0) {
                return Err(ErrorCode::InvalidArgument, "Select a photo of the design");
            }
            const RationalTime zero{0, design.frameRate};
            const ImageSize size = pictureSize(now->second);
            const auto cw = static_cast<float>(design.width);
            const auto ch = static_cast<float>(design.height);
            const Vec2 base = fittedBase(static_cast<float>(size.width), static_cast<float>(size.height), cw, ch);
            const Vec2 scale = c.transform.evaluateScale(zero);
            const Vec2 pos = c.transform.evaluatePosition(zero);
            const float left = c.transform.crop.left.evaluate(zero);
            const float right = c.transform.crop.right.evaluate(zero);
            const float top = c.transform.crop.top.evaluate(zero);
            const float bottom = c.transform.crop.bottom.evaluate(zero);
            // The visible part of the present picture is the cell
            RectF cell;
            cell.width = base.x * scale.x * std::max(0.01f, 1.0f - left - right) / cw;
            cell.height = base.y * scale.y * std::max(0.01f, 1.0f - top - bottom) / ch;
            cell.x = 0.5f + pos.x + base.x * scale.x * (left - right) * 0.5f / cw - cell.width * 0.5f;
            cell.y = 0.5f + pos.y + base.y * scale.y * (top - bottom) * 0.5f / ch - cell.height * 0.5f;

            const auto shaped = std::find_if(c.masks.begin(), c.masks.end(),
                                             [](const Mask& m) { return m.id.value() == "design_shape"; });
            const std::optional<Mask> mask = shaped != c.masks.end() ? std::optional<Mask>{*shaped} : std::nullopt;
            const RectF oldUv{left, top, std::max(0.01f, 1.0f - left - right), std::max(0.01f, 1.0f - top - bottom)};

            const ImageSize fresh = pictureSize(next->second);
            fitPhotoToCell(c, fresh.width, fresh.height, design.width, design.height, cell, DesignShape::Rectangle, 0.0f);
            if (mask.has_value()) { // The same outline, moved to where the new picture is visible
                Mask moved = *mask;
                const RectF uv{c.transform.crop.left.evaluate(zero), c.transform.crop.top.evaluate(zero),
                               1.0f - 2.0f * c.transform.crop.left.evaluate(zero), 1.0f - 2.0f * c.transform.crop.top.evaluate(zero)};
                const float sx = uv.width / oldUv.width;
                const float sy = uv.height / oldUv.height;
                BezierPath path = moved.path.evaluate(zero);
                for (BezierVertex& v : path.vertices) {
                    v.position = Vec2{uv.x + (v.position.x - oldUv.x) * sx, uv.y + (v.position.y - oldUv.y) * sy};
                    v.inTangent = Vec2{v.inTangent.x * sx, v.inTangent.y * sy};
                    v.outTangent = Vec2{v.outTangent.x * sx, v.outTangent.y * sy};
                }
                moved.path = AnimatableProperty<BezierPath>{std::move(path)};
                moved.rect = AnimatableProperty<RectF>{uv};
                c.masks.insert(c.masks.begin(), std::move(moved));
            }
            c.name = next->second.name;
            c.source = MediaClipSource{photo};
            c.sourceIn = zero;
            if (!isStill(next->second)) {
                c.duration = std::min(c.duration, next->second.duration.rescaledTo(design.frameRate, RoundingMode::Floor));
            }
            return Result<void>::ok();
        }
    }
    return Err(ErrorCode::NotFound, "Select a photo of the design");
}

ReplaceSequenceCommand::ReplaceSequenceCommand(Sequence next, std::vector<MediaAsset> assets, std::string mergeKey, std::string description)
    : next_(std::move(next)), assets_(std::move(assets)), mergeKey_(std::move(mergeKey)), description_(std::move(description)) {}

Result<void> ReplaceSequenceCommand::execute(Project& project) {
    const auto it = project.sequences.find(next_.id);
    if (it == project.sequences.end()) {
        return Err(ErrorCode::NotFound, "The design is not in the project any more");
    }
    before_ = it->second;
    it->second = next_;
    added_.clear();
    for (const MediaAsset& a : assets_) {
        if (project.assets.emplace(a.id, a).second) {
            added_.push_back(a.id);
        }
    }
    return Result<void>::ok();
}

Result<void> ReplaceSequenceCommand::undo(Project& project) {
    if (!before_.has_value()) {
        return Err(ErrorCode::InvalidState, "The design change was never made");
    }
    project.sequences[next_.id] = *before_;
    for (const AssetId& a : added_) {
        project.assets.erase(a);
    }
    return Result<void>::ok();
}

bool ReplaceSequenceCommand::tryMergeWith(const ICommand& incoming) {
    const auto* other = dynamic_cast<const ReplaceSequenceCommand*>(&incoming);
    if (other == nullptr || mergeKey_.empty() || other->mergeKey_ != mergeKey_ || other->next_.id != next_.id) {
        return false;
    }
    next_ = other->next_;
    assets_.insert(assets_.end(), other->assets_.begin(), other->assets_.end());
    added_.insert(added_.end(), other->added_.begin(), other->added_.end());
    return true;
}

} // namespace cutpro::core
