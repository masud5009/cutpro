#include <cutpro/core/model/text_preset.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <utility>

namespace cutpro::core {

namespace {

using Category = TextPresetCategory;
using UnitType = TextUnitAnimationType;
using Unit = TextAnimationUnit;
using ClipIn = ClipInOutAnimationType;

constexpr ColorRGBA kWhite{1.0f, 1.0f, 1.0f, 1.0f};
constexpr ColorRGBA kInk{0.05f, 0.06f, 0.09f, 1.0f};
constexpr ColorRGBA kBlue{0.15f, 0.45f, 1.0f, 1.0f};
constexpr ColorRGBA kYellow{1.0f, 0.85f, 0.10f, 1.0f};
constexpr ColorRGBA kRed{0.93f, 0.15f, 0.20f, 1.0f};

[[nodiscard]] constexpr ColorRGBA rgb(unsigned hex, float alpha = 1.0f) noexcept {
    return ColorRGBA{static_cast<float>((hex >> 16U) & 0xFFU) / 255.0f,
                     static_cast<float>((hex >> 8U) & 0xFFU) / 255.0f,
                     static_cast<float>(hex & 0xFFU) / 255.0f,
                     alpha};
}

[[nodiscard]] RationalTime frames30(std::int64_t frames) {
    return RationalTime{frames, Rational{30, 1}};
}

// Clean white text without stroke, shadow or box; presets switch on what they need.
[[nodiscard]] CaptionStyle plainStyle(const char* font, float size, bool bold) {
    CaptionStyle s;
    s.fontFamily = font;
    s.fontSize = size;
    s.bold = bold;
    s.fillColor = kWhite;
    s.strokeEnabled = false;
    s.strokeColor = kInk;
    return s;
}

void setStroke(CaptionStyle& s, ColorRGBA color, float width) {
    s.strokeEnabled = true;
    s.strokeColor = color;
    s.strokeWidth = width;
}

void setShadow(CaptionStyle& s, ColorRGBA color, float x, float y, float blur) {
    s.shadow = TextShadowStyle{true, color, x, y, blur};
}

void setBox(CaptionStyle& s, ColorRGBA color, float padX, float padY, float radius) {
    s.backgroundBox = TextBoxStyle{true, color, padX, padY, radius};
}

void setUnits(CaptionStyle& s, UnitType type, Unit unit, std::int64_t frames, bool out = false) {
    s.unitAnimation.type = type;
    s.unitAnimation.unit = unit;
    s.unitAnimation.duration = frames30(frames);
    s.unitAnimation.animateOut = out;
}

void setInOut(TextPreset& p, ClipIn in, ClipIn out, std::int64_t frames) {
    p.animation.inAnimation.type = in;
    p.animation.inAnimation.duration = frames30(frames);
    p.animation.outAnimation.type = out;
    p.animation.outAnimation.duration = frames30(frames);
}

[[nodiscard]] std::vector<TextPreset> buildCatalog() {
    std::vector<TextPreset> list;
    list.reserve(60);
    const auto add = [&list](const char* id,
                             const char* name,
                             Category category,
                             const char* text,
                             CaptionStyle style,
                             Vec2 position,
                             const std::function<void(TextPreset&)>& customize = {}) {
        TextPreset p;
        p.id = id;
        p.name = name;
        p.category = category;
        p.source.text = text;
        p.source.style = std::move(style);
        p.position = position;
        if (customize) {
            customize(p);
        }
        list.push_back(std::move(p));
    };
    constexpr Vec2 kCenter{0.0f, 0.0f};
    constexpr Vec2 kLowCenter{0.0f, 0.25f};
    constexpr Vec2 kLowerLeft{-0.44f, 0.32f};

    // ---- Styles ----
    {
        CaptionStyle s = plainStyle("Segoe UI", 68.0f, true);
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.65f}, 0.0f, 3.0f, 8.0f);
        add("style_clean_white", "Clean White", Category::Style, "Clean White", s, kLowCenter);

        s = plainStyle("Arial", 72.0f, true);
        setStroke(s, rgb(0x000000), 6.0f);
        add("style_bold_outline", "Bold Outline", Category::Style, "BOLD OUTLINE", s, kLowCenter);

        s = plainStyle("Impact", 84.0f, false);
        s.fillColor = kYellow;
        setStroke(s, rgb(0x000000), 5.0f);
        s.outline = TextOutlineStyle{true, kWhite, 6.0f};
        add("style_double_outline", "Double Outline", Category::Style, "DOUBLE OUTLINE", s, kLowCenter);

