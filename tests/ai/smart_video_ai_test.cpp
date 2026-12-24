#include "../media/synthetic_media_builder.h"

#include <cutpro/ai/analysis/smart_video_analyzer.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace cutpro::ai {
namespace {

const core::Rational kFps = core::kRate30;
constexpr int kW = 320;
constexpr int kH = 180;

using Paint = std::function<double(int x, int y)>;

[[nodiscard]] media::VideoFrame frameOf(int index, const Paint& paint) {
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
            f.planeY[static_cast<std::size_t>(y * kW + x)] = static_cast<std::uint8_t>(std::clamp(paint(x, y), 0.0, 255.0));
        }
    }
    return f;
}

[[nodiscard]] double texture(double x, double y) {
    return 110.0 + 25.0 * std::sin(x * 0.11) * std::cos(y * 0.13) + 15.0 * std::sin(x * 0.05 + y * 0.07);
}

// Answers with boxes that depend on how often it was asked. Boxes are in the 320 x 180 picture.
class ScriptedFaces final : public IFaceFinder {
public:
    explicit ScriptedFaces(std::function<std::vector<PictureRect>(int)> script) : script_(std::move(script)) {}
    core::Result<std::vector<PictureRect>> find(const Picture& picture) override {
        lastSize = {static_cast<int>(picture.width), static_cast<int>(picture.height)};
        return script_(calls++);
    }
    int calls = 0;
    std::pair<int, int> lastSize;

private:
    std::function<std::vector<PictureRect>(int)> script_;
};

TEST(CutWatcherTest, SeesNewScenesButNotFlashesAndPans) {
    CutWatcher watcher;
    EXPECT_TRUE(watcher.startsScene(frameOf(0, texture)));
    for (int i = 1; i < 20; ++i) {
        const double gain = i % 2 == 0 ? 1.0 : 1.5; // Strobe light
        EXPECT_FALSE(watcher.startsScene(frameOf(i, [&](int x, int y) { return gain * texture(x + i * 5, y); }))) << i;
    }
    EXPECT_TRUE(watcher.startsScene(frameOf(20, [](int x, int y) { return y < 70 ? 200.0 : 40.0 + x * 0.2; })));
    EXPECT_FALSE(watcher.startsScene(frameOf(21, [](int x, int y) { return y < 70 ? 200.0 : 40.0 + x * 0.2; })));
}

TEST(CameraPathTest, FollowsWhatMovesAcrossACameraPan) {
    CameraPathBuilder path(core::ReframeTarget::Subject, 0, nullptr);
    const auto ballX = [](int i) { return 60.0 + i * 3.0; };
    for (int i = 0; i < 60; ++i) {
        path.addFrame(frameOf(i, [&](int x, int y) {
            return std::hypot(x - ballX(i), y - 110.0) < 16.0 ? 235.0 : texture(x + i, y);
        }));
    }
    const auto found = path.finish();
    ASSERT_TRUE(found.hasValue());
    EXPECT_TRUE(found->enabled);
    ASSERT_GE(found->samples.size(), 19U); // Ten a second
    ASSERT_LE(found->samples.size(), 21U);
    for (const core::ReframeSample& s : found->samples) {
        const auto i = static_cast<int>(s.sourcePts.toFrameIndex(kFps, core::RoundingMode::Nearest));
        if (i < 6) continue;
        EXPECT_NEAR(s.center.x, ballX(i) / kW, 0.06) << i;
        EXPECT_NEAR(s.center.y, 110.0 / kH, 0.1) << i;
    }
}

TEST(CameraPathTest, StaysOnTheSameFaceAndSurvivesShortGaps) {
    // A second, slightly larger face shows up, and the first is lost for a moment
    ScriptedFaces faces([](int n) -> std::vector<PictureRect> {
        std::vector<PictureRect> out;
        if (n < 8 || n > 12) out.push_back({40 + n * 2, 50, 40, 40});
        if (n > 3 && (n < 8 || n > 12)) out.push_back({240, 60, 50, 50});
        return out;
    });
    CameraPathBuilder path(core::ReframeTarget::Face, 0, &faces);
    for (int i = 0; i < 60; ++i) path.addFrame(frameOf(i, texture));
    const auto found = path.finish();
    ASSERT_TRUE(found.hasValue());
    EXPECT_EQ(faces.calls, static_cast<int>(found->samples.size())); // Not on every frame
    for (std::size_t n = 0; n < found->samples.size(); ++n) {
        const core::ReframeSample& s = found->samples[n];
        EXPECT_LT(s.center.x, 0.4f) << n;
        EXPECT_EQ(s.confidence > 0.5f, n < 8 || n > 12) << n;
    }
    EXPECT_NEAR(found->referenceSize, 40.0f / kH, 1e-3f);
    EXPECT_NEAR(found->samples[0].center.x, 60.0f / kW, 1e-3f);
}

