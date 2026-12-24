#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cutpro::core {

enum class TextAlignment : std::uint8_t {
    Left = 0,
    Center = 1,
    Right = 2,
};

struct TextShadowStyle {
    bool enabled = false;
    ColorRGBA color{0.0f, 0.0f, 0.0f, 0.65f};
    float offsetX = 3.0f; // Reference 1080p pixels
    float offsetY = 3.0f; // Reference 1080p pixels
    float blurRadius = 6.0f;

    [[nodiscard]] friend bool operator==(const TextShadowStyle&,
                                         const TextShadowStyle&) noexcept = default;
};

struct TextBoxStyle {
    bool enabled = false;
    ColorRGBA color{0.0f, 0.0f, 0.0f, 0.65f};
    float paddingX = 20.0f;     // Reference 1080p pixels
    float paddingY = 12.0f;     // Reference 1080p pixels
    float cornerRadius = 12.0f; // Reference 1080p pixels

    [[nodiscard]] friend bool operator==(const TextBoxStyle&,
                                         const TextBoxStyle&) noexcept = default;
};

// Second contour drawn outside the glyph stroke (double-outline looks).
struct TextOutlineStyle {
    static constexpr float kMaxWidth = 30.0f;

    bool enabled = false;
    ColorRGBA color{1.0f, 0.85f, 0.10f, 1.0f}; // Visible around white text and black strokes
    float width = 5.0f; // Reference 1080p pixels, added on top of the stroke width

    [[nodiscard]] friend bool operator==(const TextOutlineStyle&,
                                         const TextOutlineStyle&) noexcept = default;
};

// Linear fill from `CaptionStyle::fillColor` to `endColor` across the text block.
struct TextGradientStyle {
    bool enabled = false;
    ColorRGBA endColor{1.0f, 0.55f, 0.10f, 1.0f};
    float angleDegrees = 90.0f; // 0 = left to right, 90 = top to bottom

    [[nodiscard]] friend bool operator==(const TextGradientStyle&,
                                         const TextGradientStyle&) noexcept = default;
};

// 3D block letters: the glyph silhouette is extruded along `angleDegrees` and the face is beveled.
struct TextExtrusionStyle {
    static constexpr float kMaxDepth = 60.0f;

    bool enabled = false;
    ColorRGBA color{0.16f, 0.18f, 0.26f, 1.0f};
    float depth = 14.0f;        // Reference 1080p pixels
    float angleDegrees = 60.0f; // Direction the sides recede: 0 = right, 90 = down
    float bevel = 0.4f;         // [0.0 .. 1.0] lit / shaded edge strength

    [[nodiscard]] friend bool operator==(const TextExtrusionStyle&,
                                         const TextExtrusionStyle&) noexcept = default;
};

// Styling of every line after the first one, so a "Name\nRole" lower third stays a single clip.
struct TextSecondaryLineStyle {
    static constexpr float kMinSizeScale = 0.2f;
    static constexpr float kMaxSizeScale = 2.0f;

    bool enabled = false;
    ColorRGBA color{0.80f, 0.84f, 0.92f, 1.0f};
    float sizeScale = 0.55f; // Relative to `CaptionStyle::fontSize`
    bool bold = false;
    float letterSpacing = 0.0f; // Reference 1080p pixels

    [[nodiscard]] friend bool operator==(const TextSecondaryLineStyle&,
                                         const TextSecondaryLineStyle&) noexcept = default;
};

// Look of the words marked as keywords (`TimedWord::emphasized`).
struct TextKeywordStyle {
    static constexpr float kMinSizeScale = 1.0f;
    static constexpr float kMaxSizeScale = 1.6f;

    bool enabled = true;
    ColorRGBA color{1.0f, 0.42f, 0.36f, 1.0f};
    float sizeScale = 1.0f; // Relative to the rest of the caption

    [[nodiscard]] friend bool operator==(const TextKeywordStyle&,
                                         const TextKeywordStyle&) noexcept = default;
};

enum class TextAccentType : std::uint8_t {
    None = 0,
    LeftBar = 1,
    Underline = 2,
    Overline = 3,
    Frame = 4,
};

// Solid bar or frame drawn around the text (or around its background box when that is enabled).
struct TextAccentStyle {
    static constexpr float kMaxThickness = 40.0f;
    static constexpr float kMaxGap = 80.0f;

    TextAccentType type = TextAccentType::None;
    ColorRGBA color{0.15f, 0.45f, 1.0f, 1.0f};
    float thickness = 6.0f; // Reference 1080p pixels
    float gap = 14.0f;      // Reference 1080p pixels

