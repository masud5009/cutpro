#pragma once

#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

// A complete look for the Color tab: built in, or saved by the user (`.cpcolor`).
struct ColorPreset {
    std::string id;   // Filesystem-safe slug
    std::string name; // UTF-8 display name
    ColorGrade grade;

    [[nodiscard]] friend bool operator==(const ColorPreset&, const ColorPreset&) noexcept = default;
};

class ColorPresetCatalog {
public:
    [[nodiscard]] static const std::vector<ColorPreset>& builtInPresets();
    [[nodiscard]] static const ColorPreset* find(std::string_view id) noexcept;
};

// Lowercase ASCII slug with a `color_` prefix, so that no name turns into a reserved file name.
[[nodiscard]] std::string makeColorPresetId(std::string_view name);

// Captures `grade` as it looks at `localTime` of its clip: an animated LUT intensity becomes a fixed
// one, and a LUT that is switched off is left out. Fails on a blank name or a grade that changes
// nothing.
[[nodiscard]] Result<ColorPreset> makeColorPreset(const ColorGrade& grade,
                                                  std::string_view name,
                                                  const RationalTime& localTime);

// Every value within the limits of the Color tab, for grades that come from a file.
[[nodiscard]] ColorGrade clampColorGrade(ColorGrade grade);

} // namespace cutpro::core
