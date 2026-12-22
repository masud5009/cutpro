#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/mask.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace cutpro::core {

using EffectParamValue = std::variant<bool,
                                      std::int64_t,
                                      std::string,
                                      AnimatableProperty<float>,
                                      AnimatableProperty<Vec2>,
                                      AnimatableProperty<ColorRGBA>>;

using ParameterMap = std::map<std::string, EffectParamValue>;

struct EffectInstance {
    EffectId id;
    std::string definitionId;
    std::string displayName;
    bool enabled = true;
    ParameterMap parameters;
    std::vector<Mask> masks;

    [[nodiscard]] friend bool operator==(const EffectInstance&,
                                         const EffectInstance&) noexcept = default;
};

enum class CutAlignment : std::uint8_t {
    In = 0,
    Center = 1,
    Out = 2,
};

struct Transition {
    TransitionId id;
    ClipId fromClipId;
    ClipId toClipId;
    CutAlignment alignment = CutAlignment::Center;
    RationalTime duration{0, Rational{1, 1}};
    std::string shaderId;
    ParameterMap parameters;

    [[nodiscard]] friend bool operator==(const Transition&, const Transition&) noexcept = default;
};

} // namespace cutpro::core
