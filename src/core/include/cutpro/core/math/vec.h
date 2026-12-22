#pragma once

namespace cutpro::core {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] constexpr friend bool operator==(const Vec2&, const Vec2&) noexcept = default;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] constexpr friend bool operator==(const Vec3&, const Vec3&) noexcept = default;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    [[nodiscard]] constexpr friend bool operator==(const Vec4&, const Vec4&) noexcept = default;
};

struct ColorRGBA {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    [[nodiscard]] constexpr friend bool operator==(const ColorRGBA&,
                                                   const ColorRGBA&) noexcept = default;
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float width = 1.0f;
    float height = 1.0f;

    [[nodiscard]] constexpr friend bool operator==(const RectF&, const RectF&) noexcept = default;
};

[[nodiscard]] constexpr float lerpValue(float a, float b, double t) noexcept {
    return static_cast<float>(static_cast<double>(a) +
                              (static_cast<double>(b) - static_cast<double>(a)) * t);
}

[[nodiscard]] constexpr double lerpValue(double a, double b, double t) noexcept {
    return a + (b - a) * t;
}

[[nodiscard]] constexpr Vec2 lerpValue(const Vec2& a, const Vec2& b, double t) noexcept {
    return Vec2{lerpValue(a.x, b.x, t), lerpValue(a.y, b.y, t)};
}

[[nodiscard]] constexpr Vec3 lerpValue(const Vec3& a, const Vec3& b, double t) noexcept {
    return Vec3{lerpValue(a.x, b.x, t), lerpValue(a.y, b.y, t), lerpValue(a.z, b.z, t)};
}

[[nodiscard]] constexpr Vec4 lerpValue(const Vec4& a, const Vec4& b, double t) noexcept {
    return Vec4{
        lerpValue(a.x, b.x, t),
        lerpValue(a.y, b.y, t),
        lerpValue(a.z, b.z, t),
        lerpValue(a.w, b.w, t),
    };
}

[[nodiscard]] constexpr ColorRGBA lerpValue(const ColorRGBA& a,
                                            const ColorRGBA& b,
                                            double t) noexcept {
    return ColorRGBA{
        lerpValue(a.r, b.r, t),
        lerpValue(a.g, b.g, t),
        lerpValue(a.b, b.b, t),
        lerpValue(a.a, b.a, t),
    };
}

[[nodiscard]] constexpr RectF lerpValue(const RectF& a, const RectF& b, double t) noexcept {
    return RectF{
        lerpValue(a.x, b.x, t),
        lerpValue(a.y, b.y, t),
        lerpValue(a.width, b.width, t),
        lerpValue(a.height, b.height, t),
    };
}

} // namespace cutpro::core