TEST(CameraPathTest, StartsOverAtACutAndWaitsWhereTheFaceWillBe) {
    ScriptedFaces faces([](int n) -> std::vector<PictureRect> {
        if (n < 5) return {{20, 50, 40, 40}};
        if (n < 8) return {};
        return {{250, 50, 40, 40}};
    });
    CameraPathBuilder path(core::ReframeTarget::Face, 0, &faces);
    for (int i = 0; i < 45; ++i) {
        path.addFrame(frameOf(i, [&](int x, int y) { return i < 15 ? texture(x, y) : (y < 70 ? 200.0 : 40.0 + x * 0.2); }));
    }
    const auto found = path.finish();
    ASSERT_TRUE(found.hasValue());
    const auto cut = std::find_if(found->samples.begin(), found->samples.end(), [](const auto& s) { return s.cut; });
    ASSERT_NE(cut, found->samples.end());
    EXPECT_EQ(cut->sourcePts, (core::RationalTime{15, kFps}));
    EXPECT_NEAR(cut->center.x, 270.0f / kW, 1e-3f);
    EXPECT_EQ(std::count_if(found->samples.begin(), found->samples.end(), [](const auto& s) { return s.cut; }), 1);

    ScriptedFaces nobody([](int) { return std::vector<PictureRect>{}; });
    CameraPathBuilder none(core::ReframeTarget::Face, 0, &nobody);
    none.addFrame(frameOf(0, texture));
    EXPECT_EQ(none.finish().error().code, core::ErrorCode::NotFound);
    EXPECT_FALSE(CameraPathBuilder(core::ReframeTarget::Subject, 0, nullptr).finish().hasValue());
}

TEST(CameraPathTest, LooksAtPhoneVideoUpright) {
    ScriptedFaces faces([](int) { return std::vector<PictureRect>{{0, 0, 18, 32}}; });
    const auto found = facesInFrame(faces, frameOf(0, texture), 90);
    ASSERT_TRUE(found.hasValue());
    EXPECT_EQ(faces.lastSize, (std::pair{180, 320}));
    ASSERT_EQ(found->size(), 1U);
    EXPECT_NEAR(found->front().width, 0.1f, 1e-4f);
    EXPECT_NEAR(found->front().height, 0.1f, 1e-4f);
}

TEST(CameraPathTest, AsksTheFaceFinderOfWindowsFrameAfterFrame) {
    const auto finder = makeSystemFaceFinder();
    if (finder == nullptr) {
        GTEST_SKIP() << "This computer has no face finder";
    }
    for (int i = 0; i < 20; ++i) {
        const auto found = facesInFrame(*finder, frameOf(i, texture), 0);
        ASSERT_TRUE(found.hasValue()) << found.error().message;
        EXPECT_TRUE(found->empty()) << i; // Only waves in the picture
    }
}

TEST(CameraPathTest, UsesTheTrackOfAMarkedObject) {
    core::Clip clip;
    clip.duration = core::RationalTime{30, kFps};
    clip.sourceIn = core::RationalTime{100, kFps};
    std::vector<core::SimilarityDelta2D> track;
    for (int i = 0; i < 30; ++i) {
        track.push_back({core::RationalTime{i, kFps}, {0.01f * static_cast<float>(i), 0.0f}, 1.0f, 0.0f, 0.9f, i == 12});
    }
    const auto path = cameraPathFromTrack(clip, core::VideoStreamInfo{kW, kH}, track, {0.3f, 0.4f}, {0.1f, 0.2f});
    ASSERT_EQ(path.samples.size(), 30U);
    EXPECT_EQ(path.target, core::ReframeTarget::Object);
    EXPECT_EQ(path.samples[0].sourcePts, (core::RationalTime{100, kFps}));
    EXPECT_NEAR(path.samples[20].center.x, 0.5f, 1e-4f);
    EXPECT_LT(path.samples[12].confidence, 0.1f);
    EXPECT_NEAR(path.referenceSize, 0.2f, 1e-4f);
}

