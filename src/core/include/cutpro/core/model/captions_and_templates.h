#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <string>
#include <vector>

namespace cutpro::core {

struct TimedWord {
    std::string text;
    RationalTime startOffset{0, Rational{1, 1}};
    RationalTime duration{0, Rational{1, 1}};
    float confidence = 1.0f;

    [[nodiscard]] friend bool operator==(const TimedWord&, const TimedWord&) noexcept = default;
};

struct CaptionStyle {
    std::string fontFamily = "Inter";
    float fontSize = 48.0f;
    ColorRGBA fillColor{1.0f, 1.0f, 1.0f, 1.0f};
    ColorRGBA highlightColor{1.0f, 0.85f, 0.1f, 1.0f};
    ColorRGBA strokeColor{0.0f, 0.0f, 0.0f, 1.0f};
    float strokeWidth = 2.0f;
    ColorRGBA backgroundColor{0.0f, 0.0f, 0.0f, 0.0f};
    std::string animationPresetId;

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

struct PlaceholderSlot {
    PlaceholderId id;
    std::string label;
    ClipId boundClipId;
    RationalTime targetDuration{0, Rational{1, 1}};
    Rational aspectRatioHint{16, 9};

    [[nodiscard]] friend bool operator==(const PlaceholderSlot&,
                                         const PlaceholderSlot&) noexcept = default;
};

struct TemplateManifest {
    bool isTemplate = false;
    std::string templateName;
    std::string author;
    std::string description;
    std::vector<PlaceholderSlot> placeholders;

    [[nodiscard]] friend bool operator==(const TemplateManifest&,
                                         const TemplateManifest&) noexcept = default;
};

} // namespace cutpro::core
