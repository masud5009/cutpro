#include <cutpro/ai/analysis/face_tracker.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace cutpro::ai {
namespace {

const core::Rational kFps = core::kRate30;
constexpr int kW = 320;
constexpr int kH = 180;

[[nodiscard]] media::VideoFrame makeFrame(int index, bool sceneB = false) {
    media::VideoFrame f;
    f.width = kW;
    f.height = kH;
    f.strideY = kW;
    f.strideUV = kW;
    f.pts = core::RationalTime{index, kFps};
    f.duration = core::RationalTime{1, kFps};
    f.planeY.resize(static_cast<std::size_t>(kW) * kH);
    f.planeUV.assign(static_cast<std::size_t>(kW) * kH / 2U, 128U);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const double val = sceneB
                                   ? (x < kW / 2 ? 225.0 : 35.0)
                                   : (70.0 + 45.0 * std::sin(x * 0.05) + 40.0 * std::cos(y * 0.06));
            f.planeY[static_cast<std::size_t>(y * kW + x)] =
                static_cast<std::uint8_t>(std::clamp(val, 0.0, 255.0));
        }
    }
    return f;
}

class ScriptedFaceFinder final : public IFaceFinder {
public:
    explicit ScriptedFaceFinder(std::function<std::vector<PictureRect>(int)> fn) : fn_(std::move(fn)) {}
    core::Result<std::vector<PictureRect>> find(const Picture& p) override {
        (void)p;
        return fn_(call_++);
    }

private:
    std::function<std::vector<PictureRect>(int)> fn_;
    int call_ = 0;
};

[[nodiscard]] double meanAbsSecondDiff(const std::vector<core::TrackedFaceSample>& samples) {
    if (samples.size() < 3) return 0.0;
    double sum = 0.0;
    std::size_t n = 0;
    for (std::size_t i = 1; i + 1 < samples.size(); ++i) {
        const double cx0 = samples[i - 1].box.x + samples[i - 1].box.width * 0.5;
        const double cx1 = samples[i].box.x + samples[i].box.width * 0.5;
        const double cx2 = samples[i + 1].box.x + samples[i + 1].box.width * 0.5;
        sum += std::abs(cx2 - 2.0 * cx1 + cx0);
        ++n;
    }
    return sum / static_cast<double>(n);
}

TEST(FaceTrackerTest, SmoothsNoisyDetectionsSteadilyOverTime) {
    ScriptedFaceFinder finder([](int n) -> std::vector<PictureRect> {
        const int jitterX = (n % 2 == 0) ? 7 : -7;
        const int jitterY = (n % 3 == 0) ? 4 : -4;
        return {PictureRect{130 + jitterX, 50 + jitterY, 44, 52}};
    });
    FaceTrackBuilder builder(0, &finder);
    for (int i = 0; i < 60; ++i) {
        builder.addFrame(makeFrame(i));
    }
    const auto res = builder.finish();
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    ASSERT_EQ(res->tracks.size(), 1U);
    const auto& samples = res->tracks[0].samples;
    ASSERT_GE(samples.size(), 15U);

    // Raw input oscillates by 14 px / 320 px = 0.04375 -> second diff ~ 0.0875
    const double jitter = meanAbsSecondDiff(samples);
    EXPECT_LT(jitter, 0.025) << "Smoothed track should dramatically reduce frame-to-frame jitter";
}

