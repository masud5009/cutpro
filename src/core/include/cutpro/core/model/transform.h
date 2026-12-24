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
    LinearDodge = Add, // Premiere Pro / Photoshop alias for Linear Dodge (Add)
    Darken = 9,
    Lighten = 10,
    Difference = 11,
    Exclusion = 12,
    Luminosity = 13,
    LinearBurn = 14,
    DarkerColor = 15,
    LighterColor = 16,
    VividLight = 17,
    LinearLight = 18,
    PinLight = 19,
    HardMix = 20,
    Subtract = 21,
    Divide = 22,
    Hue = 23,
    Saturation = 24,
    Color = 25,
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

    // 3D Perspective Transform extensions (Step B — backward-compatible defaults in schema v1)
    AnimatableProperty<float> rotateXDegrees{0.0f}; // 3D Pitch [-85..+85 deg]
    AnimatableProperty<float> rotateYDegrees{0.0f}; // 3D Yaw   [-85..+85 deg]
    float perspectiveStrength = 1.0f;               // [0.1..2.5], 1.0 = natural ~50mm FOV
    AnimatableProperty<float> zDepthOffset{0.0f};   // [-1.5..+1.5] normalized Z depth offset

    [[nodiscard]] bool has3DPerspective(const RationalTime& localTime) const {
        return std::abs(rotateXDegrees.evaluate(localTime)) > 1e-4f ||
               std::abs(rotateYDegrees.evaluate(localTime)) > 1e-4f ||
               std::abs(zDepthOffset.evaluate(localTime)) > 1e-5f;
    }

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
