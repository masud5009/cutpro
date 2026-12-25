#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/model/clip_placement.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace cutpro::render {
namespace {

const core::Rational kFps = core::kRate30;
constexpr std::uint32_t kW = 320;
constexpr std::uint32_t kH = 180;

using Paint = std::function<int(int frame, int x, int y)>;

// The same noise on every run, different in every frame
[[nodiscard]] int grain(int frame, int x, int y, int amount) {
    std::uint32_t v = static_cast<std::uint32_t>(x) * 374761393U + static_cast<std::uint32_t>(y) * 668265263U +
                      static_cast<std::uint32_t>(frame) * 2246822519U;
    v = (v ^ (v >> 13U)) * 1274126177U;
    v ^= v >> 16U;
    return static_cast<int>(v % static_cast<std::uint32_t>(2 * amount + 1)) - amount;
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> grayFrame(int index, const Paint& paint) {
    auto f = std::make_shared<media::VideoFrame>();
    f->width = kW;
    f->height = kH;
    f->strideY = kW;
    f->strideUV = kW;
    f->pts = core::RationalTime{index, kFps};
    f->duration = core::RationalTime{1, kFps};
    f->colorSpace.range = core::ColorRange::Full;
    f->planeY.resize(static_cast<std::size_t>(kW) * kH);
    f->planeUV.assign(static_cast<std::size_t>(kW) * kH / 2U, 128U);
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            f->planeY[static_cast<std::size_t>(y) * kW + x] =
                static_cast<std::uint8_t>(std::clamp(paint(index, static_cast<int>(x), static_cast<int>(y)), 0, 255));
        }
    }
    return f;
}

class SmartVideoRenderTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto rhi = RhiContext::createOffscreen();
        ASSERT_TRUE(rhi.hasValue()) << rhi.error().message;
        rhi_ = std::move(rhi.value());
        pool_ = std::make_unique<TexturePool>(rhi_->rhi(), 64ULL * 1024ULL * 1024ULL);
        compositor_ = std::make_unique<Compositor>(*rhi_, *pool_);

        clip_.id = core::ClipId("c");
        clip_.name = "c";
        clip_.source = core::MediaClipSource{core::AssetId("a")};
        clip_.duration = core::RationalTime{60, kFps};
    }

    // Draws the clip at `frame` on a canvas of this size and returns the green channel
    [[nodiscard]] std::vector<int> draw(int frame, std::uint32_t w, std::uint32_t h, const Paint& paint,
                                        const MatteLookupCallback& matte = {},
                                        PreviewEffects effects = PreviewEffects::Full) {
        core::Project p;
        core::MediaAsset a;
        a.id = core::AssetId("a");
        a.filePath = "a.mp4";
        a.duration = core::RationalTime{60, kFps};
        a.video = core::VideoStreamInfo{kW, kH};
        p.assets.emplace(a.id, a);
        core::Sequence s;
        s.id = core::SequenceId("s");
        s.width = w;
        s.height = h;
        core::Track t;
        t.id = core::TrackId("v");
        t.type = core::TrackType::Video;
        t.clips.push_back(clip_);
        s.tracks.push_back(t);
        p.sequences.emplace(s.id, s);
        p.activeSequenceId = s.id;
        const auto snap = core::SequenceSnapshot::create(p, s.id, 1);
        EXPECT_TRUE(snap.hasValue());
        lookups_.clear();
        const RenderFrameDescriptor desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap.value(), core::RationalTime{frame, kFps}, w, h,
            [&](const core::MediaAsset&, const core::RationalTime& pts, bool) -> std::shared_ptr<const media::VideoFrame> {
                const auto index = static_cast<int>(pts.toFrameIndex(kFps, core::RoundingMode::Floor));
                lookups_.push_back(index);
                return grayFrame(index, paint);
            },
            core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f}, matte, {}, effects);
        auto image = compositor_->renderToRgba8(desc);
        EXPECT_TRUE(image.hasValue()) << (image.hasValue() ? "" : image.error().message);
        std::vector<int> out(static_cast<std::size_t>(w) * h);
        for (std::size_t i = 0; i < out.size() && image.hasValue(); ++i) {
            out[i] = image->pixels[i * 4U + 1U];
        }
        return out;
    }

    core::Clip clip_;
    std::vector<int> lookups_;
    std::unique_ptr<RhiContext> rhi_;
    std::unique_ptr<TexturePool> pool_;
    std::unique_ptr<Compositor> compositor_;
};

// Where the bright dot is on the canvas, [0 .. 1]
[[nodiscard]] core::Vec2 brightSpot(const std::vector<int>& px, std::uint32_t w, std::uint32_t h) {
    double sx = 0.0;
    double sy = 0.0;
    double n = 0.0;
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            if (px[static_cast<std::size_t>(y) * w + x] > 200) {
                sx += x + 0.5;
                sy += y + 0.5;
                n += 1.0;
            }
        }
    }
    return n > 0.0 ? core::Vec2{static_cast<float>(sx / n / w), static_cast<float>(sy / n / h)} : core::Vec2{-1.0f, -1.0f};
}

