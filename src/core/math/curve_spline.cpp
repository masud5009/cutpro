#include <cutpro/core/math/curve_spline.h>

#include <algorithm>
#include <cmath>

namespace cutpro::core {

CurveSpline::CurveSpline() : CurveSpline(std::vector<Vec2>{Vec2{0.0f, 0.0f}, Vec2{1.0f, 1.0f}}) {}

CurveSpline::CurveSpline(std::vector<Vec2> controlPoints) {
    setPoints(std::move(controlPoints));
}

CurveSpline CurveSpline::identity() {
    return CurveSpline(std::vector<Vec2>{Vec2{0.0f, 0.0f}, Vec2{1.0f, 1.0f}});
}

CurveSpline CurveSpline::flat(float constantY) {
    return CurveSpline(std::vector<Vec2>{Vec2{0.0f, constantY}, Vec2{1.0f, constantY}});
}

void CurveSpline::setPoints(std::vector<Vec2> controlPoints) {
    std::stable_sort(controlPoints.begin(),
                     controlPoints.end(),
                     [](const Vec2& a, const Vec2& b) noexcept { return a.x < b.x; });

    // Deduplicate knots that collide in x (keeping the latest y value)
    points_.clear();
    points_.reserve(controlPoints.size());
    constexpr float kMinKnotSpacing = 1e-6f;
    for (const Vec2& pt : controlPoints) {
        if (!points_.empty() && std::abs(pt.x - points_.back().x) <= kMinKnotSpacing) {
            points_.back().y = pt.y;
        } else {
            points_.push_back(pt);
        }
    }

    recomputeTangents();
}

void CurveSpline::recomputeTangents() {
    const std::size_t n = points_.size();
    tangents_.assign(n, 0.0);
    if (n < 2) {
        return;
    }

    std::vector<double> h(n - 1, 0.0);
    std::vector<double> delta(n - 1, 0.0);
    for (std::size_t i = 0; i + 1 < n; ++i) {
        h[i] = static_cast<double>(points_[i + 1].x) - static_cast<double>(points_[i].x);
        delta[i] =
            (static_cast<double>(points_[i + 1].y) - static_cast<double>(points_[i].y)) / h[i];
    }

    if (n == 2) {
        tangents_[0] = delta[0];
        tangents_[1] = delta[0];
        return;
    }

    // Interior tangents via Fritsch-Butland weighted harmonic mean
    for (std::size_t i = 1; i + 1 < n; ++i) {
        if (delta[i - 1] * delta[i] <= 0.0) {
            tangents_[i] = 0.0;
        } else {
            const double w1 = 2.0 * h[i] + h[i - 1];
            const double w2 = h[i] + 2.0 * h[i - 1];
            tangents_[i] = (w1 + w2) / ((w1 / delta[i - 1]) + (w2 / delta[i]));
        }
    }

    // Non-centered three-point shape-preserving endpoint tangents
    auto computeEndpointSlope = [](double h0, double h1, double d0, double d1) noexcept -> double {
        double m = ((2.0 * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
        if (m * d0 <= 0.0) {
            return 0.0;
        }
        if ((d0 * d1 <= 0.0) && (std::abs(m) > std::abs(3.0 * d0))) {
            return 3.0 * d0;
        }
        return m;
    };

    tangents_[0] = computeEndpointSlope(h[0], h[1], delta[0], delta[1]);
    tangents_[n - 1] =
        computeEndpointSlope(h[n - 2], h[n - 3], delta[n - 2], delta[n - 3]);

    // Final Fritsch-Carlson circle radius clamp (alpha^2 + beta^2 <= 9) for strict monotonicity
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (std::abs(delta[i]) <= 1e-12) {
            tangents_[i] = 0.0;
            tangents_[i + 1] = 0.0;
        } else {
            const double alpha = tangents_[i] / delta[i];
            const double beta = tangents_[i + 1] / delta[i];
            const double radiusSq = alpha * alpha + beta * beta;
            if (radiusSq > 9.0) {
                const double tau = 3.0 / std::sqrt(radiusSq);
                tangents_[i] = tau * alpha * delta[i];
                tangents_[i + 1] = tau * beta * delta[i];
            }
        }
    }
}

float CurveSpline::evaluate(float x) const noexcept {
    const std::size_t n = points_.size();
    if (n == 0) {
        return x;
    }
    if (n == 1 || x <= points_.front().x) {
        return points_.front().y;
    }
    if (x >= points_.back().x) {
        return points_.back().y;
    }

    const auto upper = std::upper_bound(
        points_.begin(),
        points_.end(),
        x,
        [](float targetX, const Vec2& pt) noexcept { return targetX < pt.x; });

    const auto idx = static_cast<std::size_t>(std::distance(points_.begin(), upper) - 1);
    const double x0 = static_cast<double>(points_[idx].x);
    const double x1 = static_cast<double>(points_[idx + 1].x);
    const double y0 = static_cast<double>(points_[idx].y);
    const double y1 = static_cast<double>(points_[idx + 1].y);
    const double dx = x1 - x0;
    if (dx <= 0.0) {
        return static_cast<float>(y0);
    }

    const double t = (static_cast<double>(x) - x0) / dx;
    const double t2 = t * t;
    const double t3 = t2 * t;

    const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
    const double h10 = t3 - 2.0 * t2 + t;
    const double h01 = -2.0 * t3 + 3.0 * t2;
    const double h11 = t3 - t2;

    const double result =
        h00 * y0 + h10 * dx * tangents_[idx] + h01 * y1 + h11 * dx * tangents_[idx + 1];
    return static_cast<float>(result);
}

std::vector<float> CurveSpline::bake1DLut(std::size_t sampleCount,
                                          float minY,
                                          float maxY) const {
    std::vector<float> lut;
    if (sampleCount == 0) {
        return lut;
    }
    lut.resize(sampleCount);
    if (sampleCount == 1) {
        lut[0] = std::clamp(evaluate(0.0f), minY, maxY);
        return lut;
    }

    const float denom = static_cast<float>(sampleCount - 1);
    for (std::size_t i = 0; i < sampleCount; ++i) {
        const float u = static_cast<float>(i) / denom;
        lut[i] = std::clamp(evaluate(u), minY, maxY);
    }
    return lut;
}

} // namespace cutpro::core
