#pragma once

#include <cutpro/core/model/effects.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class TransitionCategory : std::uint8_t {
    Dissolve = 0,
    Wipe = 1,
    Slide = 2,
    Motion = 3,
};

struct TransitionSpec {
    std::string id;          // Short slug, e.g. "cross_dissolve"
    std::string canonicalId; // "cutpro.transition.cross_dissolve"
    std::string displayName;
    TransitionCategory category = TransitionCategory::Dissolve;
    int shaderMode = 0; // Matches `mode` in `transition.frag` (0..10)
    RationalTime defaultDuration{15, Rational{30, 1}}; // 0.5s default
    bool supportsSingleClip = true;
    float defaultSoftness = 0.06f;
    float defaultBlurRadius = 0.035f;
    float defaultZoomFactor = 1.6f;
};

// Pure-C++20 catalog of built-in GPU transitions & parameter helpers.
class TransitionCatalog {
public:
    [[nodiscard]] static const std::vector<TransitionSpec>& builtInTransitions();

    // Resolves either short slug ("wipe_left") or canonical ("cutpro.transition.wipe_left").
    [[nodiscard]] static const TransitionSpec* findTransition(std::string_view idOrShaderId) noexcept;

    [[nodiscard]] static std::string categoryName(TransitionCategory cat) noexcept;

    // Populates default parameters (`softness`, `blurRadius`, `zoomFactor`) on `tr` from `spec`.
    static void applyDefaultParameters(Transition& tr, const TransitionSpec& spec);

    [[nodiscard]] static float readSoftness(const Transition& tr, float fallback = 0.06f);
    [[nodiscard]] static float readBlurRadius(const Transition& tr, float fallback = 0.035f);
    [[nodiscard]] static float readZoomFactor(const Transition& tr, float fallback = 1.6f);
    static void writeSoftness(Transition& tr, float softness);
};

} // namespace cutpro::core