[[nodiscard]] double rootMeanSquare(const std::vector<int>& px, const std::function<int(int, int)>& wanted, int border = 4) {
    double sum = 0.0;
    int n = 0;
    for (int y = border; y < static_cast<int>(kH) - border; ++y) {
        for (int x = border; x < static_cast<int>(kW) - border; ++x) {
            const double d = px[static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)] - wanted(x, y);
            sum += d * d;
            ++n;
        }
    }
    return std::sqrt(sum / n);
}

TEST_F(SmartVideoRenderTest, TheCameraShowsTheSubjectAndFillsTheCanvas) {
    const auto dotAt = [](int, int x, int y) { return std::hypot(x - 232.0, y - 80.0) < 7.0 ? 250 : 90; };
    clip_.reframe.enabled = true;
    clip_.reframe.samples = {{core::RationalTime{0, kFps}, {232.0f / kW, 80.0f / kH}}};
    constexpr std::uint32_t w = 180;
    constexpr std::uint32_t h = 320;
    auto px = draw(10, w, h, dotAt);
    const core::Vec2 at = brightSpot(px, w, h);
    EXPECT_NEAR(at.x, 0.5f, 0.01f);
    EXPECT_NEAR(at.y, 80.0f / kH, 0.01f);
    EXPECT_GT(*std::min_element(px.begin(), px.end()), 70); // No black bars

    // Whatever the user does to the clip, the mapping used for following objects agrees with the GPU
    clip_.transform.position.setStaticValue({0.12f, -0.08f});
    clip_.transform.scale.setStaticValue({0.7f, 0.7f});
    clip_.transform.rotationDegrees.setStaticValue(35.0f);
    clip_.transform.anchor.setStaticValue({0.3f, 0.7f});
    for (const bool flip : {false, true}) {
        clip_.transform.flipHorizontal = flip;
        for (const bool reframe : {true, false}) {
            clip_.reframe.enabled = reframe;
            px = draw(10, w, h, dotAt);
            const core::ClipPlacement p = core::evaluatePlacement(
                clip_, core::RationalTime{10, kFps}, {kW, kH}, {w, h}, core::CanvasFitMode::Fit);
            const core::Vec2 expected = core::pictureToCanvas(p, {w, h}, {232.0f / kW, 80.0f / kH});
            const core::Vec2 seen = brightSpot(px, w, h);
            EXPECT_NEAR(seen.x, expected.x, 0.012f) << flip << reframe;
            EXPECT_NEAR(seen.y, expected.y, 0.012f) << flip << reframe;
        }
    }
}

TEST_F(SmartVideoRenderTest, ASmallerReframedClipIsACanvasShapedPicture) {
    clip_.reframe.enabled = true;
    clip_.reframe.samples = {{core::RationalTime{0, kFps}, {0.4f, 0.5f}}};
    clip_.transform.scale.setStaticValue({0.5f, 0.5f});
    const auto px = draw(0, 180, 320, [](int, int, int) { return 160; });
    int lit = 0;
    for (const int v : px) lit += v > 100 ? 1 : 0;
    EXPECT_NEAR(static_cast<double>(lit) / static_cast<double>(px.size()), 0.25, 0.01);
}

TEST_F(SmartVideoRenderTest, FastPreviewSkipsNeighbourDecodesAndMotionBlurButKeepsTransform) {
    const auto edge = [](int, int x, int) { return x > 110 ? 190 : 60; };
    clip_.transform.positionX.upsertKeyframe(
        core::Keyframe<float>{core::RationalTime{0, kFps}, -0.4f, core::InterpolationMode::Linear});
    clip_.transform.positionX.upsertKeyframe(
        core::Keyframe<float>{core::RationalTime{30, kFps}, 0.4f, core::InterpolationMode::Linear});
    const auto reference = draw(20, kW, kH, edge);
    core::MotionBlurSettings blur;
    blur.enabled = true;
    blur.shutterAngleDegrees = 270.0f;
    core::VfxEffectCatalog::setOrUpdateMotionBlur(clip_, blur);
    EXPECT_NE(draw(20, kW, kH, edge), reference);
    clip_.cleanup.noiseReduction = 0.8f;
    EXPECT_EQ(draw(20, kW, kH, edge, {}, PreviewEffects::Fast), reference);
    EXPECT_EQ(lookups_, std::vector<int>{20});
    EXPECT_NE(draw(20, kW, kH, edge), reference);
    EXPECT_GT(lookups_.size(), 1U);
}

