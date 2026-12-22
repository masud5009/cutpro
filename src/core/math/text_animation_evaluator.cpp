#include <cutpro/core/math/text_animation_evaluator.h>

#include <algorithm>
#include <cmath>
#include <numbers>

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

// Gentle overshoot back-out curve (0 -> 1.08 -> 1.0) for PopZoom entry
[[nodiscard]] float easeOutBack(float u) noexcept {
    const float c = std::clamp(u, 0.0f, 1.0f);
    constexpr float kOvershoot = 1.70158f;
    const float m = c - 1.0f;
    return 1.0f + (kOvershoot + 1.0f) * m * m * m + kOvershoot * m * m;
}

void applyDirectionalPreset(TextInOutAnimationType type,
                            float progress01,
                            bool isExit,
                            EvaluatedTextAnimation& ioAnim) noexcept {
    // For entry: progress01 goes 0 -> 1 (settling to neutral at 1).
    // For exit:  progress01 goes 0 -> 1 (departing from neutral at 0).
    const float enterT = isExit ? (1.0f - easeInCubic(progress01)) : easeOutCubic(progress01);
    const float awayAmount = 1.0f - enterT;
    const float exitSign = isExit ? -1.0f : 1.0f;

    switch (type) {
        case TextInOutAnimationType::Fade:
            ioAnim.opacityMultiplier *= enterT;
            break;

        case TextInOutAnimationType::SlideLeft:
            // Enters from right (+X -> 0); exits toward left (0 -> -X)
            ioAnim.offsetX += exitSign * 0.20f * awayAmount;
            ioAnim.opacityMultiplier *= enterT;
            break;

        case TextInOutAnimationType::SlideRight:
            // Enters from left (-X -> 0); exits toward right (0 -> +X)
            ioAnim.offsetX += -exitSign * 0.20f * awayAmount;
            ioAnim.opacityMultiplier *= enterT;
            break;

        case TextInOutAnimationType::SlideUp:
            // Enters from bottom (+Y -> 0); exits upward (0 -> -Y)
            ioAnim.offsetY += exitSign * 0.16f * awayAmount;
            ioAnim.opacityMultiplier *= enterT;
            break;

        case TextInOutAnimationType::SlideDown:
            // Enters from top (-Y -> 0); exits downward (0 -> +Y)
            ioAnim.offsetY += -exitSign * 0.16f * awayAmount;
            ioAnim.opacityMultiplier *= enterT;
            break;

        case TextInOutAnimationType::PopZoom:
            if (!isExit) {
                const float popScale = std::max(0.05f, 0.15f + 0.85f * easeOutBack(progress01));
                ioAnim.scaleMultiplier *= popScale;
                ioAnim.opacityMultiplier *= std::clamp(progress01 * 2.2f, 0.0f, 1.0f);
            } else {
                const float shrink = 1.0f - 0.80f * easeInCubic(progress01);
                ioAnim.scaleMultiplier *= std::max(0.05f, shrink);
                ioAnim.opacityMultiplier *= (1.0f - easeInCubic(progress01));
            }
            break;

        case TextInOutAnimationType::Typewriter: {
            const float lin = isExit ? (1.0f - std::clamp(progress01, 0.0f, 1.0f))
                                     : std::clamp(progress01, 0.0f, 1.0f);
            ioAnim.visibleCharRatio = std::min(ioAnim.visibleCharRatio, lin);
            break;
        }

        case TextInOutAnimationType::None:
        default:
            break;
    }
}

} // namespace

EvaluatedTextAnimation TextAnimationEvaluator::evaluate(
    const TextClipSource& textSource,
    const RationalTime& clipLocalTime,
    const RationalTime& clipDuration) noexcept {
    EvaluatedTextAnimation result{};

    const double totalSec = std::max(0.0, clipDuration.toSecondsDouble());
    const double tSec = std::clamp(clipLocalTime.toSecondsDouble(), 0.0, totalSec);

    double inDurSec = (textSource.inAnimation.type != TextInOutAnimationType::None)
                          ? std::max(0.0, textSource.inAnimation.duration.toSecondsDouble())
                          : 0.0;
    double outDurSec = (textSource.outAnimation.type != TextInOutAnimationType::None)
                           ? std::max(0.0, textSource.outAnimation.duration.toSecondsDouble())
                           : 0.0;

    // Proportionally clamp if clip was trimmed shorter than combined In + Out durations
    if (totalSec > 0.0 && (inDurSec + outDurSec) > totalSec) {
        const double scale = totalSec / (inDurSec + outDurSec);
        inDurSec *= scale;
        outDurSec *= scale;
    }

    if (inDurSec > 1e-5 && tSec < inDurSec) {
        const auto prog = static_cast<float>(tSec / inDurSec);
        applyDirectionalPreset(textSource.inAnimation.type, prog, /*isExit=*/false, result);
    }

    if (outDurSec > 1e-5 && totalSec > 0.0 && tSec > (totalSec - outDurSec)) {
        const auto prog = static_cast<float>((tSec - (totalSec - outDurSec)) / outDurSec);
        applyDirectionalPreset(textSource.outAnimation.type, prog, /*isExit=*/true, result);
    }

    if (textSource.loopAnimation.type != TextLoopAnimationType::None) {
        const double cycleSec =
            std::max(0.1, textSource.loopAnimation.cycleDuration.toSecondsDouble());
        const double phase =
            (2.0 * std::numbers::pi_v<double> * std::fmod(tSec, cycleSec)) / cycleSec;
        const auto s = static_cast<float>(std::sin(phase));
        const auto s2 = static_cast<float>(std::sin(2.0 * phase));

        switch (textSource.loopAnimation.type) {
            case TextLoopAnimationType::Pulse:
                result.scaleMultiplier *= (1.0f + 0.06f * s);
                break;
            case TextLoopAnimationType::Float:
                result.offsetY += -0.025f * s;
                break;
            case TextLoopAnimationType::GentleShake:
                result.rotationDeltaDeg += 2.5f * s;
                result.offsetX += 0.008f * s2;
                break;
            case TextLoopAnimationType::None:
            default:
                break;
        }
    }

    result.opacityMultiplier = std::clamp(result.opacityMultiplier, 0.0f, 1.0f);
    result.visibleCharRatio = std::clamp(result.visibleCharRatio, 0.0f, 1.0f);
    result.scaleMultiplier = std::max(0.01f, result.scaleMultiplier);
    return result;
}

} // namespace cutpro::core
