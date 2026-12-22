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

struct CaptionSegment {
    std::string fullText;
    std::vector<TimedWord> words;
    CaptionStyle style;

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
