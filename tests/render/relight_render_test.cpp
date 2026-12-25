#include <cutpro/core/model/project.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace cutpro::render {
namespace {

const core::Rational kFps = core::kRate30;
constexpr std::uint32_t kW = 320;
constexpr std::uint32_t kH = 180;

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeUniformMidGrayFrame() {
    auto f = std::make_shared<media::VideoFrame>();
    f->width = kW;
    f->height = kH;
    f->strideY = kW;
    f->strideUV = kW;
    f->pts = core::RationalTime{0, kFps};
    f->duration = core::RationalTime{1, kFps};
    f->colorSpace.matrix = core::MatrixCoefficients::BT709;
    f->colorSpace.range = core::ColorRange::Full;
    f->planeY.assign(static_cast<std::size_t>(kW) * kH, 128U);
    f->planeUV.assign(static_cast<std::size_t>(kW) * kH / 2U, 128U);
    return f;
}

[[nodiscard]] double meanLumaBox(const std::vector<std::uint8_t>& rgba,
                                 int x0, int y0, int x1, int y1) {
    double sum = 0.0;
    std::size_t n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4U;
            sum += 0.2126 * rgba[i] + 0.7152 * rgba[i + 1] + 0.0722 * rgba[i + 2];
            ++n;
        }
    }
    return n > 0 ? sum / static_cast<double>(n) : 0.0;
}

class RelightRenderTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto rhi = RhiContext::createOffscreen();
        ASSERT_TRUE(rhi.hasValue()) << rhi.error().message;
        rhi_ = std::move(rhi.value());
        pool_ = std::make_unique<TexturePool>(rhi_->rhi(), 64ULL * 1024ULL * 1024ULL);
        compositor_ = std::make_unique<Compositor>(*rhi_, *pool_);
        frame_ = makeUniformMidGrayFrame();
    }

    [[nodiscard]] RenderFrameDescriptor compile(const core::VideoRelightSettings& relight,
                                                const core::RationalTime& at,
                                                bool withSplitMatte = false) const {
        core::Project p;
        core::MediaAsset a;
        a.id = core::AssetId("a");
        a.filePath = "a.mp4";
        a.duration = core::RationalTime{60, kFps};
        a.video = core::VideoStreamInfo{kW, kH};
        p.assets.emplace(a.id, a);
        core::Sequence s;
        s.id = core::SequenceId("s");
        s.width = kW;
        s.height = kH;
        core::Track tr;
        tr.id = core::TrackId("v");
        tr.type = core::TrackType::Video;
        core::Clip c;
        c.id = core::ClipId("c");
        c.source = core::MediaClipSource{a.id};
        c.duration = core::RationalTime{60, kFps};
        c.relight = relight;
        c.backgroundRemoval.enabled = withSplitMatte;
        c.backgroundRemoval.feather = 0.0f;
        tr.clips.push_back(c);
        s.tracks.push_back(tr);
        p.sequences.emplace(s.id, s);
        p.activeSequenceId = s.id;

        MatteLookupCallback matteCb;
        if (withSplitMatte) {
            matteCb = [](const core::Clip&, const core::MediaAsset&, const core::RationalTime&)
                -> std::shared_ptr<const R8MattePlane> {
                auto m = std::make_shared<R8MattePlane>();
                m->width = kW;
                m->height = kH;
                m->strideBytes = kW;
                m->r8Pixels.resize(static_cast<std::size_t>(kW) * kH);
                for (std::uint32_t y = 0; y < kH; ++y) {
                    for (std::uint32_t x = 0; x < kW; ++x) {
                        // Top half = foreground person (255), bottom half = background (128 -> keeps
                        // opaque pixels visible if we inspect RGB, or use 255 vs 0!).
                        m->r8Pixels[static_cast<std::size_t>(y) * kW + x] =
                            (x < kW / 2U) ? std::uint8_t{255} : std::uint8_t{64};
                    }
                }
                return m;
            };
        }

        const auto snap = core::SequenceSnapshot::create(p, s.id, 1);
        EXPECT_TRUE(snap.hasValue());
        return RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap.value(), at, kW, kH,
            [&](const core::MediaAsset&, const core::RationalTime&, bool) { return frame_; },
            core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f}, matteCb);
    }

    [[nodiscard]] std::vector<std::uint8_t> render(const core::VideoRelightSettings& relight,
                                                   const core::RationalTime& at = core::RationalTime{0, kFps},
                                                   bool withSplitMatte = false) {
        auto img = compositor_->renderToRgba8(compile(relight, at, withSplitMatte));
        EXPECT_TRUE(img.hasValue()) << (img.hasValue() ? "" : img.error().message);
        return img.hasValue() ? img->pixels : std::vector<std::uint8_t>{};
    }

    std::shared_ptr<media::VideoFrame> frame_;
    std::unique_ptr<RhiContext> rhi_;
    std::unique_ptr<TexturePool> pool_;
    std::unique_ptr<Compositor> compositor_;
};

