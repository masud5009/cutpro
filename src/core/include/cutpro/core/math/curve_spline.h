#pragma once

#include <cutpro/core/math/vec.h>

#include <cstddef>
#include <vector>

namespace cutpro::core {

// Fritsch-Carlson monotonic cubic Hermite spline (C1 continuous, overshoot-free for RGB/Hue curves)
class CurveSpline {
public:
    CurveSpline();
    explicit CurveSpline(std::vector<Vec2> controlPoints);

    [[nodiscard]] static CurveSpline identity();
    [[nodiscard]] static CurveSpline flat(float constantY);

    void setPoints(std::vector<Vec2> controlPoints);
    [[nodiscard]] const std::vector<Vec2>& points() const noexcept { return points_; }

    [[nodiscard]] float evaluate(float x) const noexcept;
    [[nodiscard]] std::vector<float> bake1DLut(std::size_t sampleCount,
                                               float minY = 0.0f,
                                               float maxY = 1.0f) const;

    [[nodiscard]] friend bool operator==(const CurveSpline& lhs,
                                         const CurveSpline& rhs) noexcept {
        return lhs.points_ == rhs.points_;
    }

private:
    void recomputeTangents();

    std::vector<Vec2> points_;
    std::vector<double> tangents_;
};

} // namespace cutpro::core
