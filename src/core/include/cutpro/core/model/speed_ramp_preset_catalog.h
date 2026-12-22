#pragma once

#include <cutpro/core/model/time_remap.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <span>
#include <string_view>

namespace cutpro::core {

struct SpeedRampPresetSpec {
    std::string_view id;
    std::string_view displayName;
    std::string_view description;
};

// Built-in variable Speed-Ramp presets (`Montage`, `Hero`, `Bullet`, `JumpCut`,
// `FlashIn`, `FlashOut`, `EaseInOut`) generating smooth, strictly positive (`0.1x..10.0x`)
// normalized speed curves on `[0, 1]`.
class SpeedRampPresetCatalog {
public:
    static constexpr std::size_t kPresetCount = 7U;

    [[nodiscard]] static std::span<const SpeedRampPresetSpec, kPresetCount> allPresets() noexcept;

    [[nodiscard]] static const SpeedRampPresetSpec* findPreset(std::string_view presetId) noexcept;

    [[nodiscard]] static Result<AnimatableProperty<double>> buildSpeedCurve(
        std::string_view presetId);

    // Builds a default 3-node flat `1.0x` editable speed-ramp curve when switching from Constant mode.
    [[nodiscard]] static AnimatableProperty<double> buildFlatEditableCurve(
        double baseSpeed = 1.0);
};

} // namespace cutpro::core