TEST(FaceTrackerTest, FadesOutAndBackInWhenFaceLeavesAndReturns) {
    // Face present for 0..0.9s, gone for 1.0..2.2s, returns for 2.3..3.5s
    ScriptedFaceFinder finder([](int n) -> std::vector<PictureRect> {
        if (n >= 10 && n <= 22) {
            return {};
        }
        return {PictureRect{140, 48, 36, 42}};
    });
    FaceTrackBuilder builder(0, &finder);
    for (int i = 0; i < 105; ++i) {
        builder.addFrame(makeFrame(i));
    }
    const auto res = builder.finish();
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    ASSERT_GE(res->tracks.size(), 1U);

    core::VideoBeautySettings settings;
    settings.face.smooth = 0.5f;
    settings.tracks = res->tracks;

    const auto presentStart = evaluateVideoFaces(settings, core::RationalTime{15, kFps});
    ASSERT_EQ(presentStart.size(), 1U);
    EXPECT_GT(presentStart[0].confidence, 0.7f);

    // Well inside the absent window -> softly faded to zero (no pop or stuck makeup!)
    const auto absent = evaluateVideoFaces(settings, core::RationalTime{50, kFps});
    EXPECT_TRUE(absent.empty());

    // After returning -> softly back up to high confidence
    const auto returned = evaluateVideoFaces(settings, core::RationalTime{95, kFps});
    ASSERT_EQ(returned.size(), 1U);
    EXPECT_GT(returned[0].confidence, 0.7f);
}

TEST(FaceTrackerTest, FollowsTwoFacesWithPersistentIds) {
    ScriptedFaceFinder finder([](int n) -> std::vector<PictureRect> {
        return {
            PictureRect{45 + (n % 3), 46, 36, 44},
            PictureRect{225 - (n % 2), 48, 38, 46},
        };
    });
    FaceTrackBuilder builder(0, &finder);
    for (int i = 0; i < 60; ++i) {
        builder.addFrame(makeFrame(i));
    }
    const auto res = builder.finish();
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    ASSERT_EQ(res->tracks.size(), 2U);
    EXPECT_NE(res->tracks[0].id, res->tracks[1].id);
    EXPECT_EQ(res->tracks[0].label, "Face 1");
    EXPECT_EQ(res->tracks[1].label, "Face 2");

    // Left track stays on the left, right track stays on the right
    const float x0 = res->tracks[0].samples.front().box.x;
    const float x1 = res->tracks[1].samples.front().box.x;
    EXPECT_LT(std::min(x0, x1), 0.30f);
    EXPECT_GT(std::max(x0, x1), 0.55f);
}

TEST(FaceTrackerTest, ReportsBodyAvailabilityFromHeadFraming) {
    // Tight headshot -> body retouch MUST be disabled with clear reason
    {
        ScriptedFaceFinder closeFinder([](int) -> std::vector<PictureRect> {
            return {PictureRect{100, 28, 96, 112}};
        });
        FaceTrackBuilder b(0, &closeFinder);
        for (int i = 0; i < 30; ++i) b.addFrame(makeFrame(i));
        const auto res = b.finish();
        ASSERT_TRUE(res.hasValue());
        EXPECT_FALSE(res->bodyAvailable);
        EXPECT_FALSE(res->bodyUnavailableReason.empty());
    }
    // Small full-body face near the top -> body retouch IS available
    {
        ScriptedFaceFinder fullFinder([](int) -> std::vector<PictureRect> {
            return {PictureRect{148, 12, 22, 26}};
        });
        FaceTrackBuilder b(0, &fullFinder);
        for (int i = 0; i < 30; ++i) b.addFrame(makeFrame(i));
        const auto res = b.finish();
        ASSERT_TRUE(res.hasValue());
        EXPECT_TRUE(res->bodyAvailable);
        EXPECT_TRUE(res->bodyUnavailableReason.empty());
    }
}

TEST(FaceTrackerTest, MarksSceneCutOnNewCameraShot) {
    ScriptedFaceFinder finder([](int n) -> std::vector<PictureRect> {
        if (n < 10) return {PictureRect{50, 48, 36, 42}};
        return {PictureRect{210, 50, 36, 42}};
    });
    FaceTrackBuilder b(0, &finder);
    for (int i = 0; i < 60; ++i) {
        b.addFrame(makeFrame(i, /*sceneB=*/i >= 30));
    }
    const auto res = b.finish();
    ASSERT_TRUE(res.hasValue());
    bool foundCut = false;
    for (const auto& t : res->tracks) {
        for (const auto& s : t.samples) {
            if (s.cut) foundCut = true;
        }
    }
    EXPECT_TRUE(foundCut);
}

} // namespace
} // namespace cutpro::ai
