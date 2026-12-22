#include <cutpro/core/model/speed_ramp_preset_catalog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace cutpro::core {

namespace {

const Rational kPresetMicroRate{1000000, 1};

constexpr std::array<SpeedRampPresetSpec, SpeedRampPresetCatalog::kPresetCount> kPresets = {{
    {"montage", "Montage", "Rhythmic multi-peak beat ramp (0.8x -> 3.2x -> 0.6x -> 3.5x)"},
    {"hero", "Hero", "Fast approach into dramatic 0.35x slow-motion hero moment, fast exit"},
    {"bullet", "Bullet", "Smooth cinematic bullet-time dip down to 0.25x"},
    {"jump_cut", "Jump Cut", "Crisp 4.5x whip-punch spike across the center"},
    {"flash_in", "Flash In", "Fast 4.0x whip-in decelerating smoothly into 1.0x"},
    {"flash_out", "Flash Out", "Smooth 1.0x start accelerating into a 4.0x whip-out"},
    {"ease_in_out", "Ease In-Out", "Smooth bell-shaped S-curve acceleration and deceleration"},
}};

[[nodiscard]] AnimatableProperty<double> makeSmoothCurveFromNodes(
    std::initializer_list<std::pair<double, double>> nodes) {
    AnimatableProperty<double> prop{1.0};
    std::vector<Keyframe<double>> kfs;
    kfs.reserve(nodes.size());
    for (const auto& [u, spd] : nodes) {
        const auto ticks =
            static_cast<std::int64_t>(std::llround(std::clamp(u, 0.0, 1.0) * 1000000.0));
        const double clampedSpd =
            std::clamp(spd, TimeRemap::kMinRampSpeed, TimeRemap::kMaxRampSpeed);
        kfs.push_back(Keyframe<double>{
            RationalTime{ticks, kPresetMicroRate},
            clampedSpd,
            InterpolationMode::Bezier,
            TangentMode::Smooth,
        });
    }
    if (!kfs.empty()) {
        prop.setStaticValue(kfs.front().value);
    }
    prop.setKeyframes(std::move(kfs));
    prop.recomputeSmoothTangents();
    return prop;
}

} // namespace

std::span<const SpeedRampPresetSpec, SpeedRampPresetCatalog::kPresetCount>
SpeedRampPresetCatalog::allPresets() noexcept {
    return std::span<const SpeedRampPresetSpec, kPresetCount>(kPresets);
}

const SpeedRampPresetSpec* SpeedRampPresetCatalog::findPreset(
    std::string_view presetId) noexcept {
    for (const auto& spec : kPresets) {
        if (spec.id == presetId) {
            return &spec;
        }
    }
    // Also accept PascalCase aliases (`JumpCut`, `FlashIn`, `FlashOut`, `EaseInOut`)
    if (presetId == "Montage") return &kPresets[0];
    if (presetId == "Hero") return &kPresets[1];
    if (presetId == "Bullet") return &kPresets[2];
    if (presetId == "JumpCut") return &kPresets[3];
    if (presetId == "FlashIn") return &kPresets[4];
    if (presetId == "FlashOut") return &kPresets[5];
    if (presetId == "EaseInOut") return &kPresets[6];
    return nullptr;
}

Result<AnimatableProperty<double>> SpeedRampPresetCatalog::buildSpeedCurve(
    std::string_view presetId) {
    const SpeedRampPresetSpec* spec = findPreset(presetId);
    if (spec == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Unknown SpeedRamp preset '" + std::string(presetId) + "'");
    }

    const std::string_view id = spec->id;
    if (id == "montage") {
        return makeSmoothCurveFromNodes(
            {{0.00, 0.80}, {0.28, 3.20}, {0.55, 0.60}, {0.82, 3.50}, {1.00, 1.00}});
    }
    if (id == "hero") {
        return makeSmoothCurveFromNodes(
            {{0.00, 2.80}, {0.30, 0.35}, {0.70, 0.35}, {1.00, 2.80}});
    }
    if (id == "bullet") {
        return makeSmoothCurveFromNodes({{0.00, 1.50}, {0.50, 0.25}, {1.00, 1.50}});
    }
    if (id == "jump_cut") {
        return makeSmoothCurveFromNodes(
            {{0.00, 0.90}, {0.38, 1.00}, {0.50, 4.50}, {0.62, 1.00}, {1.00, 0.90}});
    }
    if (id == "flash_in") {
        return makeSmoothCurveFromNodes({{0.00, 4.00}, {0.40, 1.30}, {1.00, 1.00}});
    }
    if (id == "flash_out") {
        return makeSmoothCurveFromNodes({{0.00, 1.00}, {0.60, 1.30}, {1.00, 4.00}});
    }
    // `ease_in_out`
    return makeSmoothCurveFromNodes({{0.00, 0.45}, {0.50, 2.20}, {1.00, 0.45}});
}

AnimatableProperty<double> SpeedRampPresetCatalog::buildFlatEditableCurve(double baseSpeed) {
    const double clamped =
        std::clamp(std::isfinite(baseSpeed) ? baseSpeed : 1.0,
                   TimeRemap::kMinRampSpeed,
                   TimeRemap::kMaxRampSpeed);
    return makeSmoothCurveFromNodes({{0.00, clamped}, {0.50, clamped}, {1.00, clamped}});
}

} // namespace cutpro::core