        s = plainStyle("Segoe UI", 72.0f, true);
        s.fillColor = rgb(0xE8FBFF);
        setStroke(s, rgb(0x22D3EE), 2.0f);
        setShadow(s, rgb(0x06B6D4, 0.95f), 0.0f, 0.0f, 22.0f);
        add("style_neon_glow", "Neon Glow", Category::Style, "Neon Glow", s, kLowCenter);

        s = plainStyle("Arial", 76.0f, true);
        s.fillColor = rgb(0xFDE047);
        s.gradient = TextGradientStyle{true, rgb(0xF97316), 90.0f};
        setStroke(s, rgb(0x431407), 4.0f);
        add("style_sunset_gradient", "Sunset Gradient", Category::Style, "SUNSET", s, kLowCenter);

        s = plainStyle("Georgia", 76.0f, true);
        s.fillColor = rgb(0xFFF1B8);
        s.gradient = TextGradientStyle{true, rgb(0xB7791F), 90.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.7f}, 0.0f, 4.0f, 8.0f);
        add("style_gold", "Gold", Category::Style, "Golden Hour", s, kLowCenter);

        s = plainStyle("Segoe UI", 60.0f, true);
        s.fillColor = kInk;
        setBox(s, kWhite, 28.0f, 14.0f, 14.0f);
        add("style_label", "Label", Category::Style, "Label", s, kLowCenter);

        s = plainStyle("Segoe UI", 60.0f, true);
        s.fillColor = kInk;
        setBox(s, kYellow, 24.0f, 10.0f, 0.0f);
        add("style_highlighter", "Highlighter", Category::Style, "Highlighter", s, kLowCenter);