TEST_F(RelightRenderTest, StrengthZeroAndDisabledAreBitIdentical) {
    core::VideoRelightSettings off;
    const auto base = render(off);
    ASSERT_FALSE(base.empty());

    core::VideoRelightSettings zeroStr;
    zeroStr.enabled = true;
    zeroStr.strength.setStaticValue(0.0f);
    EXPECT_EQ(render(zeroStr), base);

    core::VideoRelightSettings disabled;
    disabled.enabled = false;
    disabled.strength.setStaticValue(0.95f);
    EXPECT_EQ(render(disabled), base);
}

TEST_F(RelightRenderTest, LightPositionProducesExpectedBrightnessDistribution) {
    core::VideoRelightSettings leftLight;
    leftLight.enabled = true;
    leftLight.strength.setStaticValue(1.0f);
    leftLight.position.setStaticValue({0.15f, 0.50f});
    leftLight.color = {1.0f, 1.0f, 1.0f, 1.0f};
    leftLight.size = 0.35f;
    leftLight.softness = 0.5f;
    leftLight.ambient = 0.45f;
    const auto leftImg = render(leftLight);

    const double leftSideLuma = meanLumaBox(leftImg, 16, 60, 100, 120);
    const double rightSideLuma = meanLumaBox(leftImg, 220, 60, 304, 120);
    EXPECT_GT(leftSideLuma, rightSideLuma + 35.0);

    // Move light to the right side -> brightness reverses cleanly
    core::VideoRelightSettings rightLight = leftLight;
    rightLight.position.setStaticValue({0.85f, 0.50f});
    const auto rightImg = render(rightLight);
    EXPECT_GT(meanLumaBox(rightImg, 220, 60, 304, 120),
              meanLumaBox(rightImg, 16, 60, 100, 120) + 35.0);
}

TEST_F(RelightRenderTest, MatteFocusesLightOnSubjectMoreThanBackground) {
    // Centered light: left half has matte=255 (person), right half has matte=64 (background)
    core::VideoRelightSettings rl;
    rl.enabled = true;
    rl.strength.setStaticValue(1.0f);
    rl.position.setStaticValue({0.50f, 0.50f});
    rl.color = {1.0f, 1.0f, 1.0f, 1.0f};
    rl.size = 0.85f;
    rl.softness = 0.6f;
    rl.ambient = 0.45f;
    rl.subjectBoost = 0.90f;

    const auto img = render(rl, core::RationalTime{0, kFps}, /*withSplitMatte=*/true);
    // Symmetric distances from center x=160 -> compare person (x=100..145) vs bg (x=175..220)
    const double personLuma = meanLumaBox(img, 100, 60, 145, 120);
    const double bgLuma = meanLumaBox(img, 175, 60, 220, 120);
    EXPECT_GT(personLuma, bgLuma + 20.0);
}

TEST_F(RelightRenderTest, KeyframedLightMovesSmoothlyAndMatchesAcrossPasses) {
    core::VideoRelightSettings rl;
    rl.enabled = true;
    rl.strength.upsertKeyframe({core::RationalTime{0, kFps}, 1.0f, core::InterpolationMode::Linear});
    rl.position.upsertKeyframe({core::RationalTime{0, kFps}, core::Vec2{0.15f, 0.5f}, core::InterpolationMode::Linear});
    rl.position.upsertKeyframe({core::RationalTime{30, kFps}, core::Vec2{0.85f, 0.5f}, core::InterpolationMode::Linear});
    rl.size = 0.35f;
    rl.ambient = 0.45f;

    const auto t0 = render(rl, core::RationalTime{0, kFps});
    const auto t1 = render(rl, core::RationalTime{30, kFps});
    EXPECT_GT(meanLumaBox(t0, 20, 60, 90, 120), meanLumaBox(t1, 20, 60, 90, 120) + 25.0);
    EXPECT_GT(meanLumaBox(t1, 230, 60, 300, 120), meanLumaBox(t0, 230, 60, 300, 120) + 25.0);

    // Deterministic preview == export descriptor parity
    const auto d1 = compile(rl, core::RationalTime{15, kFps});
    const auto d2 = compile(rl, core::RationalTime{15, kFps});
    ASSERT_TRUE(d1.layers[0].relight.has_value());
    ASSERT_TRUE(d2.layers[0].relight.has_value());
    EXPECT_NEAR(d1.layers[0].relight->position.x, d2.layers[0].relight->position.x, 1e-6f);
    EXPECT_NEAR(d1.layers[0].relight->strength, d2.layers[0].relight->strength, 1e-6f);
}

} // namespace
} // namespace cutpro::render
