#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/effects.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/rational_time.h>

#include <string>
#include <string_view>

namespace cutpro::core {

// User-authored transition: any built-in base mode plus a full parameter set (`.cptran`).
struct CustomTransitionPreset {
    std::string id;               // Filesystem-safe slug
    std::string name;             // UTF-8 display name
    std::string baseTransitionId; // Slug of a `TransitionCatalog` entry
    RationalTime duration{15, Rational{30, 1}};
    CutAlignment alignment = CutAlignment::Center;
    float softness = 0.06f;
    float blurRadius = 0.0f;
    float zoomFactor = 1.6f;
    float directionAngle = 0.0f;
    TransitionEasing easing = TransitionEasing::Linear;
    ColorRGBA colorTint{1.0f, 1.0f, 1.0f, 0.0f};
    bool invert = false;
    // UTF-8 path of the matte image for `custom_luma_wipe`. A `.cptran` file only ever stores the
    // bare name of a sidecar image next to it, never a directory.
    std::string lumaMattePath;

    [[nodiscard]] friend bool operator==(const CustomTransitionPreset&,
                                         const CustomTransitionPreset&) noexcept = default;
};

// Lowercase ASCII slug; names without any ASCII letters or digits become "custom_transition".
[[nodiscard]] std::string makeTransitionPresetId(std::string_view name);

// Captures every tunable of `tr` under `name`. Fails on a blank name or an unknown base transition.
[[nodiscard]] Result<CustomTransitionPreset> makePresetFromTransition(const Transition& tr,
                                                                      std::string_view name);

// Overwrites type, parameters, duration and alignment of `tr`; keeps its id and clip bindings.
[[nodiscard]] Result<void> applyPresetToTransition(const CustomTransitionPreset& preset,
                                                   Transition& tr,
                                                   Rational sequenceFrameRate);

} // namespace cutpro::core