        s = plainStyle("Nirmala UI", 72.0f, true);
        setStroke(s, rgb(0x064E3B), 4.0f);
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.6f}, 0.0f, 3.0f, 6.0f);
        add("style_bangla_headline",
            "Bangla Headline",
            Category::Style,
            "\xE0\xA6\xB8\xE0\xA7\x8D\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x97\xE0\xA6\xA4\xE0\xA6\xAE",
            s,
            kLowCenter);
    }

    // ---- Titles ----
    {
        CaptionStyle s = plainStyle("Segoe UI", 104.0f, true);
        s.secondaryLine = TextSecondaryLineStyle{true, rgb(0xCBD5E1), 0.38f, false, 6.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.55f}, 0.0f, 4.0f, 12.0f);
        add("title_main", "Main Title", Category::Title, "Main Title\nSUBTITLE GOES HERE", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::SlideUp, ClipIn::Fade, 15); });

        s = plainStyle("Georgia", 96.0f, false);
        s.letterSpacing = 18.0f;
        s.secondaryLine = TextSecondaryLineStyle{true, rgb(0xD6D3D1), 0.32f, false, 10.0f};
        add("title_cinematic", "Cinematic", Category::Title, "THE JOURNEY\nA SHORT FILM", s, kCenter,
            [](TextPreset& p) {
                setInOut(p, ClipIn::Fade, ClipIn::Fade, 30);
                p.duration = frames30(150);
            });

        s = plainStyle("Impact", 150.0f, false);
        s.accent = TextAccentStyle{TextAccentType::Underline, kRed, 14.0f, 10.0f};
        add("title_headline", "Headline", Category::Title, "BIG HEADLINE", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::PopZoom, ClipIn::Fade, 12); });

        s = plainStyle("Segoe UI", 84.0f, false);
        s.letterSpacing = 8.0f;
        s.accent = TextAccentStyle{TextAccentType::Frame, kWhite, 4.0f, 36.0f};
        add("title_framed", "Framed", Category::Title, "FRAMED TITLE", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::ZoomIn, ClipIn::Fade, 15); });

        s = plainStyle("Segoe UI", 44.0f, false);
        s.fillColor = kBlue;
        s.letterSpacing = 10.0f;
        s.secondaryLine = TextSecondaryLineStyle{true, kWhite, 2.0f, true, 0.0f};
        add("title_chapter", "Chapter Card", Category::Title, "CHAPTER 01\nThe Beginning", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::Fade, ClipIn::Fade, 15); });

        s = plainStyle("Georgia", 64.0f, false);
        s.italic = true;
        s.lineHeight = 1.35f;
        add("title_quote", "Quote", Category::Title,
            "\xE2\x80\x9CSay something worth\nremembering.\xE2\x80\x9D", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::Fade, ClipIn::Fade, 20); });

        s = plainStyle("Segoe UI", 46.0f, false);
        s.lineHeight = 1.5f;
        s.fillColor = rgb(0x94A3B8);
        s.secondaryLine = TextSecondaryLineStyle{true, kWhite, 1.0f, true, 0.0f};
        add("title_credits", "End Credits", Category::Title,
            "DIRECTED BY\nYour Name\nYour Second Name", s, kCenter,
            [](TextPreset& p) {
                setInOut(p, ClipIn::SlideUp, ClipIn::SlideUp, 30);
                p.duration = frames30(150);
            });
    }

    // ---- Lower thirds (first line = name, following lines = role) ----
    {
        const auto lower = [&add, kLowerLeft](const char* id,
                                              const char* name,
                                              const char* text,
                                              CaptionStyle style,
                                              ClipIn in,
                                              ClipIn out,
                                              Vec2 pos) {
            add(id, name, Category::LowerThird, text, std::move(style), pos, [in, out](TextPreset& p) {
                setInOut(p, in, out, 12);
                p.duration = frames30(120);
            });
        };
        CaptionStyle base = plainStyle("Segoe UI", 54.0f, true);
        base.alignment = TextAlignment::Left;
        base.lineHeight = 1.1f;
        base.secondaryLine = TextSecondaryLineStyle{true, rgb(0xCBD5E1), 0.6f, false, 0.0f};

        CaptionStyle s = base;
        s.accent = TextAccentStyle{TextAccentType::LeftBar, kBlue, 8.0f, 18.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.6f}, 0.0f, 2.0f, 8.0f);
        lower("lower_accent_bar", "Accent Bar", "Speaker Name\nJob Title", s,
              ClipIn::SlideRight, ClipIn::SlideLeft, kLowerLeft);

        s = base;
        setBox(s, rgb(0x0B1220, 0.86f), 30.0f, 16.0f, 0.0f);
        s.accent = TextAccentStyle{TextAccentType::LeftBar, kRed, 12.0f, 0.0f};
        lower("lower_news", "News Bar", "Breaking Story\nLive from the scene", s,
              ClipIn::SlideRight, ClipIn::SlideLeft, kLowerLeft);

        s = base;
        s.fillColor = kInk;
        s.secondaryLine.color = rgb(0x475569);
        setBox(s, kWhite, 32.0f, 16.0f, 22.0f);
        lower("lower_card", "Rounded Card", "Speaker Name\nCompany", s,
              ClipIn::SlideUp, ClipIn::SlideDown, kLowerLeft);

        s = base;
        s.fontFamily = "Georgia";
        s.bold = false;
        s.accent = TextAccentStyle{TextAccentType::Underline, rgb(0xFBBF24), 3.0f, 10.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.6f}, 0.0f, 2.0f, 8.0f);
        lower("lower_elegant", "Elegant Line", "Speaker Name\nAuthor", s,
              ClipIn::Fade, ClipIn::Fade, kLowerLeft);

        s = base;
        s.fontSize = 44.0f;
        s.secondaryLine = TextSecondaryLineStyle{};
        setBox(s, kBlue, 24.0f, 10.0f, 30.0f);
        lower("lower_social", "Social Handle", "@yourhandle", s,
              ClipIn::PopZoom, ClipIn::Fade, kLowerLeft);

        s = base;
        s.alignment = TextAlignment::Right;
        s.accent = TextAccentStyle{TextAccentType::Overline, rgb(0x34D399), 6.0f, 10.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.6f}, 0.0f, 2.0f, 8.0f);
        lower("lower_location", "Location", "Dhaka, Bangladesh\n6:30 AM", s,
              ClipIn::SlideLeft, ClipIn::SlideRight, Vec2{0.44f, 0.32f});
    }

    // ---- Animated ----
    {
        const auto animated = [&add, kCenter](const char* id,
                                              const char* name,
                                              const char* text,
                                              CaptionStyle style) {
            add(id, name, Category::Animated, text, std::move(style), kCenter);
        };
        CaptionStyle base = plainStyle("Segoe UI", 88.0f, true);
        setShadow(base, ColorRGBA{0.0f, 0.0f, 0.0f, 0.55f}, 0.0f, 3.0f, 8.0f);

        CaptionStyle s = plainStyle("Consolas", 68.0f, false);
        s.fillColor = rgb(0x86EFAC);
        setUnits(s, UnitType::Typewriter, Unit::Character, 45);
        s.unitAnimation.showCursor = true;
        animated("anim_typewriter", "Typewriter", "Typing it out, letter by letter", s);

        s = base;
        setUnits(s, UnitType::Pop, Unit::Word, 36);
        animated("anim_word_pop", "Word Pop", "One word at a time", s);

        s = base;
        setUnits(s, UnitType::Rise, Unit::Word, 36, true);
        animated("anim_word_rise", "Word Rise", "Words rise into place", s);

        s = base;
        setUnits(s, UnitType::Drop, Unit::Character, 36);
        animated("anim_letter_drop", "Letter Drop", "LETTER DROP", s);

        s = base;
        setUnits(s, UnitType::Spin, Unit::Character, 40);
        animated("anim_letter_spin", "Letter Spin", "SPIN IN", s);

        s = base;
        s.alignment = TextAlignment::Center;
        setUnits(s, UnitType::Fade, Unit::Line, 45, true);
        animated("anim_line_fade", "Line by Line", "First this line\nthen this one\nthen the last", s);

        s = base;
        setUnits(s, UnitType::Wave, Unit::Character, 45);
        animated("anim_wave", "Wave", "Wavy letters", s);

        s = base;
        s.highlightColor = kYellow;
        setUnits(s, UnitType::Highlight, Unit::Word, 75);
        animated("anim_karaoke", "Karaoke Sweep", "Sing along with every word", s);
    }

    // ---- 3D ----
    {
        CaptionStyle s = plainStyle("Arial", 130.0f, true);
        s.extrusion = TextExtrusionStyle{true, rgb(0x334155), 18.0f, 60.0f, 0.5f};
        add("three_d_block", "3D Block", Category::ThreeD, "3D BLOCK", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::PopZoom, ClipIn::Fade, 15); });

        s = plainStyle("Impact", 140.0f, false);
        s.fillColor = rgb(0xFFF3C4);
        s.gradient = TextGradientStyle{true, rgb(0xD69E2E), 90.0f};
        s.extrusion = TextExtrusionStyle{true, rgb(0x7B4A0B), 20.0f, 90.0f, 0.7f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.6f}, 0.0f, 14.0f, 18.0f);
        add("three_d_gold", "3D Gold", Category::ThreeD, "3D GOLD", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::Flip3D, ClipIn::Fade, 20); });

        s = plainStyle("Impact", 130.0f, false);
        s.fillColor = rgb(0xF472B6);
        setStroke(s, kWhite, 3.0f);
        s.extrusion = TextExtrusionStyle{true, rgb(0x6D28D9), 26.0f, 135.0f, 0.2f};
        add("three_d_retro", "3D Retro", Category::ThreeD, "RETRO", s, kCenter,
            [](TextPreset& p) { setInOut(p, ClipIn::SlideRight, ClipIn::SlideRight, 15); });

        s = plainStyle("Arial", 120.0f, true);
        s.extrusion = TextExtrusionStyle{true, rgb(0x1D4ED8), 16.0f, 30.0f, 0.4f};
        add("three_d_tilt", "3D Perspective", Category::ThreeD, "PERSPECTIVE", s, kCenter,
            [](TextPreset& p) {
                p.tiltDegrees = Vec2{12.0f, -32.0f};
                setInOut(p, ClipIn::Fade, ClipIn::Fade, 15);
            });
    }

    // ---- Captions (styles of a whole subtitle track) ----
    {
        constexpr Vec2 kCaptionPos{0.0f, 0.34f};
        const char* kSample = "This is how captions look";
        const auto caption = [&add, kSample, kCaptionPos](const char* id,
                                                          const char* name,
                                                          CaptionStyle style) {
            add(id, name, Category::Caption, kSample, std::move(style), kCaptionPos);
        };
        caption("caption_classic_pill", "Classic Pill", CaptionStyle::defaultAutoCaptionStyle());

        CaptionStyle s = plainStyle("Segoe UI", 44.0f, false);
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.85f}, 0.0f, 2.0f, 5.0f);
        setStroke(s, rgb(0x000000), 2.0f);
        caption("caption_subtitle", "Subtitle", s);

        s = plainStyle("Arial", 44.0f, false);
        setBox(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.75f}, 18.0f, 8.0f, 4.0f);
        caption("caption_boxed", "Boxed Subtitle", s);

        s = plainStyle("Arial", 66.0f, true);
        setStroke(s, rgb(0x000000), 6.0f);
        s.highlightColor = rgb(0x4ADE80);
        s.wordHighlightEnabled = true;
        caption("caption_bold_pop", "Bold Highlight", s);

        s = plainStyle("Arial", 66.0f, true);
        s.fillColor = kYellow;
        setStroke(s, rgb(0x000000), 6.0f);
        setUnits(s, UnitType::Pop, Unit::Word, 20);
        caption("caption_word_pop", "Word Pop", s);

        s = plainStyle("Segoe UI", 56.0f, true);
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.75f}, 0.0f, 3.0f, 8.0f);
        setUnits(s, UnitType::Fade, Unit::Word, 20);
        caption("caption_word_fade", "Word Fade", s);

        s = plainStyle("Segoe UI", 54.0f, true);
        s.fillColor = kInk;
        s.highlightColor = kRed;
        s.wordHighlightEnabled = true;
        setBox(s, ColorRGBA{1.0f, 1.0f, 1.0f, 0.95f}, 24.0f, 12.0f, 16.0f);
        s.translationLine.color = rgb(0x475569);
        caption("caption_light_card", "Light Card", s);

        s = plainStyle("Consolas", 48.0f, false);
        s.fillColor = rgb(0x86EFAC);
        setBox(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.7f}, 18.0f, 10.0f, 4.0f);
        setUnits(s, UnitType::Typewriter, Unit::Word, 20);
        caption("caption_terminal", "Terminal", s);
    }
    // ---- Social ----
    {
        const auto social = [&add](const char* id, const char* name, const char* text, CaptionStyle style, ClipIn in,
                                   Vec2 position) {
            add(id, name, Category::Social, text, std::move(style), position,
                [in](TextPreset& p) { setInOut(p, in, ClipIn::Fade, 10); });
        };
        CaptionStyle s = plainStyle("Arial", 78.0f, true);
        s.fillColor = kInk;
        setBox(s, kYellow, 30.0f, 16.0f, 10.0f);
        social("social_hook", "Hook", "WAIT FOR IT", s, ClipIn::PopZoom, {0.0f, -0.28f});

        s = plainStyle("Segoe UI", 58.0f, true);
        setBox(s, rgb(0xE11D48), 34.0f, 16.0f, 40.0f);
        social("social_follow", "Follow Me", "Follow for more", s, ClipIn::SlideUp, {0.0f, 0.30f});

        s = plainStyle("Impact", 108.0f, false);
        setStroke(s, rgb(0x000000), 8.0f);
        s.highlightColor = kYellow;
        setUnits(s, UnitType::Pop, Unit::Word, 24);
        add("social_big_words", "Big Words", Category::Social, "NO WAY!", s, kCenter);

        s = plainStyle("Segoe UI", 50.0f, true);
        s.fillColor = kInk;
        setBox(s, kWhite, 28.0f, 16.0f, 26.0f);
        social("social_question", "Question Box", "Ask me anything", s, ClipIn::PopZoom, {0.0f, -0.18f});

        s = plainStyle("Arial", 128.0f, true);
        s.fillColor = kYellow;
        setStroke(s, rgb(0x000000), 7.0f);
        s.secondaryLine = TextSecondaryLineStyle{true, kWhite, 0.42f, true, 0.0f};
        social("social_list_number", "List Number", "#1\nThe first tip", s, ClipIn::ZoomIn, kCenter);

        s = plainStyle("Segoe UI", 54.0f, true);
        s.fillColor = rgb(0xE8FBFF);
        setShadow(s, rgb(0x06B6D4, 0.95f), 0.0f, 0.0f, 20.0f);
        s.accent = TextAccentStyle{TextAccentType::Frame, rgb(0x22D3EE), 4.0f, 24.0f};
        social("social_link_bio", "Link in Bio", "LINK IN BIO", s, ClipIn::Fade, {0.0f, 0.30f});
    }

    // ---- Occasions ----
    {
        const auto occasion = [&add](const char* id, const char* name, const char* text, CaptionStyle style, ClipIn in) {
            add(id, name, Category::Occasion, text, std::move(style), Vec2{0.0f, 0.0f}, [in](TextPreset& p) {
                setInOut(p, in, ClipIn::Fade, 20);
                p.duration = frames30(120);
            });
        };
        CaptionStyle s = plainStyle("Georgia", 104.0f, false);
        s.italic = true;
        s.fillColor = rgb(0xFFF7ED);
        s.secondaryLine = TextSecondaryLineStyle{true, rgb(0xFDE68A), 0.36f, false, 8.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.55f}, 0.0f, 3.0f, 12.0f);
        occasion("occasion_wedding", "Wedding Names", "Anna & Leo\nJUNE 12", s, ClipIn::Fade);

        s = plainStyle("Georgia", 72.0f, false);
        s.fillColor = rgb(0xFDE68A);
        s.letterSpacing = 8.0f;
        s.accent = TextAccentStyle{TextAccentType::Frame, rgb(0xFBBF24), 3.0f, 34.0f};
        occasion("occasion_save_date", "Save the Date", "SAVE THE DATE", s, ClipIn::ZoomIn);

        s = plainStyle("Arial", 104.0f, true);
        s.fillColor = rgb(0xFDE047);
        s.gradient = TextGradientStyle{true, rgb(0xF472B6), 90.0f};
        setStroke(s, kWhite, 5.0f);
        setShadow(s, rgb(0x4C1D95, 0.8f), 0.0f, 6.0f, 6.0f);
        setUnits(s, UnitType::Drop, Unit::Character, 34);
        add("occasion_birthday", "Birthday", Category::Occasion, "Happy Birthday!", s, kCenter,
            [](TextPreset& p) { p.duration = frames30(120); });

        s = plainStyle("Impact", 170.0f, false);
        s.fillColor = kWhite;
        setBox(s, rgb(0xDC2626), 46.0f, 20.0f, 0.0f);
        s.secondaryLine = TextSecondaryLineStyle{true, kYellow, 0.34f, false, 4.0f};
        occasion("occasion_sale", "Big Sale", "SALE\nUP TO 50% OFF", s, ClipIn::PopZoom);

        s = plainStyle("Georgia", 96.0f, true);
        s.fillColor = rgb(0xFFF1B8);
        s.gradient = TextGradientStyle{true, rgb(0xB7791F), 90.0f};
        s.secondaryLine = TextSecondaryLineStyle{true, kWhite, 0.4f, false, 6.0f};
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.7f}, 0.0f, 4.0f, 10.0f);
        occasion("occasion_festive", "Festive Gold", "Season's Greetings\nWITH LOVE FROM US", s, ClipIn::Fade);

        s = plainStyle("Segoe UI", 92.0f, true);
        s.secondaryLine = TextSecondaryLineStyle{true, rgb(0x93C5FD), 0.4f, false, 2.0f};
        s.accent = TextAccentStyle{TextAccentType::Underline, kBlue, 8.0f, 14.0f};
        occasion("occasion_event", "Event Date", "Grand Opening\nSATURDAY AT 10", s, ClipIn::SlideUp);

        s = plainStyle("Georgia", 82.0f, false);
        s.italic = true;
        setShadow(s, ColorRGBA{0.0f, 0.0f, 0.0f, 0.6f}, 0.0f, 3.0f, 10.0f);
        occasion("occasion_thanks", "Thank You", "Thank you for watching", s, ClipIn::Fade);
    }
    return list;
}

} // namespace

