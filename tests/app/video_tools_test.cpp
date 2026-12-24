#include "app_workspace.h"

#include "../media/synthetic_media_builder.h"

#include <cutpro/core/model/clip_placement.h>

#include <QCoreApplication>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

constexpr int kW = 320;
constexpr int kH = 180;
constexpr int kFrames = 32;

bool pump(const std::function<bool()>& done, int timeoutMs = 120000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < end) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

[[nodiscard]] double targetX(double frame) { return 90.0 + 2.5 * frame; }
[[nodiscard]] double flicker(std::size_t frame) { return 1.0 + 0.12 * std::sin(static_cast<double>(frame) * 2.1); }

class OneFace final : public ai::IFaceFinder {
public:
    explicit OneFace(bool any) : any_(any) {}
    core::Result<std::vector<ai::PictureRect>> find(const ai::Picture& p) override {
        const auto part = [&](double v) { return static_cast<int>(v * static_cast<double>(p.width) / kW); };
        return any_ ? std::vector<ai::PictureRect>{{part(200), part(60), part(40), part(40)}} : std::vector<ai::PictureRect>{};
    }

private:
    bool any_;
};

// A checkered plate that moves to the right in front of a quiet wall, under a flickering lamp.
class VideoToolsTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() / ("cutpro_video_tools_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root_ / "app");
        media::test::SyntheticVideoConfig cfg;
        cfg.width = kW;
        cfg.height = kH;
        cfg.timeBase = AVRational{1, 30};
        cfg.customLumaGenerator = [](std::size_t i, int w, int h, std::uint8_t* plane, int stride) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const double px = x - targetX(static_cast<double>(i));
                    const double py = y - 90.0;
                    double v = 90.0 + 12.0 * std::sin(x * 0.05) * std::cos(y * 0.06);
                    if (std::abs(px) < 22.0 && std::abs(py) < 22.0) {
                        v = 120.0 + 70.0 * std::sin(px * 0.32) * std::cos(py * 0.27) + (px > 0 && py > 0 ? 30.0 : 0.0);
                    }
                    plane[y * stride + x] = static_cast<std::uint8_t>(std::clamp(v * flicker(i), 16.0, 235.0));
                }
            }
        };
        std::vector<media::test::SyntheticFrameSpec> frames;
        for (int i = 0; i < kFrames; ++i) frames.push_back({i, 1});
        ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(root_ / "plate.mkv", cfg, frames));

        w_ = std::make_unique<AppWorkspace>(root_ / "app");
        w_->videoTools()->setFaceFinderForTesting([this] { return std::make_unique<OneFace>(hasFace_); });
        w_->mediaBin()->importFilePaths({QString::fromStdU16String((root_ / "plate.mkv").u16string())});
        ASSERT_TRUE(pump([&] { return w_->mediaBin()->rowCount() == 1 && !w_->mediaBin()->busyImporting(); }));
        asset_ = QString::fromStdString(w_->project()->project().assets.begin()->first.value());
        ASSERT_TRUE(w_->timeline()->addAssetToTimeline(asset_, QString(), 0.0));
        videoId_ = idOfFirst([](const core::Clip& c) { return std::holds_alternative<core::MediaClipSource>(c.source); });
        ASSERT_FALSE(videoId_.isEmpty());
    }
    void TearDown() override {
        w_->shutdown();
        w_.reset();
        QCoreApplication::processEvents();
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    [[nodiscard]] QString idOfFirst(const std::function<bool(const core::Clip&)>& wanted) const {
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (wanted(c)) return QString::fromStdString(c.id.value());
            }
        }
        return {};
    }
    [[nodiscard]] const core::Clip& clip(const QString& id) const {
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) {
                if (QString::fromStdString(c.id.value()) == id) return c;
            }
        }
        throw std::runtime_error("no such clip");
    }
    [[nodiscard]] QString addText() {
        EXPECT_TRUE(w_->timeline()->addTextClip(QStringLiteral("Hello")));
        return idOfFirst([](const core::Clip& c) { return std::holds_alternative<core::TextClipSource>(c.source); });
    }
    [[nodiscard]] VideoToolsController& tools() const { return *w_->videoTools(); }
    [[nodiscard]] bool finished() const {
        return pump([&] { return !tools().busy(); });
    }
    void seek(int frame) const { w_->playback()->seekTime(core::RationalTime{frame, core::kRate30}); }
    // Around the plate at this frame, on a 16:9 canvas
    [[nodiscard]] static QRectF plateBox(int frame) {
        return {(targetX(frame) - 24.0) / kW, (90.0 - 24.0) / kH, 48.0 / kW, 48.0 / kH};
    }

    fs::path root_;
    std::unique_ptr<AppWorkspace> w_;
    QString asset_;
    QString videoId_;
    bool hasFace_ = true;
};

