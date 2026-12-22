#pragma once

#include <cutpro/core/model/clip.h>
#include <cutpro/core/time/rational_time.h>

namespace cutpro::core {

struct EvaluatedTextAnimation {
    float opacityMultiplier = 1.0f;
    float offsetX = 0.0f; // Normalized sequence canvas fraction
    float offsetY = 0.0f; // Normalized sequence canvas fraction
    float scaleMultiplier = 1.0f;
    float rotationDeltaDeg = 0.0f;
    float visibleCharRatio = 1.0f; // [0.0 .. 1.0] for Typewriter character reveal
};

// Pure deterministic evaluator computing combined entry (`inAnimation`), exit (`outAnimation`),
// and continuous (`loopAnimation`) modifiers for `TextClipSource` at `clipLocalTime`.
class TextAnimationEvaluator {
public:
    [[nodiscard]] static EvaluatedTextAnimation evaluate(
        const TextClipSource& textSource,
        const RationalTime& clipLocalTime,
        const RationalTime& clipDuration) noexcept;
};

} // namespace cutpro::core
