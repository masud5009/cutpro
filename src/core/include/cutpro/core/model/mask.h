#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/transform.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

enum class MaskShapeType : std::uint8_t {
    Rectangle = 0,
    Ellipse = 1,
    BezierPath = 2,
};

enum class MaskCombineMode : std::uint8_t {
    Add = 0,
    Subtract = 1,
    Intersect = 2,
};

struct BezierVertex {
    Vec2 position{0.0f, 0.0f};
    Vec2 inTangent{0.0f, 0.0f};
    Vec2 outTangent{0.0f, 0.0f};

    [[nodiscard]] constexpr friend bool operator==(const BezierVertex&,
                                                   const BezierVertex&) noexcept = default;
};

struct BezierPath {
    std::vector<BezierVertex> vertices;
    bool closed = true;

    [[nodiscard]] friend bool operator==(const BezierPath&, const BezierPath&) noexcept = default;
};

[[nodiscard]] inline BezierPath lerpValue(const BezierPath& a, const BezierPath& b, double t) {
    if (a.vertices.size() != b.vertices.size() || a.closed != b.closed) {
        return t < 1.0 ? a : b;
    }
    BezierPath result;
    result.closed = a.closed;
    result.vertices.resize(a.vertices.size());
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        result.vertices[i] = BezierVertex{
            lerpValue(a.vertices[i].position, b.vertices[i].position, t),
            lerpValue(a.vertices[i].inTangent, b.vertices[i].inTangent, t),
            lerpValue(a.vertices[i].outTangent, b.vertices[i].outTangent, t),
        };
    }
    return result;
}

struct TrackerBinding {
    std::string trackerId;
    bool trackPosition = true;
    bool trackScale = true;
    bool trackRotation = true;
    Transform2D trackedTransform;

    [[nodiscard]] friend bool operator==(const TrackerBinding&,
                                         const TrackerBinding&) noexcept = default;
};

struct Mask {
    MaskId id;
    std::string name;
    bool enabled = true;
    MaskShapeType shapeType = MaskShapeType::Rectangle;
    MaskCombineMode combineMode = MaskCombineMode::Add;
    bool inverted = false;
    AnimatableProperty<RectF> rect{RectF{0.1f, 0.1f, 0.8f, 0.8f}};
    AnimatableProperty<BezierPath> path;
    AnimatableProperty<float> feather{0.0f};
    AnimatableProperty<float> opacity{1.0f};
    AnimatableProperty<float> expansion{0.0f};
    std::optional<TrackerBinding> trackerBinding;

    [[nodiscard]] friend bool operator==(const Mask&, const Mask&) noexcept = default;
};

} // namespace cutpro::core
