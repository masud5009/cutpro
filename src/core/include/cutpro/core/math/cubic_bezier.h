#pragma once

#include <cutpro/core/math/vec.h>

namespace cutpro::core {

class CubicBezier {
public:
    [[nodiscard]] static constexpr double evaluate1D(double p0,
                                                     double p1,
                                                     double p2,
                                                     double p3,
                                                     double u) noexcept {
        const double om = 1.0 - u;
        const double om2 = om * om;
        const double u2 = u * u;
        return (om2 * om) * p0 + (3.0 * om2 * u) * p1 + (3.0 * om * u2) * p2 + (u2 * u) * p3;
    }

    [[nodiscard]] static constexpr double derivative1D(double p0,
                                                       double p1,
                                                       double p2,
                                                       double p3,
                                                       double u) noexcept {
        const double om = 1.0 - u;
        return 3.0 * om * om * (p1 - p0) + 6.0 * om * u * (p2 - p1) + 3.0 * u * u * (p3 - p2);
    }

    [[nodiscard]] static constexpr double secondDerivative1D(double p0,
                                                             double p1,
                                                             double p2,
                                                             double p3,
                                                             double u) noexcept {
        const double om = 1.0 - u;
        return 6.0 * om * (p2 - 2.0 * p1 + p0) + 6.0 * u * (p3 - 2.0 * p2 + p1);
    }

    [[nodiscard]] static constexpr Vec2 evaluate2D(const Vec2& p0,
                                                   const Vec2& p1,
                                                   const Vec2& p2,
                                                   const Vec2& p3,
                                                   double u) noexcept {
        return Vec2{
            static_cast<float>(evaluate1D(p0.x, p1.x, p2.x, p3.x, u)),
            static_cast<float>(evaluate1D(p0.y, p1.y, p2.y, p3.y, u)),
        };
    }

    // Solves x(u) = targetX for u in [0, 1] using safeguarded Newton-Raphson with bisection fallback.
    // Control points x1 and x2 are clamped to [x0, x3] so x(u) is guaranteed monotonic.
    [[nodiscard]] static double solveParameterForX(double x0,
                                                   double x1,
                                                   double x2,
                                                   double x3,
                                                   double targetX) noexcept;

    // Evaluates y(targetX) along the 2D cubic Bezier segment (x0,y0)-(c1x,c1y)-(c2x,c2y)-(x3,y3).
    [[nodiscard]] static double evaluateSegmentAtX(double x0,
                                                   double y0,
                                                   double c1x,
                                                   double c1y,
                                                   double c2x,
                                                   double c2y,
                                                   double x3,
                                                   double y3,
                                                   double targetX) noexcept;

    // Evaluates instantaneous slope dy/dx along the 2D cubic Bezier segment at targetX in [x0, x3].
    [[nodiscard]] static double evaluateSegmentSlopeAtX(double x0,
                                                        double y0,
                                                        double c1x,
                                                        double c1y,
                                                        double c2x,
                                                        double c2y,
                                                        double x3,
                                                        double y3,
                                                        double targetX) noexcept;

    // Evaluates CSS/Premiere-style normalized easing curve (0,0)-(x1,y1)-(x2,y2)-(1,1) at x in [0, 1].
    [[nodiscard]] static double evaluateUnitEasing(double x1,
                                                   double y1,
                                                   double x2,
                                                   double y2,
                                                   double x) noexcept;

    // Evaluates instantaneous slope dy/dx of normalized easing curve at x in [0, 1].
    [[nodiscard]] static double evaluateUnitEasingSlope(double x1,
                                                        double y1,
                                                        double x2,
                                                        double y2,
                                                        double x) noexcept;
};

} // namespace cutpro::core