    [[nodiscard]] friend bool operator==(const TextAccentStyle&,
                                         const TextAccentStyle&) noexcept = default;
};

enum class TextUnitAnimationType : std::uint8_t {
    None = 0,
    Typewriter = 1, // Hard reveal, one unit at a time, without the text re-flowing
    Fade = 2,
    Rise = 3,
    Drop = 4,
    Slide = 5,
    Pop = 6,
    Spin = 7,
    Wave = 8,      // Continuous
    Highlight = 9, // `highlightColor` (and pill) sweeps word by word
};

enum class TextAnimationUnit : std::uint8_t {
    Character = 0,
    Word = 1,
    Line = 2,
};

// Letter / word / line animation inside one text clip, independent of the whole-clip In / Out /
// Combo animation. Caption cues with word timings animate each word when it is spoken.
struct TextUnitAnimation {
    TextUnitAnimationType type = TextUnitAnimationType::None;
    TextAnimationUnit unit = TextAnimationUnit::Word;
    RationalTime duration{30, Rational{30, 1}}; // Full reveal of all units; cycle length for Wave
    float intensity = 1.0f;                     // [0.0 .. 1.0] movement amount
    bool animateOut = false;                    // Mirror the reveal at the end of the clip
    bool showCursor = false;                    // Typewriter only

    [[nodiscard]] friend bool operator==(const TextUnitAnimation&,
                                         const TextUnitAnimation&) noexcept = default;
};

enum class TextInOutAnimationType : std::uint8_t {
    None = 0,
    Fade = 1,
    SlideLeft = 2,
    SlideRight = 3,
    SlideUp = 4,
    SlideDown = 5,
    PopZoom = 6,
    Typewriter = 7,
};

enum class TextLoopAnimationType : std::uint8_t {
    None = 0,
    Pulse = 1,
    Float = 2,
    GentleShake = 3,
};

struct TextInOutAnimation {
    TextInOutAnimationType type = TextInOutAnimationType::None;
    RationalTime duration{15, Rational{30, 1}}; // 0.5s default

    [[nodiscard]] friend bool operator==(const TextInOutAnimation&,
                                         const TextInOutAnimation&) noexcept = default;
};

struct TextLoopAnimation {
    TextLoopAnimationType type = TextLoopAnimationType::None;
    RationalTime cycleDuration{45, Rational{30, 1}}; // 1.5s default cycle

    [[nodiscard]] friend bool operator==(const TextLoopAnimation&,
                                         const TextLoopAnimation&) noexcept = default;
};

struct TimedWord {
    std::string text;
    RationalTime startOffset{0, Rational{1, 1}};
    RationalTime duration{0, Rational{1, 1}};
    float confidence = 1.0f;
    bool emphasized = false; // Keyword, drawn with `CaptionStyle::keyword`

    [[nodiscard]] friend bool operator==(const TimedWord&, const TimedWord&) noexcept = default;
};

struct CaptionStyle {
    std::string fontFamily = "Segoe UI";
    float fontSize = 56.0f; // Pixels relative to 1080p reference sequence height
    ColorRGBA fillColor{1.0f, 1.0f, 1.0f, 1.0f};
    ColorRGBA highlightColor{1.0f, 0.85f, 0.1f, 1.0f};
    ColorRGBA strokeColor{0.0f, 0.0f, 0.0f, 1.0f};
    float strokeWidth = 2.5f; // Reference 1080p pixels
    ColorRGBA backgroundColor{0.0f, 0.0f, 0.0f, 0.0f};
    std::string animationPresetId;

    // Rich Typography & Styling Extensions (Step 2.1 — backward-compatible defaults in schema v1)
    bool bold = false;
    bool italic = false;
    TextAlignment alignment = TextAlignment::Center;
    float letterSpacing = 0.0f; // Reference 1080p pixels
    float lineHeight = 1.2f;    // Multiplier (e.g. 1.0 .. 2.5)
    bool strokeEnabled = true;
    TextShadowStyle shadow{};
    TextBoxStyle backgroundBox{};

    // CapCut-style active word-level highlight extensions (Step 3.1 — defaulted for schema v1)
    bool wordHighlightEnabled = false;
    bool wordHighlightPillEnabled = false;
    ColorRGBA wordHighlightPillColor{0.15f, 0.35f, 0.95f, 0.88f};

    // Title design extensions (all off by default; written to JSON only when changed)
    TextOutlineStyle outline{};
    TextGradientStyle gradient{};
    TextExtrusionStyle extrusion{};
    TextSecondaryLineStyle secondaryLine{};
    TextAccentStyle accent{};
    TextUnitAnimation unitAnimation{};

