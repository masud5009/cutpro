#include <cutpro/core/math/cubic_bezier.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

double CubicBezier::solveParameterForX(double x0,
                                       double x1,
                                       double x2,
                                       double x3,
                                       double targetX) noexcept {
    if (!(x3 > x0)) {
        return 0.0;
    }
    if (targetX <= x0) {
        return 0.0;
    }
    if (targetX >= x3) {
        return 1.0;
    }

    const double cx1 = std::clamp(x1, x0, x3);
    const double cx2 = std::clamp(x2, x0, x3);
    const double span = x3 - x0;
    const double tol = 1e-11 * (span + 1.0);

    double lo = 0.0;
    double hi = 1.0;
    double u = (targetX - x0) / span;

    for (int iter = 0; iter < 40; ++iter) {
        const double fx = evaluate1D(x0, cx1, cx2, x3, u) - targetX;
        if (std::abs(fx) <= tol) {
            return u;
        }

        if (fx < 0.0) {
            lo = u;
        } else {
            hi = u;
        }

        if ((hi - lo) <= 1e-13) {
            return 0.5 * (lo + hi);
        }

        const double dfx = derivative1D(x0, cx1, cx2, x3, u);
        if (std::abs(dfx) > 1e-8) {
            const double nextU = u - (fx / dfx);
            if (nextU > lo && nextU < hi) {
                u = nextU;
                continue;
            }
        }

        // Bisection fallback when derivative is near-zero or Newton step leaves bracket
        u = 0.5 * (lo + hi);
    }

    return 0.5 * (lo + hi);
}

double CubicBezier::evaluateSegmentAtX(double x0,
                                       double y0,
                                       double c1x,
                                       double c1y,
                                       double c2x,
                                       double c2y,
                                       double x3,
                                       double y3,
                                       double targetX) noexcept {
    if (targetX <= x0) {
        return y0;
    }
    if (targetX >= x3) {
        return y3;
    }
    const double u = solveParameterForX(x0, c1x, c2x, x3, targetX);
    return evaluate1D(y0, c1y, c2y, y3, u);
}

double CubicBezier::evaluateUnitEasing(double x1,
                                       double y1,
                                       double x2,
                                       double y2,
                                       double x) noexcept {
    return evaluateSegmentAtX(0.0, 0.0, x1, y1, x2, y2, 1.0, 1.0, x);
}

double CubicBezier::evaluateSegmentSlopeAtX(double x0,
                                            double y0,
                                            double c1x,
                                            double c1y,
                                            double c2x,
                                            double c2y,
                                            double x3,
                                            double y3,
                                            double targetX) noexcept {
    const double dxSpan = x3 - x0;
    if (!(dxSpan > 1e-12)) {
        return 0.0;
    }

    const double cx1 = std::clamp(c1x, x0, x3);
    const double cx2 = std::clamp(c2x, x0, x3);
    const double clampedX = std::clamp(targetX, x0, x3);
    const double u = solveParameterForX(x0, cx1, cx2, x3, clampedX);

    const double dxDu = derivative1D(x0, cx1, cx2, x3, u);
    const double dyDu = derivative1D(y0, c1y, c2y, y3, u);
    if (dxDu > 1e-9) {
        return dyDu / dxDu;
    }

    // L'Hopital fallback when both handle components collapse onto the endpoint (0/0 limit)
    if (std::abs(dyDu) <= 1e-9) {
        const double d2x = secondDerivative1D(x0, cx1, cx2, x3, u);
        const double d2y = secondDerivative1D(y0, c1y, c2y, y3, u);
        if (std::abs(d2x) > 1e-9) {
            return d2y / d2x;
        }
        return (y3 - y0) / dxSpan;
    }

    // Near-vertical tangent handle (`dxDu ~ 0`, `dyDu != 0`): clamp safely against Inf/NaN
    const double maxSteepSlope = 1e6 * (std::abs(y3 - y0) + 1.0) / dxSpan;
    return (dyDu > 0.0) ? maxSteepSlope : -maxSteepSlope;
}

double CubicBezier::evaluateUnitEasingSlope(double x1,
                                            double y1,
                                            double x2,
                                            double y2,
                                            double x) noexcept {
    return evaluateSegmentSlopeAtX(0.0, 0.0, x1, y1, x2, y2, 1.0, 1.0, x);
}

} // namespace cutpro::core
