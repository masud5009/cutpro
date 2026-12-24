#pragma once

#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/clip_animation.h>
#include <cutpro/core/time/rational_time.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

struct ClipInOutPresetSpec {
    ClipInOutAnimationType type = ClipInOutAnimationType::None;
    std::string id;
    std::string displayName;
    std::string category; // "Basic", "Spring & Motion", "3D & Cinema"
    bool textOnly = false;
    bool recommendedForIn = true;
    bool recommendedForOut = true;
};

struct ClipComboPresetSpec {
    ClipComboAnimationType type = ClipComboAnimationType::None;
    std::string id;
    std::string displayName;
    std::string category; // "Loop", "Camera", "3D Motion"
};

struct EvaluatedClipAnimation {
    float opacityMultiplier = 1.0f;
    float offsetX = 0.0f;          // Normalized canvas offset
    float offsetY = 0.0f;          // Normalized canvas offset
    float scaleMultiplier = 1.0f;  // Uniform scale multiplier
    float rotationDeltaDeg = 0.0f; // 2D Z-roll delta (degrees)
    float rotateXDeltaDeg = 0.0f;  // 3D pitch delta (degrees)
    float rotateYDeltaDeg = 0.0f;  // 3D yaw delta (degrees)
    float zDepthDelta = 0.0f;      // Normalized camera Z depth delta
    float visibleCharRatio = 1.0f; // [0..1] for Text Typewriter reveal
    bool isZoom3DPreset = false;   // Enables subtle AI-matte foreground parallax boost

    [[nodiscard]] bool isIdentity() const noexcept {
        return std::abs(opacityMultiplier - 1.0f) <= 1e-5f && std::abs(offsetX) <= 1e-6f &&
               std::abs(offsetY) <= 1e-6f && std::abs(scaleMultiplier - 1.0f) <= 1e-5f &&
               std::abs(rotationDeltaDeg) <= 1e-4f && std::abs(rotateXDeltaDeg) <= 1e-4f &&
               std::abs(rotateYDeltaDeg) <= 1e-4f && std::abs(zDepthDelta) <= 1e-5f &&
               std::abs(visibleCharRatio - 1.0f) <= 1e-5f;
    }
};

// Pure deterministic catalog & evaluator for universal In/Out/Combo/Camera/3D clip animations.
class ClipAnimationEvaluator {
public:
    [[nodiscard]] static const std::vector<ClipInOutPresetSpec>& inOutPresets();
    [[nodiscard]] static const std::vector<ClipComboPresetSpec>& comboPresets();

    [[nodiscard]] static const char* toString(ClipInOutAnimationType type) noexcept;
    [[nodiscard]] static std::optional<ClipInOutAnimationType> parseInOutType(
        std::string_view id) noexcept;

    [[nodiscard]] static const char* toString(ClipComboAnimationType type) noexcept;
    [[nodiscard]] static std::optional<ClipComboAnimationType> parseComboType(
        std::string_view id) noexcept;

    // Under-damped spring curve `s(0) = 0`, overshoots `> 1.0` near `u ~ 0.35`, settles `s(1) = 1`.
    [[nodiscard]] static float evaluateSpringBounce01(float u) noexcept;

    // Evaluates explicit `settings` over `[0, clipDuration]` at `clipLocalTime`.
    [[nodiscard]] static EvaluatedClipAnimation evaluateSettings(
        const ClipAnimationSettings& settings,
        const RationalTime& clipLocalTime,
        const RationalTime& clipDuration,
        bool isTextClip = false) noexcept;

    // Evaluates `clip.animation` (automatically falling back to legacy `TextClipSource` animation
    // fields when `clip.animation.isIdentity()` so existing `schemaVersion = 1` titles render
    // identically!).
    [[nodiscard]] static EvaluatedClipAnimation evaluateForClip(
        const Clip& clip,
        const RationalTime& clipLocalTime) noexcept;
};

} // namespace cutpro::core
