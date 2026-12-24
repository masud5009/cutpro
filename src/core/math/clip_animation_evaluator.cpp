#include <cutpro/core/math/clip_animation_evaluator.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <variant>

namespace cutpro::core {

namespace {

[[nodiscard]] float easeOutCubic(float u) noexcept {
    const float inv = 1.0f - std::clamp(u, 0.0f, 1.0f);
    return 1.0f - inv * inv * inv;
}

[[nodiscard]] float easeInCubic(float u) noexcept {
    const float c = std::clamp(u, 0.0f, 1.0f);
    return c * c * c;
}

[[nodiscard]] float easeInOutSine(float u) noexcept {
    const float c = std::clamp(u, 0.0f, 1.0f);
    return 0.5f * (1.0f - std::cos(c * std::numbers::pi_v<float>));
}

[[nodiscard]] float easeOutBack(float u) noexcept {
    const float c = std::clamp(u, 0.0f, 1.0f);
    constexpr float kOvershoot = 1.70158f;
    const float m = c - 1.0f;
    return 1.0f + (kOvershoot + 1.0f) * m * m * m + kOvershoot * m * m;
}

void applyInOutSlot(ClipInOutAnimationType type,
                    float progress01,
                    float intensity,
                    bool isExit,
                    bool isTextClip,
                    EvaluatedClipAnimation& ioAnim) noexcept {
    const float inten = std::clamp(intensity, 0.0f, 1.0f);
    if (inten <= 0.0f || type == ClipInOutAnimationType::None) {
        return;
    }

    const float u = std::clamp(progress01, 0.0f, 1.0f);
    const float enterT = isExit ? (1.0f - easeInCubic(u)) : easeOutCubic(u);
    const float awayAmount = (1.0f - enterT) * inten;
    const float fadeFactor = 1.0f - inten * (1.0f - enterT);
    const float exitSign = isExit ? -1.0f : 1.0f;

    switch (type) {
        case ClipInOutAnimationType::Fade:
            ioAnim.opacityMultiplier *= fadeFactor;
            break;

        case ClipInOutAnimationType::SlideLeft:
            ioAnim.offsetX += exitSign * 0.24f * awayAmount;
            ioAnim.opacityMultiplier *= fadeFactor;
            break;

        case ClipInOutAnimationType::SlideRight:
            ioAnim.offsetX += -exitSign * 0.24f * awayAmount;
            ioAnim.opacityMultiplier *= fadeFactor;
            break;

        case ClipInOutAnimationType::SlideUp:
            ioAnim.offsetY += exitSign * 0.20f * awayAmount;
            ioAnim.opacityMultiplier *= fadeFactor;
            break;

        case ClipInOutAnimationType::SlideDown:
            ioAnim.offsetY += -exitSign * 0.20f * awayAmount;
            ioAnim.opacityMultiplier *= fadeFactor;
            break;

        case ClipInOutAnimationType::PopZoom:
            if (!isExit) {
                const float popRaw = std::max(0.05f, 0.15f + 0.85f * easeOutBack(u));
                ioAnim.scaleMultiplier *= (1.0f + (popRaw - 1.0f) * inten);
                const float opIn = std::clamp(u * 2.2f, 0.0f, 1.0f);
                ioAnim.opacityMultiplier *= (1.0f - inten * (1.0f - opIn));
            } else {
                const float shrink = std::max(0.05f, 1.0f - 0.80f * easeInCubic(u) * inten);
                ioAnim.scaleMultiplier *= shrink;
                ioAnim.opacityMultiplier *= (1.0f - inten * easeInCubic(u));
            }
            break;

        case ClipInOutAnimationType::Typewriter: {
            if (isTextClip) {
                const float lin = isExit ? (1.0f - u) : u;
                const float ratio = 1.0f - inten * (1.0f - lin);
                ioAnim.visibleCharRatio = std::min(ioAnim.visibleCharRatio, ratio);
            } else {
                ioAnim.opacityMultiplier *= fadeFactor;
            }
            break;
        }

        case ClipInOutAnimationType::ZoomIn:
            if (!isExit) {
                const float s = 1.0f - 0.55f * (1.0f - easeOutCubic(u)) * inten;
                ioAnim.scaleMultiplier *= std::max(0.05f, s);
                ioAnim.opacityMultiplier *= fadeFactor;
            } else {
                const float s = 1.0f + 0.45f * easeInCubic(u) * inten;
                ioAnim.scaleMultiplier *= s;
                ioAnim.opacityMultiplier *= (1.0f - inten * easeInCubic(u));
            }
            break;

        case ClipInOutAnimationType::ZoomOut:
            if (!isExit) {
                const float s = 1.0f + 0.48f * (1.0f - easeOutCubic(u)) * inten;
                ioAnim.scaleMultiplier *= s;
                ioAnim.opacityMultiplier *= fadeFactor;
            } else {
                const float s = 1.0f - 0.58f * easeInCubic(u) * inten;
                ioAnim.scaleMultiplier *= std::max(0.05f, s);
                ioAnim.opacityMultiplier *= (1.0f - inten * easeInCubic(u));
            }
            break;

        case ClipInOutAnimationType::BounceIn: {
            const float b = isExit
                                ? (1.0f - ClipAnimationEvaluator::evaluateSpringBounce01(1.0f - u))
                                : ClipAnimationEvaluator::evaluateSpringBounce01(u);
            if (!isExit) {
                const float sc = 1.0f + ((0.22f + 0.78f * b) - 1.0f) * inten;
                ioAnim.scaleMultiplier *= std::max(0.05f, sc);
                ioAnim.offsetY += -0.18f * (1.0f - b) * inten;
                const float op = std::clamp(u * 3.0f, 0.0f, 1.0f);
                ioAnim.opacityMultiplier *= (1.0f - inten * (1.0f - op));
            } else {
                ioAnim.scaleMultiplier *= std::max(0.05f, 1.0f - 0.75f * easeInCubic(u) * inten);
                ioAnim.offsetY += 0.18f * easeInCubic(u) * inten;
                ioAnim.opacityMultiplier *= (1.0f - inten * easeInCubic(u));
            }
            break;
        }

        case ClipInOutAnimationType::BounceOut: {
            if (!isExit) {
                // Used on In: bouncy upward hop settling cleanly at u = 1.0
                const float s = ClipAnimationEvaluator::evaluateSpringBounce01(u);
                ioAnim.scaleMultiplier *= std::max(0.05f, 1.0f + ((0.30f + 0.70f * s) - 1.0f) * inten);
                ioAnim.offsetY += 0.18f * (1.0f - s) * inten;
                ioAnim.opacityMultiplier *= (1.0f - inten * (1.0f - std::clamp(u * 2.8f, 0.0f, 1.0f)));
            } else {
                // True anticipation pop (`u ~ 0.22` -> scale > 1.08, offsetY < 0) then fast drop out!
                float scaleDelta = 0.0f;
                float yDelta = 0.0f;
                if (u < 0.32f) {
                    const float p = std::sin((u / 0.32f) * std::numbers::pi_v<float>);
                    scaleDelta = 0.12f * p * inten;
                    yDelta = -0.045f * p * inten;
                } else {
                    const float q = (u - 0.32f) / 0.68f;
                    const float eq = q * q;
                    scaleDelta = -0.82f * eq * inten;
                    yDelta = 0.24f * eq * inten;
                }
                ioAnim.scaleMultiplier *= std::max(0.05f, 1.0f + scaleDelta);
                ioAnim.offsetY += yDelta;
                const float fadeOut = (u < 0.45f) ? 1.0f : (1.0f - easeInCubic((u - 0.45f) / 0.55f));
                ioAnim.opacityMultiplier *= (1.0f - inten * (1.0f - fadeOut));
            }
            break;
        }

        case ClipInOutAnimationType::SpinIn: {
            const float rem = isExit ? easeInCubic(u) : (1.0f - easeOutBack(u));
            ioAnim.rotationDeltaDeg += (isExit ? 180.0f : -180.0f) * rem * inten;
            const float sc = isExit ? (1.0f - 0.72f * easeInCubic(u) * inten)
                                    : (1.0f - 0.72f * (1.0f - easeOutCubic(u)) * inten);
            ioAnim.scaleMultiplier *= std::max(0.05f, sc);
            ioAnim.opacityMultiplier *= fadeFactor;
            break;
        }

        case ClipInOutAnimationType::SpinOut: {
            const float rem = isExit ? easeInCubic(u) : (1.0f - easeOutCubic(u));
            ioAnim.rotationDeltaDeg += (isExit ? 180.0f : 180.0f) * rem * inten;
            const float sc = 1.0f - 0.75f * rem * inten;
            ioAnim.scaleMultiplier *= std::max(0.05f, sc);
            ioAnim.opacityMultiplier *= fadeFactor;
            break;
        }

        case ClipInOutAnimationType::Flip3D: {
            if (!isExit) {
                const float b = easeOutBack(u);
                ioAnim.rotateYDeltaDeg += -86.0f * (1.0f - b) * inten;
                ioAnim.zDepthDelta += 0.18f * (1.0f - easeOutCubic(u)) * inten;
                const float op = std::clamp(u * 2.5f, 0.0f, 1.0f);
                ioAnim.opacityMultiplier *= (1.0f - inten * (1.0f - op));
            } else {
                const float e = easeInCubic(u);
                ioAnim.rotateYDeltaDeg += 86.0f * e * inten;
                ioAnim.zDepthDelta += 0.18f * e * inten;
                ioAnim.opacityMultiplier *= (1.0f - inten * e);
            }
            break;
        }

        case ClipInOutAnimationType::Swing: {
            const float t = isExit ? u : (1.0f - u);
            const float damp = t * t;
            const float osc = std::cos((1.0f - t) * 2.5f * std::numbers::pi_v<float>);
            ioAnim.rotationDeltaDeg += 22.0f * damp * osc * inten;
            ioAnim.rotateXDeltaDeg += -38.0f * damp * inten;
            ioAnim.opacityMultiplier *= fadeFactor;
            break;
        }

        case ClipInOutAnimationType::KenBurnsZoomIn: {
            const float k = isExit ? easeInOutSine(u) : (1.0f - easeInOutSine(u));
            ioAnim.scaleMultiplier *= (1.0f + 0.16f * k * inten);
            break;
        }

        case ClipInOutAnimationType::KenBurnsPanLeft: {
            const float k = isExit ? easeInOutSine(u) : (1.0f - easeInOutSine(u));
            ioAnim.scaleMultiplier *= (1.0f + 0.12f * inten);
            ioAnim.offsetX += exitSign * 0.055f * k * inten;
            break;
        }

        case ClipInOutAnimationType::KenBurnsPanRight: {
            const float k = isExit ? easeInOutSine(u) : (1.0f - easeInOutSine(u));
            ioAnim.scaleMultiplier *= (1.0f + 0.12f * inten);
            ioAnim.offsetX += -exitSign * 0.055f * k * inten;
            break;
        }

        case ClipInOutAnimationType::None:
        default:
            break;
    }
}

} // namespace

const std::vector<ClipInOutPresetSpec>& ClipAnimationEvaluator::inOutPresets() {
    static const std::vector<ClipInOutPresetSpec> kSpecs = {
        {ClipInOutAnimationType::None, "none", "None", "Basic", false, true, true},
        {ClipInOutAnimationType::Fade, "fade", "Fade", "Basic", false, true, true},
        {ClipInOutAnimationType::SlideLeft, "slide_left", "Slide Left", "Basic", false, true, true},
        {ClipInOutAnimationType::SlideRight, "slide_right", "Slide Right", "Basic", false, true, true},
        {ClipInOutAnimationType::SlideUp, "slide_up", "Slide Up", "Basic", false, true, true},
        {ClipInOutAnimationType::SlideDown, "slide_down", "Slide Down", "Basic", false, true, true},
        {ClipInOutAnimationType::PopZoom, "pop_zoom", "Pop Zoom", "Spring & Motion", false, true, true},
        {ClipInOutAnimationType::Typewriter, "typewriter", "Typewriter", "Basic", true, true, true},
        {ClipInOutAnimationType::ZoomIn, "zoom_in", "Zoom In", "Basic", false, true, true},
        {ClipInOutAnimationType::ZoomOut, "zoom_out", "Zoom Out", "Basic", false, true, true},
        {ClipInOutAnimationType::BounceIn, "bounce_in", "Bounce In", "Spring & Motion", false, true, false},
        {ClipInOutAnimationType::BounceOut, "bounce_out", "Bounce Out", "Spring & Motion", false, false, true},
        {ClipInOutAnimationType::SpinIn, "spin_in", "Spin In", "Spring & Motion", false, true, false},
        {ClipInOutAnimationType::SpinOut, "spin_out", "Spin Out", "Spring & Motion", false, false, true},
        {ClipInOutAnimationType::Flip3D, "flip_3d", "3D Flip", "3D & Cinema", false, true, true},
        {ClipInOutAnimationType::Swing, "swing", "Pendulum Swing", "Spring & Motion", false, true, true},
        {ClipInOutAnimationType::KenBurnsZoomIn, "ken_burns_zoom_in", "Ken Burns Zoom", "3D & Cinema", false, true, true},
        {ClipInOutAnimationType::KenBurnsPanLeft, "ken_burns_pan_left", "Ken Burns Pan L", "3D & Cinema", false, true, true},
        {ClipInOutAnimationType::KenBurnsPanRight, "ken_burns_pan_right", "Ken Burns Pan R", "3D & Cinema", false, true, true},
    };
    return kSpecs;
}

const std::vector<ClipComboPresetSpec>& ClipAnimationEvaluator::comboPresets() {
    static const std::vector<ClipComboPresetSpec> kSpecs = {
        {ClipComboAnimationType::None, "none", "None", "Loop"},
        {ClipComboAnimationType::Pulse, "pulse", "Pulse", "Loop"},
        {ClipComboAnimationType::Float, "float", "Gentle Float", "Loop"},
        {ClipComboAnimationType::GentleShake, "gentle_shake", "Gentle Shake", "Loop"},
        {ClipComboAnimationType::BounceLoop, "bounce_loop", "Bounce Loop", "Loop"},
        {ClipComboAnimationType::CameraSway, "camera_sway", "Camera Sway", "Camera"},
        {ClipComboAnimationType::WhipPanPulse, "whip_pan_pulse", "Whip Pan Pulse", "Camera"},
        {ClipComboAnimationType::CrashZoom, "crash_zoom", "Crash Zoom", "Camera"},
        {ClipComboAnimationType::DollyZoom, "dolly_zoom", "Dolly Zoom", "Camera"},
        {ClipComboAnimationType::TiltRollDrift, "tilt_roll_drift", "Tilt & Roll Drift", "Camera"},
        {ClipComboAnimationType::Spin3D, "spin_3d", "3D Spin", "3D Motion"},
        {ClipComboAnimationType::KenBurnsSlow, "ken_burns_slow", "Ken Burns Slow", "Camera"},
        {ClipComboAnimationType::Zoom3DIn, "zoom_3d_in", "3D Zoom In", "3D Motion"},
        {ClipComboAnimationType::Zoom3DOut, "zoom_3d_out", "3D Zoom Out", "3D Motion"},
    };
    return kSpecs;
}

const char* ClipAnimationEvaluator::toString(ClipInOutAnimationType type) noexcept {
    for (const auto& s : inOutPresets()) {
        if (s.type == type) {
            return s.id.c_str();
        }
    }
    return "none";
}

std::optional<ClipInOutAnimationType> ClipAnimationEvaluator::parseInOutType(
    std::string_view id) noexcept {
    for (const auto& s : inOutPresets()) {
        if (s.id == id) {
            return s.type;
        }
    }
    return std::nullopt;
}

const char* ClipAnimationEvaluator::toString(ClipComboAnimationType type) noexcept {
    for (const auto& s : comboPresets()) {
        if (s.type == type) {
            return s.id.c_str();
        }
    }
    return "none";
}

std::optional<ClipComboAnimationType> ClipAnimationEvaluator::parseComboType(
    std::string_view id) noexcept {
    for (const auto& s : comboPresets()) {
        if (s.id == id) {
            return s.type;
        }
    }
    return std::nullopt;
}

float ClipAnimationEvaluator::evaluateSpringBounce01(float u) noexcept {
    const float c = std::clamp(u, 0.0f, 1.0f);
    if (c <= 0.0f) {
        return 0.0f;
    }
    if (c >= 1.0f) {
        return 1.0f;
    }
    // Under-damped 2nd-order harmonic oscillator with smooth boundary pin at u = 1.0:
    // Peaks around u ~ 0.33 at ~1.135 (> 1.0 spring overshoot!) and settles smoothly to 1.0.
    const float decay = std::exp(-5.4f * c) * (1.0f - c * c * c);
    return 1.0f - decay * std::cos(3.0f * std::numbers::pi_v<float> * c);
}

EvaluatedClipAnimation ClipAnimationEvaluator::evaluateSettings(
    const ClipAnimationSettings& settings,
    const RationalTime& clipLocalTime,
    const RationalTime& clipDuration,
    bool isTextClip) noexcept {
    EvaluatedClipAnimation result{};
    if (settings.isIdentity()) {
        return result;
    }

    const double totalSec = std::max(0.0, clipDuration.toSecondsDouble());
    const double tSec = std::clamp(clipLocalTime.toSecondsDouble(), 0.0, totalSec);

    double inDurSec =
        (settings.inAnimation.type != ClipInOutAnimationType::None &&
         settings.inAnimation.intensity > 0.0f)
            ? std::max(0.0, settings.inAnimation.duration.toSecondsDouble())
            : 0.0;
    double outDurSec =
        (settings.outAnimation.type != ClipInOutAnimationType::None &&
         settings.outAnimation.intensity > 0.0f)
            ? std::max(0.0, settings.outAnimation.duration.toSecondsDouble())
            : 0.0;

    if (totalSec > 0.0 && (inDurSec + outDurSec) > totalSec) {
        const double scale = totalSec / (inDurSec + outDurSec);
        inDurSec *= scale;
        outDurSec *= scale;
    }

    if (inDurSec > 1e-5 && tSec < inDurSec) {
        const auto prog = static_cast<float>(tSec / inDurSec);
        applyInOutSlot(settings.inAnimation.type,
                       prog,
                       settings.inAnimation.intensity,
                       /*isExit=*/false,
                       isTextClip,
                       result);
    }

    if (outDurSec > 1e-5 && totalSec > 0.0 && tSec > (totalSec - outDurSec)) {
        const auto prog = static_cast<float>((tSec - (totalSec - outDurSec)) / outDurSec);
        applyInOutSlot(settings.outAnimation.type,
                       prog,
                       settings.outAnimation.intensity,
                       /*isExit=*/true,
                       isTextClip,
                       result);
    }

    const ClipComboAnimation& combo = settings.comboAnimation;
    const float comboInt = std::clamp(combo.intensity, 0.0f, 1.0f);
    if (combo.type != ClipComboAnimationType::None && comboInt > 0.0f) {
        const double cycleSec = std::max(0.1, combo.cycleDuration.toSecondsDouble());
        const float uCycle = static_cast<float>(std::fmod(tSec, cycleSec) / cycleSec);
        const float phase = uCycle * 2.0f * std::numbers::pi_v<float>;
        const float s = std::sin(phase);
        const float c = std::cos(phase);
        const float s2 = std::sin(2.0f * phase);
        const float clipU =
            (totalSec > 1e-5) ? static_cast<float>(std::clamp(tSec / totalSec, 0.0, 1.0)) : 0.0f;

        switch (combo.type) {
            case ClipComboAnimationType::Pulse:
                result.scaleMultiplier *= (1.0f + 0.06f * s * comboInt);
                break;

            case ClipComboAnimationType::Float:
                result.offsetY += -0.025f * s * comboInt;
                break;

            case ClipComboAnimationType::GentleShake:
                result.rotationDeltaDeg += 2.5f * s * comboInt;
                result.offsetX += 0.008f * s2 * comboInt;
                break;

            case ClipComboAnimationType::BounceLoop: {
                const float hop = std::abs(std::sin(uCycle * std::numbers::pi_v<float>));
                const float squash = std::exp(-hop * 8.0f) * 0.045f * comboInt;
                result.offsetY += -0.065f * hop * comboInt;
                result.scaleMultiplier *= (1.0f + 0.04f * hop * comboInt - squash);
                break;
            }

            case ClipComboAnimationType::CameraSway: {
                const float tF = static_cast<float>(tSec * (1.5 / cycleSec));
                result.scaleMultiplier *= (1.0f + 0.045f * comboInt);
                result.offsetX +=
                    (0.016f * std::sin(tF * 2.1f + 0.3f) + 0.007f * std::cos(tF * 3.7f)) *
                    comboInt;
                result.offsetY +=
                    (0.013f * std::cos(tF * 1.8f + 0.9f) + 0.006f * std::sin(tF * 3.1f)) *
                    comboInt;
                result.rotationDeltaDeg += 1.15f * std::sin(tF * 1.4f + 0.4f) * comboInt;
                break;
            }

            case ClipComboAnimationType::WhipPanPulse: {
                const float env = std::exp(-uCycle * 6.5f);
                result.offsetX += -0.14f * env * std::cos(uCycle * 7.0f) * comboInt;
                result.scaleMultiplier *= (1.0f + 0.09f * env * comboInt);
                break;
            }

            case ClipComboAnimationType::CrashZoom: {
                float zAmt = 0.0f;
                if (uCycle < 0.25f) {
                    zAmt = easeOutBack(uCycle / 0.25f);
                } else {
                    zAmt = 1.0f - easeInOutSine((uCycle - 0.25f) / 0.75f);
                }
                result.scaleMultiplier *= (1.0f + 0.32f * zAmt * comboInt);
                break;
            }

            case ClipComboAnimationType::DollyZoom: {
                const float wave = 0.5f * (1.0f - c); // 0 -> 1 -> 0
                result.scaleMultiplier *= (1.0f + 0.22f * wave * comboInt);
                result.zDepthDelta += 0.20f * wave * comboInt;
                result.rotateXDeltaDeg += 4.5f * s * comboInt;
                break;
            }

            case ClipComboAnimationType::TiltRollDrift: {
                result.rotateXDeltaDeg += 9.0f * s * comboInt;
                result.rotateYDeltaDeg += 12.0f * c * comboInt;
                result.rotationDeltaDeg += 2.2f * s2 * comboInt;
                break;
            }

            case ClipComboAnimationType::Spin3D: {
                result.rotateYDeltaDeg += (uCycle * 360.0f) * comboInt;
                break;
            }

            case ClipComboAnimationType::KenBurnsSlow: {
                const float k = easeInOutSine(clipU);
                result.scaleMultiplier *= (1.0f + 0.16f * k * comboInt);
                result.offsetX += (-0.025f + 0.050f * k) * comboInt;
                result.offsetY += (-0.012f + 0.024f * k) * comboInt;
                break;
            }

            case ClipComboAnimationType::Zoom3DIn: {
                const float k = easeInOutSine(clipU);
                result.isZoom3DPreset = true;
                result.scaleMultiplier *= (1.0f + 0.24f * k * comboInt);
                result.rotateYDeltaDeg += (-10.0f + 18.0f * k) * comboInt;
                result.rotateXDeltaDeg += (6.0f - 10.0f * k) * comboInt;
                result.zDepthDelta += -0.14f * k * comboInt;
                break;
            }

            case ClipComboAnimationType::Zoom3DOut: {
                const float k = 1.0f - easeInOutSine(clipU);
                result.isZoom3DPreset = true;
                result.scaleMultiplier *= (1.0f + 0.24f * k * comboInt);
                result.rotateYDeltaDeg += (-10.0f + 18.0f * k) * comboInt;
                result.rotateXDeltaDeg += (6.0f - 10.0f * k) * comboInt;
                result.zDepthDelta += -0.14f * k * comboInt;
                break;
            }

            case ClipComboAnimationType::None:
            default:
                break;
        }
    }

    result.opacityMultiplier = std::clamp(result.opacityMultiplier, 0.0f, 1.0f);
    result.visibleCharRatio = std::clamp(result.visibleCharRatio, 0.0f, 1.0f);
    result.scaleMultiplier = std::max(0.02f, result.scaleMultiplier);
    return result;
}

EvaluatedClipAnimation ClipAnimationEvaluator::evaluateForClip(
    const Clip& clip,
    const RationalTime& clipLocalTime) noexcept {
    const bool isText = std::holds_alternative<TextClipSource>(clip.source);
    if (!clip.animation.isIdentity()) {
        return evaluateSettings(clip.animation, clipLocalTime, clip.duration, isText);
    }

    if (const auto* textSrc = std::get_if<TextClipSource>(&clip.source)) {
        if (textSrc->inAnimation.type != TextInOutAnimationType::None ||
            textSrc->outAnimation.type != TextInOutAnimationType::None ||
            textSrc->loopAnimation.type != TextLoopAnimationType::None) {
            ClipAnimationSettings promoted;
            promoted.inAnimation.type =
                static_cast<ClipInOutAnimationType>(static_cast<int>(textSrc->inAnimation.type));
            promoted.inAnimation.duration = textSrc->inAnimation.duration;
            promoted.inAnimation.intensity = 1.0f;

            promoted.outAnimation.type =
                static_cast<ClipInOutAnimationType>(static_cast<int>(textSrc->outAnimation.type));
            promoted.outAnimation.duration = textSrc->outAnimation.duration;
            promoted.outAnimation.intensity = 1.0f;

            promoted.comboAnimation.type =
                static_cast<ClipComboAnimationType>(static_cast<int>(textSrc->loopAnimation.type));
            promoted.comboAnimation.cycleDuration = textSrc->loopAnimation.cycleDuration;
            promoted.comboAnimation.intensity = 1.0f;

            return evaluateSettings(promoted, clipLocalTime, clip.duration, /*isTextClip=*/true);
        }
    }

    return EvaluatedClipAnimation{};
}

} // namespace cutpro::core
