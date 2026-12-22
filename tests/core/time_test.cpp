#include <cutpro/core/time/rational.h>
#include <cutpro/core/time/rational_time.h>
#include <cutpro/core/time/time_range.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

namespace {

using cutpro::core::ErrorCode;
using cutpro::core::kRate23_976;
using cutpro::core::kRate29_97;
using cutpro::core::kRate59_94;
using cutpro::core::kSampleRate48000;
using cutpro::core::Rational;
using cutpro::core::RationalTime;
using cutpro::core::RoundingMode;
using cutpro::core::TimeRange;

TEST(RationalTest, NormalizationAndErrorHandling) {
    const Rational r1{6, -8};
    EXPECT_EQ(r1.num, -3);
    EXPECT_EQ(r1.den, 4);

    const Rational r2{-15, -25};
    EXPECT_EQ(r2.num, 3);
    EXPECT_EQ(r2.den, 5);

    const Rational zeroNum{0, -999};
    EXPECT_EQ(zeroNum.num, 0);
    EXPECT_EQ(zeroNum.den, 1);

    const auto divZero = Rational::make(5, 0);
    ASSERT_FALSE(divZero.hasValue());
    EXPECT_EQ(divZero.error().code, ErrorCode::DivideByZero);
}

TEST(RationalTest, OverflowSafeComparisonNearInt64Limits) {
    constexpr std::int64_t kBig = std::numeric_limits<std::int64_t>::max() - 2;
    const Rational a{kBig - 1, kBig};
    const Rational b{kBig - 2, kBig - 1};
    // (kBig-1)/(kBig) > (kBig-2)/(kBig-1) because (kBig-1)^2 = kBig^2 - 2*kBig + 1 > kBig^2 - 3*kBig + 2
    EXPECT_GT(a, b);
    EXPECT_LT(b, a);
    EXPECT_LT(-a, -b);

    const Rational intMinNum{std::numeric_limits<std::int64_t>::min(), 1};
    const Rational negTen{-10, 1};
    EXPECT_LT(intMinNum, negTen);
}

TEST(RationalTimeTest, BroadcastRatesAndZeroDriftAcrossMultiHourTimelines) {
    // 10 hours at 29.97 fps: 10 * 3600 = 36000 seconds -> 36000 * 30000 / 1001?
    // Exact 1001 seconds = 30000 frames at 29.97 fps = 60000 frames at 59.94 fps = 24000 frames at 23.976 fps = 48,048,000 samples at 48 kHz!
    const RationalTime t2997 = RationalTime::fromFrames(300000, kRate29_97);   // 10,010 seconds
    const RationalTime t5994 = RationalTime::fromFrames(600000, kRate59_94);   // 10,010 seconds
    const RationalTime t23976 = RationalTime::fromFrames(240000, kRate23_976); // 10,010 seconds
    const RationalTime tAudio = RationalTime::fromSamples(480480000LL, 48000); // 10,010 seconds

    EXPECT_EQ(t2997, t5994);
    EXPECT_EQ(t2997, t23976);
    EXPECT_EQ(t2997, tAudio);

    EXPECT_EQ(tAudio.toFrameIndex(kRate29_97, RoundingMode::Nearest), 300000);
    EXPECT_EQ(t2997.toSampleIndex(48000, RoundingMode::Nearest), 480480000LL);

    // 24 hours at 48 kHz (4,147,200,000 samples) rescaled to 59.94 fps and back
    const RationalTime dayAudio = RationalTime::fromSamples(24LL * 3600LL * 48000LL, 48000);
    const RationalTime dayFrames = dayAudio.rescaledTo(kRate59_94, RoundingMode::Floor);
    EXPECT_EQ(dayFrames.value(), (24LL * 3600LL * 60000LL) / 1001LL);

    // Negative RationalTime arithmetic
    const RationalTime negHalfSec{-24000, kSampleRate48000};
    const RationalTime oneSec{30, Rational{30, 1}};
    const RationalTime sum = oneSec + negHalfSec;
    EXPECT_NEAR(sum.toSecondsDouble(), 0.5, 1e-12);
    EXPECT_EQ(sum.toSampleIndex(48000), 24000);
}

TEST(RationalTimeTest, FrameAndSampleRoundingModesPositiveAndNegative) {
    // 7/2 = 3.5 frames at 1 fps
    const RationalTime posHalf{7, Rational{2, 1}};
    const Rational oneFps{1, 1};
    EXPECT_EQ(posHalf.toFrameIndex(oneFps, RoundingMode::Floor), 3);
    EXPECT_EQ(posHalf.toFrameIndex(oneFps, RoundingMode::Nearest), 4);
    EXPECT_EQ(posHalf.toFrameIndex(oneFps, RoundingMode::Ceil), 4);

    // 7/3 = 2.333... frames
    const RationalTime posThird{7, Rational{3, 1}};
    EXPECT_EQ(posThird.toFrameIndex(oneFps, RoundingMode::Floor), 2);
    EXPECT_EQ(posThird.toFrameIndex(oneFps, RoundingMode::Nearest), 2);
    EXPECT_EQ(posThird.toFrameIndex(oneFps, RoundingMode::Ceil), 3);

    // -7/2 = -3.5 frames
    const RationalTime negHalf{-7, Rational{2, 1}};
    EXPECT_EQ(negHalf.toFrameIndex(oneFps, RoundingMode::Floor), -4);
    EXPECT_EQ(negHalf.toFrameIndex(oneFps, RoundingMode::Nearest), -4);
    EXPECT_EQ(negHalf.toFrameIndex(oneFps, RoundingMode::Ceil), -3);

    // -7/3 = -2.333... frames
    const RationalTime negThird{-7, Rational{3, 1}};
    EXPECT_EQ(negThird.toFrameIndex(oneFps, RoundingMode::Floor), -3);
    EXPECT_EQ(negThird.toFrameIndex(oneFps, RoundingMode::Nearest), -2);
    EXPECT_EQ(negThird.toFrameIndex(oneFps, RoundingMode::Ceil), -2);
}

TEST(TimeRangeTest, HalfOpenSemanticsOverlapAndIntersection) {
    const Rational fps{30, 1};
    const TimeRange a{RationalTime{10, fps}, RationalTime{20, fps}}; // [10, 30)
    const TimeRange b{RationalTime{30, fps}, RationalTime{15, fps}}; // [30, 45)
    const TimeRange c{RationalTime{25, fps}, RationalTime{10, fps}}; // [25, 35)

    EXPECT_TRUE(a.contains(RationalTime{10, fps}));
    EXPECT_TRUE(a.contains(RationalTime{29, fps}));
    EXPECT_FALSE(a.contains(RationalTime{30, fps})); // half-open!

    EXPECT_FALSE(a.overlaps(b));
    EXPECT_FALSE(a.intersected(b).has_value());

    EXPECT_TRUE(a.overlaps(c));
    const auto inter = a.intersected(c);
    ASSERT_TRUE(inter.has_value());
    EXPECT_EQ(inter->start(), RationalTime(25, fps));
    EXPECT_EQ(inter->duration(), RationalTime(5, fps));

    const auto negRange = TimeRange::make(RationalTime{0, fps}, RationalTime{-5, fps});
    EXPECT_FALSE(negRange.hasValue());
}

} // namespace
