#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/transform.h>
#include <cutpro/core/time/time_range.h>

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

enum class TrackerBindingMode : std::uint8_t {
    Position = 0,
    PositionScale = 1,
    PositionScaleRotation = 2,
};

struct BezierVertex {
    Vec2 position{0.0f, 0.0f};   // Normalized `[0..1]^2` clip UV coordinate
    Vec2 inTangent{0.0f, 0.0f};  // Relative cubic Bezier incoming control handle offset from `position`
    Vec2 outTangent{0.0f, 0.0f}; // Relative cubic Bezier outgoing control handle offset from `position`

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
    TrackerBindingMode mode = TrackerBindingMode::PositionScaleRotation;
    bool trackPosition = true;
    bool trackScale = true;
    bool trackRotation = true;
    Vec2 referenceOffset{0.0f, 0.0f};
    RectF roiRect{0.35f, 0.35f, 0.30f, 0.30f};
    std::optional<TimeRange> keyframeRange;
    Transform2D trackedTransform;

    constexpr void syncFlagsFromMode() noexcept {
        trackPosition = true;
        trackScale = (mode == TrackerBindingMode::PositionScale ||
                      mode == TrackerBindingMode::PositionScaleRotation);
        trackRotation = (mode == TrackerBindingMode::PositionScaleRotation);
    }

    [[nodiscard]] static constexpr TrackerBindingMode modeFromFlags(bool scale,
                                                                    bool rot) noexcept {
        if (rot) return TrackerBindingMode::PositionScaleRotation;
        if (scale) return TrackerBindingMode::PositionScale;
        return TrackerBindingMode::Position;
    }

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
    // `feather` (`[0 .. 300]`) and signed `expansion` (`[-200 .. +200]`) are stored in pixels
    // relative to a `1080p` reference height so masks scale identically across preview & 4K export.
    AnimatableProperty<float> feather{0.0f};
    AnimatableProperty<float> opacity{1.0f};
    AnimatableProperty<float> expansion{0.0f};
    std::optional<TrackerBinding> trackerBinding;

    [[nodiscard]] friend bool operator==(const Mask&, const Mask&) noexcept = default;
};

using MaskList = std::vector<Mask>;

} // namespace cutpro::core
