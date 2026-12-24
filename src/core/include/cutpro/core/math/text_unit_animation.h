#pragma once

#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <vector>

namespace cutpro::core {

// Pose of one letter, word or line. Offsets are in ems, so they scale with the font size.
struct EvaluatedTextUnit {
    float opacity = 1.0f;
    float offsetXEm = 0.0f;
    float offsetYEm = 0.0f;
    float scale = 1.0f;
    float rotationDegrees = 0.0f;

    [[nodiscard]] friend bool operator==(const EvaluatedTextUnit&,
                                         const EvaluatedTextUnit&) noexcept = default;
};

// Pure, deterministic evaluation of `TextUnitAnimation` at a clip-local time.
// `spokenWords` (may be null) replaces the even stagger for word units of caption cues.
class TextUnitAnimationEvaluator {
public:
    // False when every unit is at rest, so one cached image can be reused for the frame.
    [[nodiscard]] static bool isMoving(const TextUnitAnimation& anim,
                                       const RationalTime& localTime,
                                       const RationalTime& clipDuration,
                                       const std::vector<TimedWord>* spokenWords) noexcept;

    [[nodiscard]] static EvaluatedTextUnit evaluateUnit(
        const TextUnitAnimation& anim,
        std::size_t unitIndex,
        std::size_t unitCount,
        const RationalTime& localTime,
        const RationalTime& clipDuration,
        const std::vector<TimedWord>* spokenWords) noexcept;

    // Word lit by `TextUnitAnimationType::Highlight`, or -1.
    [[nodiscard]] static int highlightedWord(const TextUnitAnimation& anim,
                                             std::size_t wordCount,
                                             const RationalTime& localTime) noexcept;
};

} // namespace cutpro::core
