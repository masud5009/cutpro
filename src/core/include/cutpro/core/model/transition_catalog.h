#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/effects.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class TransitionCategory : std::uint8_t {
    Basic = 0,
    Zoom,
    Slide,
    Spin,
    Blur,
    Glitch,
    Mask,
    Flash,
    Split,
    Camera,
    ThreeD,
    Motion,
    Custom,
};

// Progress remap applied on the CPU before the shader sees `u`. `Linear` is the identity, so
// projects saved before easing existed render exactly as they did.
enum class TransitionEasing : std::uint8_t {
    Linear = 0,
    EaseIn = 1,
    EaseOut = 2,
    EaseInOut = 3,
    Bounce = 4,
};

struct TransitionSpec {
    std::string id;          // Short slug, e.g. "cross_dissolve"
    std::string canonicalId; // "cutpro.transition.cross_dissolve"
    std::string displayName;
    TransitionCategory category = TransitionCategory::Basic;
    // Matches `mode` in `transition.frag` (`0..21`) or `transition_advanced.frag` (`22..32`)
    int shaderMode = 0;
    RationalTime defaultDuration{15, Rational{30, 1}}; // 0.5s default
    bool supportsSingleClip = true;
    float defaultSoftness = 0.06f;
    float defaultBlurRadius = 0.035f;
    float defaultZoomFactor = 1.6f;
    float defaultDirectionAngle = 0.0f; // Degrees: 0 = right, 90 = down (screen space)

    // Which parameters the shader mode reads (drives Inspector control visibility). An empty
    // label means the mode ignores that parameter.
    bool usesSoftness = false;
    bool usesDirection = false;
    std::string blurLabel;
    std::string zoomLabel;
    std::string invertLabel;
    bool usesLumaMatte = false;
    std::string keywords; // Space-separated search keywords
};

// Pure-C++20 catalog of built-in GPU transitions & parameter helpers.
class TransitionCatalog {
public:
    // Modes at or above this value live in `transition_advanced.frag`.
    static constexpr int kFirstAdvancedShaderMode = 22;
    static constexpr int kLastShaderMode = 32;

    static constexpr float kMaxSoftness = 0.5f;
    static constexpr float kMaxBlurRadius = 0.25f;
    static constexpr float kMinZoomFactor = 1.01f;
    static constexpr float kMaxZoomFactor = 4.0f;

    [[nodiscard]] static const std::vector<TransitionSpec>& builtInTransitions();

    // Resolves either short slug ("wipe_left") or canonical ("cutpro.transition.wipe_left").
    [[nodiscard]] static const TransitionSpec* findTransition(std::string_view idOrShaderId) noexcept;

    [[nodiscard]] static std::string categoryName(TransitionCategory cat);
    [[nodiscard]] static const std::vector<TransitionCategory>& allCategories();

    // Filters by category name (`""` / `"All"` = every category) and by a case-insensitive query
    // whose whitespace-separated tokens must all match name, id, category or keywords.
    [[nodiscard]] static std::vector<const TransitionSpec*> filterTransitions(
        std::string_view categoryFilter,
        std::string_view searchQuery = {});
    [[nodiscard]] static bool matchesFilter(std::string_view categoryNameText,
                                            std::string_view haystack,
                                            std::string_view categoryFilter,
                                            std::string_view searchQuery);

    [[nodiscard]] static constexpr bool isAdvancedShaderMode(int mode) noexcept {
        return mode >= kFirstAdvancedShaderMode;
    }

    // Resets `tr` to `spec`'s defaults. Optional parameters left over from the previous type
    // (easing, tint, invert, preset name, matte path) are removed; the matte path is kept when
    // `spec` also reads a luma matte.
    static void applyDefaultParameters(Transition& tr, const TransitionSpec& spec);

    [[nodiscard]] static float readSoftness(const Transition& tr, float fallback = 0.06f);
    [[nodiscard]] static float readBlurRadius(const Transition& tr, float fallback = 0.035f);
    [[nodiscard]] static float readZoomFactor(const Transition& tr, float fallback = 1.6f);
    [[nodiscard]] static float readDirectionAngle(const Transition& tr, float fallback = 0.0f);
    [[nodiscard]] static TransitionEasing readEasing(const Transition& tr);
    // `rgb` = tint, `a` = strength. Strength 0 (the default) leaves the picture untouched.
    [[nodiscard]] static ColorRGBA readColorTint(const Transition& tr);
    [[nodiscard]] static bool readInvert(const Transition& tr);
    [[nodiscard]] static std::string readLumaMattePath(const Transition& tr); // UTF-8
    [[nodiscard]] static std::string readPresetName(const Transition& tr);

    static void writeSoftness(Transition& tr, float softness);
    static void writeBlurRadius(Transition& tr, float radius);
    static void writeZoomFactor(Transition& tr, float zoom);
    static void writeDirectionAngle(Transition& tr, float degrees);
    static void writeEasing(Transition& tr, TransitionEasing easing);
    static void writeColorTint(Transition& tr, const ColorRGBA& tint);
    static void writeInvert(Transition& tr, bool invert);
    static void writeLumaMattePath(Transition& tr, std::string utf8Path); // Empty = remove
    static void writePresetName(Transition& tr, std::string name);        // Empty = remove

    // Preset name when `tr` came from a `.cptran`, else the catalog display name.
    [[nodiscard]] static std::string displayNameFor(const Transition& tr);

    // Maps `[0, 1]` onto `[0, 1]` with exact endpoints; non-finite input yields 0.
    [[nodiscard]] static float applyEasing(TransitionEasing easing, float u) noexcept;
    [[nodiscard]] static const char* easingName(TransitionEasing easing) noexcept;
    [[nodiscard]] static std::optional<TransitionEasing> parseEasing(std::string_view name) noexcept;
};

} // namespace cutpro::core
