#include <cutpro/core/math/text_unit_animation.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

constexpr double kMinDurationSeconds = 0.05;
constexpr double kSpokenWordRevealSeconds = 0.22;
constexpr double kStagger = 0.35; // Start delay between units, as a fraction of one unit's reveal

[[nodiscard]] float easeOutCubic(float u) noexcept {
    const float inv = 1.0f - u;
    return 1.0f - inv * inv * inv;
}

[[nodiscard]] float easeOutBack(float u) noexcept {
    constexpr float kOvershoot = 1.70158f;
    const float m = u - 1.0f;
    return 1.0f + (kOvershoot + 1.0f) * m * m * m + kOvershoot * m * m;
}

[[nodiscard]] bool isReveal(TextUnitAnimationType type) noexcept {
    return type != TextUnitAnimationType::None && type != TextUnitAnimationType::Wave &&
           type != TextUnitAnimationType::Highlight;
}

[[nodiscard]] bool followsSpeech(const TextUnitAnimation& anim,
                                 const std::vector<TimedWord>* words) noexcept {
    return words != nullptr && !words->empty() && anim.unit == TextAnimationUnit::Word;
}

struct RevealSpans {
    double in = 0.0;
    double out = 0.0;
    double clip = 0.0;
};

// In + Out never exceed the clip, so a trimmed clip still ends fully revealed and hidden.
[[nodiscard]] RevealSpans revealSpans(const TextUnitAnimation& anim,
                                      const RationalTime& clipDuration) noexcept {
    RevealSpans s;
    s.clip = std::max(0.0, clipDuration.toSecondsDouble());
    s.in = std::max(kMinDurationSeconds, anim.duration.toSecondsDouble());
    s.out = anim.animateOut ? s.in : 0.0;
    if (s.clip > 0.0 && s.in + s.out > s.clip) {
        const double k = s.clip / (s.in + s.out);
        s.in *= k;
        s.out *= k;
    }
    return s;
}

// Progress [0, 1] of unit `index` when the staggered reveal of `count` units spans `total` seconds.
[[nodiscard]] float staggeredProgress(double t,
                                      double total,
                                      std::size_t index,
                                      std::size_t count) noexcept {
    const double n = static_cast<double>(std::max<std::size_t>(1, count));
    const double unitLength = std::max(1e-4, total / (1.0 + (n - 1.0) * kStagger));
    const double start = static_cast<double>(index) * kStagger * unitLength;
    return static_cast<float>(std::clamp((t - start) / unitLength, 0.0, 1.0));
}

void applyPose(TextUnitAnimationType type,
               float u,
               float intensity,
               bool isExit,
               EvaluatedTextUnit& io) noexcept {
    const float settled = easeOutCubic(u);
    const float away = (1.0f - settled) * intensity;
    const float dir = isExit ? -1.0f : 1.0f; // Units leave the way they were heading
    switch (type) {
        case TextUnitAnimationType::Rise:
            io.offsetYEm += dir * 0.8f * away;
            break;
        case TextUnitAnimationType::Drop:
            io.offsetYEm -= dir * 0.8f * away;
            break;
        case TextUnitAnimationType::Slide:
            io.offsetXEm -= dir * 1.0f * away;
            break;
        case TextUnitAnimationType::Pop: {
            const float grown = isExit ? settled : easeOutBack(u);
            io.scale *= std::max(0.02f, 1.0f + (grown - 1.0f) * intensity);
            break;
        }
        case TextUnitAnimationType::Spin:
            io.rotationDegrees -= dir * 120.0f * away;
            io.scale *= std::max(0.02f, 1.0f - 0.6f * away);
            break;
        default:
            break;
    }
    io.opacity *= settled;
}

} // namespace

