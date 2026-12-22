#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>

#include <cstdint>

namespace cutpro::core {

enum class BlendMode : std::uint8_t {
    Normal = 0,
    Multiply = 1,
    Screen = 2,
    Overlay = 3,
    SoftLight = 4,
    HardLight = 5,
    ColorDodge = 6,
    ColorBurn = 7,
    Add = 8,
    Darken = 9,
    Lighten = 10,
    Difference = 11,
    Exclusion = 12,
    Luminosity = 13,
};

struct CropSettings {
    AnimatableProperty<float> left{0.0f};
    AnimatableProperty<float> top{0.0f};
    AnimatableProperty<float> right{0.0f};
    AnimatableProperty<float> bottom{0.0f};

    [[nodiscard]] friend bool operator==(const CropSettings&,
                                         const CropSettings&) noexcept = default;
};

struct Transform2D {
    AnimatableProperty<Vec2> position{Vec2{0.0f, 0.0f}};
    AnimatableProperty<Vec2> scale{Vec2{1.0f, 1.0f}};
    // Separated scalar X/Y animation channels (Step 4.2 Bezier Curve Editor).
    // When `positionX`/`positionY`/`scaleX`/`scaleY` are animated, they override the
    // corresponding component of `position` / `scale` with independent timestamps and
    // 2D `(dtSeconds, dvOffset)` Bezier tangents while keeping `schemaVersion = 1`
    // backward-compatible with legacy unified `Vec2` animations.
    AnimatableProperty<float> positionX{0.0f};
    AnimatableProperty<float> positionY{0.0f};
    AnimatableProperty<float> scaleX{1.0f};
    AnimatableProperty<float> scaleY{1.0f};
    AnimatableProperty<float> rotationDegrees{0.0f};
    AnimatableProperty<Vec2> anchor{Vec2{0.5f, 0.5f}};
    bool flipHorizontal = false;
    bool flipVertical = false;
    CropSettings crop;

    [[nodiscard]] Vec2 evaluatePosition(const RationalTime& localTime) const {
        const Vec2 base = position.evaluate(localTime);
        return Vec2{
            positionX.isAnimated() ? positionX.evaluate(localTime) : base.x,
            positionY.isAnimated() ? positionY.evaluate(localTime) : base.y,
        };
    }

    [[nodiscard]] Vec2 evaluateScale(const RationalTime& localTime) const {
        const Vec2 base = scale.evaluate(localTime);
        return Vec2{
            scaleX.isAnimated() ? scaleX.evaluate(localTime) : base.x,
            scaleY.isAnimated() ? scaleY.evaluate(localTime) : base.y,
        };
    }

    [[nodiscard]] friend bool operator==(const Transform2D&, const Transform2D&) noexcept = default;
};

} // namespace cutpro::core
