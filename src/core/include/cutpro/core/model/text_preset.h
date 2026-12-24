#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class TextPresetCategory : std::uint8_t {
    Style = 0,      // Look only; applying one keeps the clip's animation
    Title = 1,
    LowerThird = 2,
    Animated = 3,
    ThreeD = 4,
    Caption = 5,
    Custom = 6,     // User library (`.cptext`)
    Social = 7,     // Hooks, calls to action and handles for short videos
    Occasion = 8,   // Weddings, birthdays, holidays and offers
};

// Everything needed to insert a finished title, or to restyle an existing one.
struct TextPreset {
    std::string id; // Filesystem-safe slug
    std::string name;
    TextPresetCategory category = TextPresetCategory::Title;
    TextClipSource source; // `text` is the sample wording
    ClipAnimationSettings animation{};
    // Normalized canvas offset from the center. `x` is where the text block's aligned edge sits:
    // its left edge for left-aligned text, its right edge for right-aligned text.
    Vec2 position{0.0f, 0.0f};
    Vec2 tiltDegrees{0.0f, 0.0f}; // Static 3D rotation around X and Y
    RationalTime duration{90, Rational{30, 1}};

    [[nodiscard]] friend bool operator==(const TextPreset&, const TextPreset&) noexcept = default;
};

class TextPresetCatalog {
public:
    [[nodiscard]] static const std::vector<TextPreset>& builtInPresets();
    [[nodiscard]] static const TextPreset* find(std::string_view id) noexcept;
    [[nodiscard]] static const std::vector<TextPresetCategory>& allCategories();
    [[nodiscard]] static std::string categoryName(TextPresetCategory category);
};

// Lowercase ASCII slug; names without any ASCII letters or digits become "custom_text".
[[nodiscard]] std::string makeTextPresetId(std::string_view name);

// Center x of a text block that is `normalizedWidth` wide and has its aligned edge at `edgeX`,
// and the inverse.
[[nodiscard]] float textCenterFromAlignedEdge(TextAlignment alignment,
                                              float edgeX,
                                              float normalizedWidth) noexcept;
[[nodiscard]] float textAlignedEdgeFromCenter(TextAlignment alignment,
                                              float centerX,
                                              float normalizedWidth) noexcept;

// New clip at `start` showing the sample text. `normalizedWidth` is the measured text width.
[[nodiscard]] Clip makeClipFromTextPreset(const TextPreset& preset,
                                          ClipId id,
                                          const RationalTime& start,
                                          Rational sequenceFrameRate,
                                          float normalizedWidth);

// Restyles a text clip and keeps its wording, timing and position. `Style` and `Caption` presets
// leave the whole-clip animation and tilt alone. Fails when `clip` is not a text clip.
[[nodiscard]] Result<void> applyTextPresetToClip(const TextPreset& preset, Clip& clip);

// Captures a text clip as a custom preset. Fails on a blank name or a clip that is not text.
[[nodiscard]] Result<TextPreset> makeTextPresetFromClip(const Clip& clip,
                                                        std::string_view name,
                                                        float normalizedWidth);

} // namespace cutpro::core