const std::vector<TextPreset>& TextPresetCatalog::builtInPresets() {
    static const std::vector<TextPreset> kPresets = buildCatalog();
    return kPresets;
}

const TextPreset* TextPresetCatalog::find(std::string_view id) noexcept {
    for (const TextPreset& p : builtInPresets()) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

const std::vector<TextPresetCategory>& TextPresetCatalog::allCategories() {
    static const std::vector<TextPresetCategory> kAll{
        Category::Style,
        Category::Title,
        Category::Social,
        Category::Occasion,
        Category::LowerThird,
        Category::Animated,
        Category::ThreeD,
        Category::Caption,
        Category::Custom,
    };
    return kAll;
}

std::string TextPresetCatalog::categoryName(TextPresetCategory category) {
    switch (category) {
        case Category::Style: return "Styles";
        case Category::Title: return "Titles";
        case Category::LowerThird: return "Lower Thirds";
        case Category::Animated: return "Animated";
        case Category::ThreeD: return "3D";
        case Category::Caption: return "Captions";
        case Category::Social: return "Social";
        case Category::Occasion: return "Occasions";
        case Category::Custom: break;
    }
    return "My Presets";
}

std::string makeTextPresetId(std::string_view name) {
    constexpr std::size_t kMaxSlugLength = 64;
    std::string out;
    for (const char ch : name) {
        if (out.size() >= kMaxSlugLength) {
            break;
        }
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
        } else if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else if (!out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? std::string("custom_text") : out;
}

float textCenterFromAlignedEdge(TextAlignment alignment,
                                float edgeX,
                                float normalizedWidth) noexcept {
    switch (alignment) {
        case TextAlignment::Left: return edgeX + normalizedWidth * 0.5f;
        case TextAlignment::Right: return edgeX - normalizedWidth * 0.5f;
        case TextAlignment::Center: break;
    }
    return edgeX;
}

float textAlignedEdgeFromCenter(TextAlignment alignment,
                                float centerX,
                                float normalizedWidth) noexcept {
    return textCenterFromAlignedEdge(alignment, centerX, -normalizedWidth);
}

Clip makeClipFromTextPreset(const TextPreset& preset,
                            ClipId id,
                            const RationalTime& start,
                            Rational sequenceFrameRate,
                            float normalizedWidth) {
    Clip clip;
    clip.id = std::move(id);
    clip.name = preset.name;
    clip.source = preset.source;
    clip.timelineStart = start;
    clip.duration = preset.duration.rescaledTo(sequenceFrameRate, RoundingMode::Nearest);
    if (clip.duration.value() < 1) {
        clip.duration = RationalTime{1, sequenceFrameRate};
    }
    clip.sourceIn = RationalTime{0, sequenceFrameRate};
    clip.animation = preset.animation;
    clip.transform.position.setStaticValue(
        Vec2{textCenterFromAlignedEdge(
                 preset.source.style.alignment, preset.position.x, normalizedWidth),
             preset.position.y});
    clip.transform.rotateXDegrees.setStaticValue(preset.tiltDegrees.x);
    clip.transform.rotateYDegrees.setStaticValue(preset.tiltDegrees.y);
    return clip;
}

Result<void> applyTextPresetToClip(const TextPreset& preset, Clip& clip) {
    auto* text = std::get_if<TextClipSource>(&clip.source);
    if (text == nullptr) {
        return Err(ErrorCode::InvalidArgument, "Text presets only apply to text clips");
    }
    text->style = preset.source.style;
    if (text->captionData.has_value()) {
        text->captionData->style = preset.source.style;
    }
    if (preset.category == TextPresetCategory::Style ||
        preset.category == TextPresetCategory::Caption) {
        return Result<void>::ok();
    }
    // The legacy per-text animation fields would play again if `animation` were empty
    text->inAnimation = {};
    text->outAnimation = {};
    text->loopAnimation = {};
    clip.animation = preset.animation;
    clip.transform.rotateXDegrees.setStaticValue(preset.tiltDegrees.x);
    clip.transform.rotateYDegrees.setStaticValue(preset.tiltDegrees.y);
    return Result<void>::ok();
}

Result<TextPreset> makeTextPresetFromClip(const Clip& clip,
                                          std::string_view name,
                                          float normalizedWidth) {
    constexpr std::string_view kSpace = " \t\r\n";
    const auto first = name.find_first_not_of(kSpace);
    if (first == std::string_view::npos) {
        return Err(ErrorCode::InvalidArgument, "Text preset name cannot be empty");
    }
    const std::string_view clean = name.substr(first, name.find_last_not_of(kSpace) - first + 1);
    const auto* text = std::get_if<TextClipSource>(&clip.source);
    if (text == nullptr) {
        return Err(ErrorCode::InvalidArgument, "Select a text clip to save it as a preset");
    }

    const RationalTime zero{0, clip.duration.rate()};
    TextPreset p;
    p.id = makeTextPresetId(clean);
    p.name = std::string(clean);
    p.category = TextPresetCategory::Custom;
    p.source = *text;
    p.source.captionData.reset(); // Word timings belong to one cue, not to the look
    p.animation = clip.animation;
    const Vec2 center = clip.transform.evaluatePosition(zero);
    p.position =
        Vec2{textAlignedEdgeFromCenter(text->style.alignment, center.x, normalizedWidth), center.y};
    p.tiltDegrees = Vec2{clip.transform.rotateXDegrees.evaluate(zero),
                         clip.transform.rotateYDegrees.evaluate(zero)};
    p.duration = clip.duration;
    return p;
}

} // namespace cutpro::core
