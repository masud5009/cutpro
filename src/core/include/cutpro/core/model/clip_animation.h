#pragma once

#include <cutpro/core/time/rational_time.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace cutpro::core {

// Universal Entry (`In`) & Exit (`Out`) animation presets supported across Video, Image, Sticker,
// Nested Sequence, and Text clips (`0..7` match legacy `TextInOutAnimationType` 1:1).
enum class ClipInOutAnimationType : std::uint8_t {
    None = 0,
    Fade = 1,
    SlideLeft = 2,
    SlideRight = 3,
    SlideUp = 4,
    SlideDown = 5,
    PopZoom = 6,
    Typewriter = 7, // Character-reveal for TextClipSource (falls back to Fade on non-text layers)
    ZoomIn = 8,
    ZoomOut = 9,
    BounceIn = 10,
    BounceOut = 11,
    SpinIn = 12,
    SpinOut = 13,
    Flip3D = 14,
    Swing = 15,
    KenBurnsZoomIn = 16,
    KenBurnsPanLeft = 17,
    KenBurnsPanRight = 18,
};

// Universal Combo, Continuous Loop, Camera Movement & 3D Zoom presets (`0..3` match legacy
// `TextLoopAnimationType` 1:1).
enum class ClipComboAnimationType : std::uint8_t {
    None = 0,
    Pulse = 1,
    Float = 2,
    GentleShake = 3,
    BounceLoop = 4,
    CameraSway = 5,
    WhipPanPulse = 6,
    CrashZoom = 7,
    DollyZoom = 8,
    TiltRollDrift = 9,
    Spin3D = 10,
    KenBurnsSlow = 11,
    Zoom3DIn = 12,
    Zoom3DOut = 13,
};

struct ClipInOutAnimation {
    ClipInOutAnimationType type = ClipInOutAnimationType::None;
    RationalTime duration{15, Rational{30, 1}}; // 0.5s default
    float intensity = 1.0f;                     // [0.0 .. 1.0]

    [[nodiscard]] friend bool operator==(const ClipInOutAnimation&,
                                         const ClipInOutAnimation&) noexcept = default;
};

struct ClipComboAnimation {
    ClipComboAnimationType type = ClipComboAnimationType::None;
    RationalTime cycleDuration{45, Rational{30, 1}}; // 1.5s default cycle
    float intensity = 1.0f;                          // [0.0 .. 1.0]

    [[nodiscard]] friend bool operator==(const ClipComboAnimation&,
                                         const ClipComboAnimation&) noexcept = default;
};

struct ClipAnimationSettings {
    ClipInOutAnimation inAnimation{};
    ClipInOutAnimation outAnimation{};
    ClipComboAnimation comboAnimation{};

    [[nodiscard]] bool isIdentity() const noexcept {
        return (inAnimation.type == ClipInOutAnimationType::None || inAnimation.intensity <= 0.0f) &&
               (outAnimation.type == ClipInOutAnimationType::None ||
                outAnimation.intensity <= 0.0f) &&
               (comboAnimation.type == ClipComboAnimationType::None ||
                comboAnimation.intensity <= 0.0f);
    }

    [[nodiscard]] friend bool operator==(const ClipAnimationSettings&,
                                         const ClipAnimationSettings&) noexcept = default;
};

} // namespace cutpro::core