    // Caption extensions (written to JSON only when changed)
    TextKeywordStyle keyword{};
    TextSecondaryLineStyle translationLine{true, ColorRGBA{0.80f, 0.84f, 0.92f, 1.0f}, 0.72f, false, 0.0f};

    [[nodiscard]] static CaptionStyle defaultAutoCaptionStyle() noexcept {
        CaptionStyle st;
        st.fontFamily = "Segoe UI";
        st.fontSize = 52.0f;
        st.bold = true;
        st.fillColor = ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
        st.highlightColor = ColorRGBA{1.0f, 0.85f, 0.10f, 1.0f};
        st.strokeEnabled = true;
        st.strokeColor = ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f};
        st.strokeWidth = 3.0f;
        st.shadow = TextShadowStyle{true, ColorRGBA{0.0f, 0.0f, 0.0f, 0.72f}, 2.0f, 3.0f, 5.0f};
        st.wordHighlightEnabled = true;
        st.wordHighlightPillEnabled = true;
        st.wordHighlightPillColor = ColorRGBA{0.15f, 0.35f, 0.95f, 0.88f};
        return st;
    }

    [[nodiscard]] friend bool operator==(const CaptionStyle&,
                                         const CaptionStyle&) noexcept = default;
};

// Which languages of a translated caption are shown.
enum class CaptionLanguages : std::uint8_t {
    Both = 0, // The translation goes below the original
    Original = 1,
    Translation = 2,
};

struct CaptionSegment {
    std::string fullText;
    std::vector<TimedWord> words; // Of `fullText`
    CaptionStyle style;
    std::string translation; // Empty: not translated
    CaptionLanguages languages = CaptionLanguages::Both;

    [[nodiscard]] friend bool operator==(const CaptionSegment&,
                                         const CaptionSegment&) noexcept = default;
};

enum class PlaceholderMediaType : std::uint8_t {
    Any = 0,
    Video = 1,
    Audio = 2,
    Image = 3,
};

enum class PlaceholderDurationPolicy : std::uint8_t {
    TrimToSlot = 0,     // Keeps exact slot timeline duration & speed; warns if new media is shorter
    FitSpeedToSlot = 1, // Adjusts constant TimeRemap speed (0.1x..100x) so new media fits slot
};

struct PlaceholderSlot {
    PlaceholderId id;
    std::string label;
    ClipId boundClipId;
    RationalTime targetDuration{0, Rational{1, 1}};
    Rational aspectRatioHint{16, 9};

    // Extended template slot metadata (Step 2.4 — defaulted for schema v1 compatibility)
    std::vector<ClipId> linkedClipIds{};
    PlaceholderMediaType expectedMediaType = PlaceholderMediaType::Video;
    std::string hint{};
    bool filled = false;
    // Part of the canvas that the media fills, cropped where its shape differs. Without it new media
    // keeps the transform of the clip it replaces.
    std::optional<RectF> frame{};

    [[nodiscard]] friend bool operator==(const PlaceholderSlot&,
                                         const PlaceholderSlot&) noexcept = default;
};

struct TemplateManifest {
    bool isTemplate = false;
    std::string templateName;
    std::string author;
    std::string description;
    std::vector<PlaceholderSlot> placeholders;

    // Extended package metadata (Step 2.4 — defaulted for schema v1 compatibility)
    std::string templateId;
    std::string category = "Social";
    std::string aspectLabel = "16:9";
    std::vector<std::string> tags{};
    RationalTime totalDuration{0, Rational{30, 1}};
    std::string previewHint{};
    std::string musicId{}; // Item of the built-in sound library that suits the template

    [[nodiscard]] const PlaceholderSlot* findSlot(const PlaceholderId& slotId) const noexcept {
        for (const PlaceholderSlot& s : placeholders) {
            if (s.id == slotId) {
                return &s;
            }
        }
        return nullptr;
    }

    [[nodiscard]] const PlaceholderSlot* findSlotForClip(const ClipId& clipId) const noexcept {
        if (clipId.empty()) {
            return nullptr;
        }
        for (const PlaceholderSlot& s : placeholders) {
            if (s.boundClipId == clipId) {
                return &s;
            }
            for (const ClipId& linked : s.linkedClipIds) {
                if (linked == clipId) {
                    return &s;
                }
            }
        }
        return nullptr;
    }

    [[nodiscard]] friend bool operator==(const TemplateManifest&,
                                         const TemplateManifest&) noexcept = default;
};

} // namespace cutpro::core
