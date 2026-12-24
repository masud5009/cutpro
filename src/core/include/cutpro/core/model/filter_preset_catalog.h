#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/clip.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class FilterCategory : std::uint8_t {
    Cinematic = 0,
    Vibrant = 1,
    CoolAndRetro = 2,
    Utility = 3,
    Portrait = 4,
    Mono = 5,
    FoodAndTravel = 6,
};

struct FilterLookParams {
    float exposure = 0.0f;    // Stops (-2..+2)
    float contrast = 1.0f;    // Multiplier around 0.5 (0.5..2.0)
    float saturation = 1.0f;  // Multiplier (0.0 = grayscale .. 2.0)
    float vibrance = 0.0f;    // Selective low-sat boost (-1..+1)
    float temperature = 0.0f; // Warm/Cool shift (-1..+1)
    float tint = 0.0f;        // Magenta/Green shift (-1..+1)
    float fadeLift = 0.0f;    // Matte black lift (0..0.35)
    float vignette = 0.0f;    // Edge darkening (0..1)
    Vec3 shadowTint{0.0f, 0.0f, 0.0f};    // Additive shadow split-tone RGB
    Vec3 highlightTint{0.0f, 0.0f, 0.0f}; // Additive highlight split-tone RGB

    [[nodiscard]] friend bool operator==(const FilterLookParams&,
                                         const FilterLookParams&) noexcept = default;
};

struct FilterPresetSpec {
    std::string id;
    std::string displayName;
    FilterCategory category = FilterCategory::Cinematic;
    FilterLookParams look{};
};

struct EvaluatedClipFilter {
    std::string presetId;
    bool enabled = true;
    float intensity = 1.0f;
    FilterLookParams look{};
};

// Pure-C++20 catalog of 1-click visual filter presets & `Clip::effects` helper accessors.
class FilterPresetCatalog {
public:
    static constexpr std::string_view kFilterDefinitionId = "cutpro.filter";

    [[nodiscard]] static const std::vector<FilterPresetSpec>& builtInPresets();
    [[nodiscard]] static const FilterPresetSpec* findPreset(std::string_view presetId) noexcept;
    [[nodiscard]] static std::string categoryName(FilterCategory cat) noexcept;

    // Evaluates any active 1-click filter attached to `clip` at `clipLocalTime`.
    [[nodiscard]] static std::optional<EvaluatedClipFilter> evaluateClipFilter(
        const Clip& clip,
        const RationalTime& clipLocalTime);

    // Attaches or updates the 1-click filter `EffectInstance` on `clip` (`schemaVersion = 1` clean).
    static bool setOrUpdateClipFilter(Clip& clip,
                                      std::string_view presetId,
                                      float intensity,
                                      bool enabled = true);

    static bool removeClipFilter(Clip& clip);
};

} // namespace cutpro::core
