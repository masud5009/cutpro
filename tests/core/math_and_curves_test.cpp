#include <cutpro/core/math/color_space.h>
#include <cutpro/core/math/cubic_bezier.h>
#include <cutpro/core/math/curve_spline.h>

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace {

using cutpro::core::ColorPrimaries;
using cutpro::core::ColorRange;
using cutpro::core::ColorSpace;
using cutpro::core::CubicBezier;
using cutpro::core::CurveSpline;
using cutpro::core::TransferCharacteristics;
using cutpro::core::Vec2;

TEST(CubicBezierTest, LinearAndEaseInOutAndBisectionFallback) {
    // Exact linear handles: (1/3, 1/3) and (2/3, 2/3)
    for (int i = 0; i <= 20; ++i) {
        const double x = static_cast<double>(i) / 20.0;
        const double y = CubicBezier::evaluateUnitEasing(1.0 / 3.0, 1.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0, x);
        EXPECT_NEAR(y, x, 1e-8);
    }

    // Symmetric S-curve ease-in-out: (0.42, 0.0), (0.58, 1.0)
    EXPECT_DOUBLE_EQ(CubicBezier::evaluateUnitEasing(0.42, 0.0, 0.58, 1.0, 0.0), 0.0);
    EXPECT_DOUBLE_EQ(CubicBezier::evaluateUnitEasing(0.42, 0.0, 0.58, 1.0, 1.0), 1.0);
    EXPECT_NEAR(CubicBezier::evaluateUnitEasing(0.42, 0.0, 0.58, 1.0, 0.5), 0.5, 1e-8);
    EXPECT_LT(CubicBezier::evaluateUnitEasing(0.42, 0.0, 0.58, 1.0, 0.15), 0.15);
    EXPECT_GT(CubicBezier::evaluateUnitEasing(0.42, 0.0, 0.58, 1.0, 0.85), 0.85);

    // Zero dx/du at endpoints (x1=0, x2=1) exercises bisection fallback cleanly
    for (int i = 0; i <= 10; ++i) {
        const double x = static_cast<double>(i) / 10.0;
        const double y = CubicBezier::evaluateUnitEasing(0.0, 0.2, 1.0, 0.8, x);
        EXPECT_TRUE(std::isfinite(y));
        EXPECT_GE(y, 0.0);
        EXPECT_LE(y, 1.0);
    }

    // Overshoot curve (y2 > 1.0) reaches above 1.0 mid-flight
    const double overshootMid = CubicBezier::evaluateUnitEasing(0.25, 0.1, 0.25, 1.4, 0.7);
    EXPECT_GT(overshootMid, 1.0);
}

TEST(CurveSplineTest, PreservesMonotonicityWithoutOvershootAndBakes1DLut) {
    const CurveSpline id = CurveSpline::identity();
    EXPECT_NEAR(id.evaluate(0.0f), 0.0f, 1e-6f);
    EXPECT_NEAR(id.evaluate(0.37f), 0.37f, 1e-6f);
    EXPECT_NEAR(id.evaluate(1.0f), 1.0f, 1e-6f);

    // Steep S-curve with flat toe and shoulder that causes severe ringing in natural splines
    const CurveSpline contrastCurve({
        Vec2{0.0f, 0.0f},
        Vec2{0.20f, 0.01f},
        Vec2{0.50f, 0.50f},
        Vec2{0.80f, 0.99f},
        Vec2{1.0f, 1.0f},
    });

    float prev = contrastCurve.evaluate(-0.2f);
    EXPECT_FLOAT_EQ(prev, 0.0f);
    for (int i = 0; i <= 500; ++i) {
        const float x = static_cast<float>(i) / 500.0f;
        const float y = contrastCurve.evaluate(x);
        EXPECT_GE(y + 1e-6f, prev) << "Non-monotonic step at x=" << x;
        EXPECT_GE(y, 0.0f);
        EXPECT_LE(y, 1.0f);
        prev = y;
    }
    EXPECT_FLOAT_EQ(contrastCurve.evaluate(1.5f), 1.0f);

    const std::vector<float> lut = contrastCurve.bake1DLut(256);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_NEAR(lut.front(), 0.0f, 1e-6f);
    EXPECT_NEAR(lut.back(), 1.0f, 1e-6f);
}

TEST(ColorSpaceTest, PresetsAndHdrDetection) {
    const auto cs601 = ColorSpace::bt601Limited();
    EXPECT_EQ(cs601.primaries, ColorPrimaries::BT601);
    EXPECT_EQ(cs601.range, ColorRange::Limited);
    EXPECT_FALSE(cs601.isHdr());

    const auto csHdr = ColorSpace::bt2020PqLimited();
    EXPECT_EQ(csHdr.primaries, ColorPrimaries::BT2020);
    EXPECT_EQ(csHdr.transfer, TransferCharacteristics::PQ);
    EXPECT_TRUE(csHdr.isHdr());
}

} // namespace