TEST_F(SmartVideoRenderTest, NoiseGoesAndEdgesStay) {
    const auto clean = [](int x, int y) {
        if (x > 200) return (x / 4) % 2 == 0 ? 170 : 70; // Fine stripes
        return y < 90 ? 60 + x / 4 : 190;
    };
    const auto noisy = [&](int f, int x, int y) { return clean(x, y) + grain(f, x, y, 16); };
    const double before = rootMeanSquare(draw(20, kW, kH, noisy), clean);
    EXPECT_NEAR(before, 9.5, 0.7);
    EXPECT_EQ(lookups_, std::vector<int>{20}); // Nothing extra is decoded while it is off

    clip_.cleanup.noiseReduction = 0.6f;
    const auto px = draw(20, kW, kH, noisy);
    EXPECT_LT(rootMeanSquare(px, clean), before * 0.45); // At least 7 dB better
    // The stripes keep their contrast
    double light = 0.0;
    double dark = 0.0;
    for (int x = 208; x < 304; ++x) {
        const int v = px[120U * kW + static_cast<std::size_t>(x)];
        ((x / 4) % 2 == 0 ? light : dark) += v / 48.0;
    }
    EXPECT_GT(light - dark, 85.0);

    // At the first and the last frame there is only one neighbour
    for (const int f : {0, 59}) {
        EXPECT_LT(rootMeanSquare(draw(f, kW, kH, noisy), clean), before * 0.55) << f;
    }
}

TEST_F(SmartVideoRenderTest, MovingThingsLeaveNoGhosts) {
    const auto barAt = [](int f, int x) { return x >= 40 + f * 6 && x < 60 + f * 6 ? 220 : 60; };
    clip_.cleanup.noiseReduction = 1.0f;
    const auto px = draw(20, kW, kH, [&](int f, int x, int) { return barAt(f, x); });
    EXPECT_LT(rootMeanSquare(px, [&](int x, int) { return barAt(20, x); }), 3.0);
}

TEST_F(SmartVideoRenderTest, FlickerIsEvenedOutInEveryBand) {
    auto curve = std::make_shared<core::FlickerCurve>();
    const auto level = [](int f, double band) { return 0.15 * std::sin(f * 2.0 + band * 0.8); };
    for (int f = 0; f < 60; ++f) {
        core::FlickerCurve::Sample s;
        s.sourcePts = core::RationalTime{f, kFps};
        for (std::size_t b = 0; b < s.level.size(); ++b) {
            s.level[b] = static_cast<std::int16_t>(std::lround(level(f, static_cast<double>(b)) / core::FlickerCurve::kUnit));
        }
        curve->samples.push_back(s);
    }
    const auto lamp = [&](int f, int, int y) {
        return static_cast<int>(std::lround(120.0 * std::exp(level(f, (y + 0.5) / kH * 8.0 - 0.5))));
    };
    const auto even = [](int, int) { return 120; };
    EXPECT_GT(rootMeanSquare(draw(30, kW, kH, lamp), even), 8.0);
    clip_.cleanup.deflicker = true;
    clip_.cleanup.flicker = curve;
    for (const float noise : {0.0f, 0.5f}) {
        clip_.cleanup.noiseReduction = noise;
        for (const int f : {29, 30, 31}) {
            EXPECT_LT(rootMeanSquare(draw(f, kW, kH, lamp), even, 12), 2.5) << f;
        }
    }
}

TEST_F(SmartVideoRenderTest, WorksTogetherWithCutOutsAndSlowMotion) {
    clip_.backgroundRemoval.enabled = true;
    const auto leftHalf = [](const core::Clip&, const core::MediaAsset&, const core::RationalTime&) {
        auto m = std::make_shared<R8MattePlane>();
        m->width = 32;
        m->height = 18;
        m->strideBytes = 32;
        for (int i = 0; i < 32 * 18; ++i) m->r8Pixels.push_back(i % 32 < 16 ? 255 : 0);
        return std::shared_ptr<const R8MattePlane>(m);
    };
    const auto wall = [](int, int, int) { return 180; };
    for (const float noise : {0.0f, 0.5f}) {
        for (const auto blend : {core::FrameBlendMode::Nearest, core::FrameBlendMode::OpticalFlow}) {
            clip_.cleanup.noiseReduction = noise;
            clip_.timeRemap.frameBlend = blend;
            clip_.timeRemap.rate = blend == core::FrameBlendMode::Nearest ? 1.0 : 0.4;
            const auto px = draw(21, kW, kH, wall, leftHalf);
            EXPECT_NEAR(px[90U * kW + 60U], 180, 3) << noise;
            EXPECT_LT(px[90U * kW + 260U], 5) << noise; // Cut away, in slow motion as well
        }
    }
}

} // namespace
} // namespace cutpro::render