[[nodiscard]] double flickerAt(int i) {
    return 0.10 * std::sin(i * 2.2);
}

TEST(FlickerCurveTest, MeasuresTheLightAndNotWhatMoves) {
    FlickerCurveBuilder builder;
    core::VideoCleanupSettings settings;
    settings.deflicker = true;
    for (int i = 0; i < 60; ++i) {
        builder.addFrame(frameOf(i, [&](int x, int y) {
            const double scene = std::hypot(x - 40.0 - i * 4.0, y - 90.0) < 30.0 ? 210.0 : texture(x, y);
            return scene * std::exp(flickerAt(i)) + 0.5;
        }));
    }
    auto curve = builder.finish();
    ASSERT_TRUE(curve.hasValue());
    ASSERT_EQ(curve->samples.size(), 60U);
    settings.flicker = std::make_shared<const core::FlickerCurve>(std::move(curve.value()));
    for (int i = 8; i < 52; ++i) {
        for (const float gain : core::evaluateFlickerGains(settings, core::RationalTime{i, kFps})) {
            EXPECT_NEAR(std::log(gain), -flickerAt(i), 0.025) << i;
        }
    }
}

TEST(FlickerCurveTest, LeavesSteadyVideoAlone) {
    FlickerCurveBuilder builder;
    for (int i = 0; i < 40; ++i) {
        builder.addFrame(frameOf(i, [&](int x, int y) { return texture(x + i * 3, y + i); })); // A pan
    }
    auto curve = builder.finish();
    ASSERT_TRUE(curve.hasValue());
    core::VideoCleanupSettings settings;
    settings.deflicker = true;
    settings.flicker = std::make_shared<const core::FlickerCurve>(std::move(curve.value()));
    for (int i = 0; i < 40; ++i) {
        for (const float gain : core::evaluateFlickerGains(settings, core::RationalTime{i, kFps})) {
            EXPECT_NEAR(gain, 1.0f, 0.02f) << i;
        }
    }
    EXPECT_FALSE(FlickerCurveBuilder().finish().hasValue());
}

TEST(SmartVideoAnalyzerTest, ReadsFilesAndCanBeStopped) {
    const auto dir = std::filesystem::temp_directory_path() / "cutpro_smart_video_ai_tests";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const auto file = dir / "ball.mkv";
    media::test::SyntheticVideoConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.customLumaGenerator = [](std::size_t i, int w, int h, std::uint8_t* plane, int stride) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const double v = std::hypot(x - 60.0 - static_cast<double>(i) * 3.0, y - 90.0) < 18.0 ? 230.0 : texture(x, y);
                plane[y * stride + x] = static_cast<std::uint8_t>(v);
            }
        }
    };
    std::vector<media::test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 60; ++i) {
        frames.push_back({i, 1});
    }
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(file, cfg, frames));

    SmartVideoAnalyzer analyzer;
    const core::TimeRange span{core::RationalTime{15, kFps}, core::RationalTime{30, kFps}};
    double last = 0.0;
    const auto path = analyzer.findCameraPath(file, span, core::ReframeTarget::Subject, 0, nullptr,
                                              [&](const SmartVideoProgress& p) { last = p.progress01; }, {});
    ASSERT_TRUE(path.hasValue()) << path.error().message;
    EXPECT_GE(last, 0.99);
    // Only the part that was asked for
    EXPECT_GE(path->samples.front().sourcePts.toSecondsDouble(), 0.45);
    EXPECT_LE(path->samples.back().sourcePts.toSecondsDouble(), 1.6);
    EXPECT_NEAR(path->samples.back().center.x, (60.0 + path->samples.back().sourcePts.toSecondsDouble() * 90.0) / kW, 0.07);

    const auto flicker = analyzer.measureFlicker(file, span, {}, {});
    ASSERT_TRUE(flicker.hasValue()) << flicker.error().message;
    EXPECT_NEAR(static_cast<double>(flicker->samples.size()), 30.0, 3.0);

    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(analyzer.measureFlicker(file, span, {}, stop.get_token()).error().code, core::ErrorCode::Cancelled);
    EXPECT_FALSE(analyzer.measureFlicker(dir / "missing.mp4", span, {}, {}).hasValue());
    std::filesystem::remove_all(dir, ec);
}

} // namespace
} // namespace cutpro::ai