TEST_F(VideoToolsTest, TextFollowsAMarkedObject) {
    seek(0);
    const QString text = addText();
    w_->timeline()->selectClip(videoId_);
    EXPECT_FALSE(tools().showFollow()); // There is nothing behind the video
    w_->timeline()->selectClip(text);
    seek(20);
    ASSERT_TRUE(tools().canFollow()) << tools().followHint().toStdString();
    const core::Transform2D before = clip(text).transform;

    ASSERT_TRUE(tools().markForFollow());
    EXPECT_EQ(tools().marking(), 1);
    tools().setMarkBox(plateBox(20));
    ASSERT_TRUE(tools().startMarked());
    EXPECT_EQ(tools().marking(), 0);
    EXPECT_EQ(tools().job(), QStringLiteral("follow"));
    ASSERT_TRUE(finished());
    ASSERT_TRUE(tools().following()) << tools().statusText().toStdString();
    EXPECT_FALSE(tools().statusIsError()) << tools().statusText().toStdString();

    // It starts at the first frame although it was marked in the middle
    const auto x = [&](int frame) { return clip(text).transform.evaluatePosition(core::RationalTime{frame, core::kRate30}).x; };
    const float still = before.evaluatePosition(core::RationalTime{0, core::kRate30}).x;
    EXPECT_NEAR(x(20), still, 0.004);
    EXPECT_NEAR(x(2) - still, (targetX(2) - targetX(20)) / kW, 0.012);
    EXPECT_NEAR(x(30) - still, (targetX(30) - targetX(20)) / kW, 0.012);

    // Options are applied without tracking again
    tools().setFollowCentered(true);
    EXPECT_FALSE(tools().busy());
    EXPECT_NEAR(x(20) + 0.5, targetX(20) / kW, 0.012);
    w_->project()->undo();
    EXPECT_NEAR(x(20), still, 0.004);
    w_->project()->undo();
    EXPECT_TRUE(clip(text).transform == before);
    EXPECT_FALSE(tools().following());
    w_->project()->redo();

    seek(30);
    const float there = x(30);
    ASSERT_TRUE(tools().stopFollowing());
    EXPECT_FALSE(clip(text).transform.positionX.isAnimated());
    EXPECT_NEAR(x(0), there, 1e-3);
}

TEST_F(VideoToolsTest, MarkingNeedsAVideoAtThePlayheadAndFindsFaces) {
    seek(0);
    const QString text = addText();
    w_->timeline()->selectClip(text);
    seek(5);
    ASSERT_TRUE(tools().markForFollow());
    ASSERT_TRUE(tools().findFace());
    ASSERT_TRUE(finished());
    EXPECT_NEAR(tools().markBox().center().x(), 220.0 / kW, 0.01);
    EXPECT_NEAR(tools().markBox().center().y(), 80.0 / kH, 0.01);

    hasFace_ = false;
    seek(9);
    ASSERT_TRUE(tools().findFace());
    ASSERT_TRUE(finished());
    EXPECT_TRUE(tools().statusIsError());
    EXPECT_EQ(tools().statusFor(), QStringLiteral("follow"));

    // The box stays on the canvas
    tools().setMarkBox({0.9, -0.3, 0.4, 0.2});
    EXPECT_NEAR(tools().markBox().right(), 1.0, 1e-9);
    EXPECT_NEAR(tools().markBox().top(), 0.0, 1e-9);

    w_->timeline()->selectClip(videoId_);
    EXPECT_EQ(tools().marking(), 0);
    w_->timeline()->selectClip(text);
    seek(5000);
    EXPECT_FALSE(tools().canFollow());
    EXPECT_FALSE(tools().followHint().isEmpty());
    EXPECT_FALSE(tools().markForFollow());
}

TEST_F(VideoToolsTest, ReframesOneClipAndAllClips) {
    ASSERT_TRUE(w_->timeline()->addAssetToTimeline(asset_, QString(), 3.0));
    ASSERT_TRUE(w_->project()->applyCanvasPreset(QStringLiteral("9x16_1080p")));
    w_->timeline()->selectClip(videoId_);
    EXPECT_EQ(tools().videoClipCount(), 2);
    hasFace_ = false;
    ASSERT_TRUE(tools().startCamera());
    ASSERT_TRUE(finished());
    ASSERT_TRUE(tools().cameraOn()) << tools().statusText().toStdString();
    EXPECT_DOUBLE_EQ(tools().cameraZoom(), 1.0); // A tall canvas gives enough room

    // The plate is near the middle of the canvas
    const auto plateOnCanvas = [&](int frame) {
        const core::Clip& c = clip(videoId_);
        const core::ClipPlacement p = core::evaluatePlacement(c, core::RationalTime{frame, core::kRate30}, {kW, kH}, {1080, 1920}, core::CanvasFitMode::Fit);
        return core::pictureToCanvas(p, {1080, 1920}, {static_cast<float>(targetX(frame) / kW), 0.5f}).x;
    };
    for (const int f : {4, 16, 28}) EXPECT_NEAR(plateOnCanvas(f), 0.5f, 0.2f) << f;

    // The handles in the preview are those of the canvas and not of the picture
    const QVariantMap gizmo = w_->inspector()->computeViewportGizmo(540, 960, 0.0);
    EXPECT_NEAR(gizmo["tlX"].toDouble(), 0.0, 1.0);
    EXPECT_NEAR(gizmo["brX"].toDouble(), 540.0, 1.0);

    tools().beginAdjust();
    tools().setCameraSmoothness(0.7);
    tools().setCameraSmoothness(0.9);
    w_->project()->undo();
    EXPECT_NEAR(tools().cameraSmoothness(), 0.5, 1e-6);
    tools().setCameraOn(false);
    EXPECT_FALSE(tools().cameraOn());
    EXPECT_TRUE(tools().hasCamera());
    tools().setCameraOn(true);
    EXPECT_FALSE(tools().busy()); // Nothing to measure again
    ASSERT_TRUE(tools().removeCamera());
    EXPECT_FALSE(tools().hasCamera());

    ASSERT_TRUE(tools().startCameraOnAll());
    ASSERT_TRUE(finished());
    const auto framed = [&] {
        int n = 0;
        for (const core::Track& t : w_->project()->activeSequence()->tracks) {
            for (const core::Clip& c : t.clips) n += c.reframe.active() ? 1 : 0;
        }
        return n;
    };
    EXPECT_EQ(framed(), 2);
    w_->project()->undo();
    EXPECT_EQ(framed(), 0);
}