bool TextUnitAnimationEvaluator::isMoving(const TextUnitAnimation& anim,
                                          const RationalTime& localTime,
                                          const RationalTime& clipDuration,
                                          const std::vector<TimedWord>* spokenWords) noexcept {
    if (anim.type == TextUnitAnimationType::Wave) {
        return anim.intensity > 0.0f;
    }
    if (!isReveal(anim.type)) {
        return false;
    }
    const RevealSpans spans = revealSpans(anim, clipDuration);
    const double t = std::max(0.0, localTime.toSecondsDouble());
    const double revealEnd =
        followsSpeech(anim, spokenWords)
            ? spokenWords->back().startOffset.toSecondsDouble() + kSpokenWordRevealSeconds
            : spans.in;
    return t < revealEnd || (spans.out > 0.0 && t > spans.clip - spans.out);
}

EvaluatedTextUnit TextUnitAnimationEvaluator::evaluateUnit(
    const TextUnitAnimation& anim,
    std::size_t unitIndex,
    std::size_t unitCount,
    const RationalTime& localTime,
    const RationalTime& clipDuration,
    const std::vector<TimedWord>* spokenWords) noexcept {
    EvaluatedTextUnit out;
    const double t = std::max(0.0, localTime.toSecondsDouble());
    const float intensity = std::clamp(anim.intensity, 0.0f, 1.0f);

    if (anim.type == TextUnitAnimationType::Wave) {
        const double cycle = std::max(0.2, anim.duration.toSecondsDouble());
        const double phase =
            std::fmod(t, cycle) / cycle - 0.11 * static_cast<double>(unitIndex);
        out.offsetYEm = 0.18f * intensity *
                        static_cast<float>(std::sin(2.0 * std::numbers::pi_v<double> * phase));
        return out;
    }
    if (!isReveal(anim.type)) {
        return out;
    }

    const RevealSpans spans = revealSpans(anim, clipDuration);
    const bool typewriter = anim.type == TextUnitAnimationType::Typewriter;
    const double n = static_cast<double>(std::max<std::size_t>(1, unitCount));

    if (followsSpeech(anim, spokenWords)) {
        // Edited cues can hold more words than were timed; the extra ones join the last timed word
        const std::size_t w = std::min(unitIndex, spokenWords->size() - 1);
        const double start = std::max(0.0, (*spokenWords)[w].startOffset.toSecondsDouble());
        if (typewriter) {
            out.opacity = t >= start ? 1.0f : 0.0f;
        } else {
            const double u = std::clamp((t - start) / kSpokenWordRevealSeconds, 0.0, 1.0);
            applyPose(anim.type, static_cast<float>(u), intensity, /*isExit=*/false, out);
        }
    } else if (t < spans.in) {
        if (typewriter) {
            out.opacity =
                t >= spans.in * static_cast<double>(unitIndex) / n ? 1.0f : 0.0f;
        } else {
            applyPose(anim.type,
                      staggeredProgress(t, spans.in, unitIndex, unitCount),
                      intensity,
                      /*isExit=*/false,
                      out);
        }
    }

    const double exitT = t - (spans.clip - spans.out);
    if (spans.out > 0.0 && exitT > 0.0) {
        if (typewriter) {
            // Deletes from the end, like a held backspace
            const double fromEnd = n - static_cast<double>(unitIndex);
            if (exitT >= spans.out * fromEnd / n) {
                out.opacity = 0.0f;
            }
        } else {
            applyPose(anim.type,
                      1.0f - staggeredProgress(exitT, spans.out, unitIndex, unitCount),
                      intensity,
                      /*isExit=*/true,
                      out);
        }
    }
    return out;
}

int TextUnitAnimationEvaluator::highlightedWord(const TextUnitAnimation& anim,
                                                std::size_t wordCount,
                                                const RationalTime& localTime) noexcept {
    if (anim.type != TextUnitAnimationType::Highlight || wordCount == 0) {
        return -1;
    }
    const double t = std::max(0.0, localTime.toSecondsDouble());
    const double total = std::max(kMinDurationSeconds, anim.duration.toSecondsDouble());
    if (t >= total) {
        return -1;
    }
    const auto idx = static_cast<std::size_t>(t / total * static_cast<double>(wordCount));
    return static_cast<int>(std::min(idx, wordCount - 1));
}

} // namespace cutpro::core