TEST_F(VideoToolsTest, TheFaceCameraMovesInOnTheSameCanvas) {
    w_->timeline()->selectClip(videoId_);
    tools().setCameraTarget(1);
    hasFace_ = false;
    ASSERT_TRUE(tools().startCamera());
    ASSERT_TRUE(finished());
    EXPECT_FALSE(tools().hasCamera());
    EXPECT_TRUE(tools().statusIsError());

    hasFace_ = true;
    ASSERT_TRUE(tools().startCamera());
    ASSERT_TRUE(finished());
    ASSERT_TRUE(tools().cameraOn()) << tools().statusText().toStdString();
    EXPECT_DOUBLE_EQ(tools().cameraZoom(), 1.5); // There would be nothing to see otherwise
    EXPECT_TRUE(tools().canKeepSize());

    // A marked object instead
    tools().setCameraTarget(2);
    seek(10);
    ASSERT_TRUE(tools().startCamera());
    ASSERT_EQ(tools().marking(), 2);
    // The camera already moves the picture, so the box goes where the plate is seen now
    const core::ClipPlacement p = core::evaluatePlacement(clip(videoId_), core::RationalTime{10, core::kRate30}, {kW, kH}, {1920, 1080}, core::CanvasFitMode::Fit);
    const core::Vec2 at = core::pictureToCanvas(p, {1920, 1080}, {static_cast<float>(targetX(10) / kW), 0.5f});
    tools().setMarkBox({at.x - 0.11, at.y - 0.2, 0.22, 0.4});
    ASSERT_TRUE(tools().startMarked());
    ASSERT_TRUE(finished());
    const core::ReframeSettings& r = clip(videoId_).reframe;
    ASSERT_EQ(r.target, core::ReframeTarget::Object) << tools().statusText().toStdString();
    EXPECT_NEAR(r.samples.back().center.x - r.samples.front().center.x, 2.5 * (kFrames - 1) / kW, 0.03);
}

TEST_F(VideoToolsTest, RemovesFlickerAndNoise) {
    w_->timeline()->selectClip(videoId_);
    ASSERT_FALSE(tools().deflicker());
    tools().setDeflicker(true);
    EXPECT_EQ(tools().job(), QStringLiteral("flicker"));
    ASSERT_TRUE(finished());
    ASSERT_TRUE(tools().deflicker()) << tools().statusText().toStdString();
    for (int i = 8; i < 24; ++i) {
        const float gain = core::evaluateFlickerGains(clip(videoId_).cleanup, core::RationalTime{i, core::kRate30})[4];
        EXPECT_NEAR(gain * flicker(static_cast<std::size_t>(i)), 1.0, 0.03) << i;
    }
    tools().setDeflicker(false);
    tools().setDeflicker(true);
    EXPECT_FALSE(tools().busy()); // Measured once

    tools().beginAdjust();
    for (const double v : {0.1, 0.3, 0.6}) tools().setNoiseReduction(v);
    EXPECT_NEAR(tools().noiseReduction(), 0.6, 1e-6);
    w_->project()->undo();
    EXPECT_NEAR(tools().noiseReduction(), 0.0, 1e-6);
    EXPECT_TRUE(tools().deflicker());
}

TEST_F(VideoToolsTest, StopsAndSurvivesANewProject) {
    w_->timeline()->selectClip(videoId_);
    tools().setDeflicker(true);
    tools().cancel();
    ASSERT_TRUE(finished());
    EXPECT_FALSE(tools().statusIsError());

    tools().removeCamera();
    ASSERT_TRUE(tools().startCamera());
    EXPECT_FALSE(tools().startCamera()); // One at a time
    w_->project()->newProject();
    ASSERT_TRUE(finished());
    EXPECT_TRUE(tools().statusText().isEmpty());
    EXPECT_FALSE(tools().isVideo());
    EXPECT_FALSE(tools().startCamera());
}

} // namespace
} // namespace cutpro::app
