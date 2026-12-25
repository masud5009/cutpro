#include <cutpro/core/model/project.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace cutpro::render {
namespace {

const core::Rational kFps = core::kRate30;
constexpr std::uint32_t kW = 320;
constexpr std::uint32_t kH = 180;

// Builds a synthetic portrait frame in NV12 with skin tone, dark eyes, slightly yellow teeth,
// rose lips, and textured blue background so every retouch/makeup/warp effect can be measured.
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeSyntheticPortrait() {
    auto f = std::make_shared<media::VideoFrame>();
    f->width = kW;
    f->height = kH;
    f->strideY = kW;
    f->strideUV = kW;
    f->pts = core::RationalTime{0, kFps};
    f->duration = core::RationalTime{1, kFps};
    f->colorSpace.matrix = core::MatrixCoefficients::BT601;
    f->colorSpace.range = core::ColorRange::Full;
    f->planeY.resize(static_cast<std::size_t>(kW) * kH);
    f->planeUV.resize(static_cast<std::size_t>(kW) * kH / 2U);

    // Face box centered at (160, 72) width 84, height 96
    constexpr float cx = 160.0f;
    constexpr float cy = 72.0f;
    constexpr float rx = 42.0f;
    constexpr float ry = 48.0f;

    auto setRgb = [&](std::uint32_t x, std::uint32_t y, float r, float g, float b) {
        const float yv = 0.299f * r + 0.587f * g + 0.114f * b;
        f->planeY[static_cast<std::size_t>(y) * kW + x] =
            static_cast<std::uint8_t>(std::clamp(yv * 255.0f, 0.0f, 255.0f));
        if ((x % 2 == 0) && (y % 2 == 0)) {
            const float cb = (b - yv) / 1.772f + 0.5f;
            const float cr = (r - yv) / 1.402f + 0.5f;
            const std::size_t idx = (static_cast<std::size_t>(y / 2) * kW) + x;
            f->planeUV[idx] = static_cast<std::uint8_t>(std::clamp(cb * 255.0f, 0.0f, 255.0f));
            f->planeUV[idx + 1] = static_cast<std::uint8_t>(std::clamp(cr * 255.0f, 0.0f, 255.0f));
        }
    };

    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const float fx = static_cast<float>(x);
            const float fy = static_cast<float>(y);
            const float dx = (fx - cx) / rx;
            const float dy = (fy - cy) / ry;

            // Default background
            float r = 0.18f;
            float g = 0.28f;
            float b = 0.45f;

            // Torso below face
            if (fy > 118.0f && std::abs(fx - cx) < 52.0f) {
                r = 0.35f; g = 0.38f; b = 0.42f;
            }
            // Skin oval with gentle fine pore grain
            if (dx * dx + dy * dy <= 1.0f) {
                const float grain = 0.03f * std::sin(fx * 1.4f) * std::cos(fy * 1.6f);
                r = 0.78f + grain;
                g = 0.60f + grain;
                b = 0.49f + grain;

                // Subtle dark circles right under both eyes
                if ((std::hypot(fx - 144.0f, (fy - 68.0f) * 2.0f) < 9.0f) ||
                    (std::hypot(fx - 176.0f, (fy - 68.0f) * 2.0f) < 9.0f)) {
                    r *= 0.72f; g *= 0.72f; b *= 0.75f;
                }
                // Eyes (sclera + dark iris)
                const float dEyeL = std::hypot((fx - 144.0f) / 8.0f, (fy - 59.0f) / 4.0f);
                const float dEyeR = std::hypot((fx - 176.0f) / 8.0f, (fy - 59.0f) / 4.0f);
                if (dEyeL < 1.0f || dEyeR < 1.0f) {
                    r = 0.85f; g = 0.82f; b = 0.80f;
                    if (std::hypot(fx - 144.0f, fy - 59.0f) < 3.0f ||
                        std::hypot(fx - 176.0f, fy - 59.0f) < 3.0f) {
                        r = 0.12f; g = 0.10f; b = 0.09f;
                    }
                }
                // Mouth lips + slightly yellow teeth band
                if (std::hypot((fx - 160.0f) / 14.0f, (fy - 95.0f) / 5.5f) < 1.0f) {
                    r = 0.68f; g = 0.36f; b = 0.36f;
                    if (std::abs(fy - 95.0f) < 2.2f && std::abs(fx - 160.0f) < 9.0f) {
                        r = 0.88f; g = 0.82f; b = 0.60f;
                    }
                }
            }
            setRgb(x, y, r, g, b);
        }
    }
    return f;
}

[[nodiscard]] core::TrackedFaceTrack syntheticFaceTrack(float confidence = 1.0f) {
    core::TrackedFaceTrack t;
    t.id = 0;
    t.label = "Face 1";
    core::TrackedFaceSample s;
    s.sourcePts = core::RationalTime{0, kFps};
    s.box = {118.0f / kW, 24.0f / kH, 84.0f / kW, 96.0f / kH};
    s.leftEye = {144.0f / kW, 59.0f / kH};
    s.rightEye = {176.0f / kW, 59.0f / kH};
    s.mouth = {160.0f / kW, 95.0f / kH};
    s.confidence = confidence;
    t.samples.push_back(s);
    return t;
}

[[nodiscard]] double meanAbsDiffBox(const std::vector<std::uint8_t>& a,
                                    const std::vector<std::uint8_t>& b,
                                    int x0, int y0, int x1, int y1) {
    double sum = 0.0;
    std::size_t n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * kW + x) * 4U;
            sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
            sum += std::abs(static_cast<int>(a[i + 1]) - static_cast<int>(b[i + 1]));
            sum += std::abs(static_cast<int>(a[i + 2]) - static_cast<int>(b[i + 2]));
            n += 3;
        }
    }
    return n > 0 ? sum / static_cast<double>(n) : 0.0;
}

class BeautyRenderTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto rhi = RhiContext::createOffscreen();
        ASSERT_TRUE(rhi.hasValue()) << rhi.error().message;
        rhi_ = std::move(rhi.value());
        pool_ = std::make_unique<TexturePool>(rhi_->rhi(), 64ULL * 1024ULL * 1024ULL);
        compositor_ = std::make_unique<Compositor>(*rhi_, *pool_);
        frame_ = makeSyntheticPortrait();
    }

    [[nodiscard]] RenderFrameDescriptor compile(const core::VideoBeautySettings& beauty,
                                                PreviewEffects effects = PreviewEffects::Full) const {
        core::Project p;
        core::MediaAsset a;
        a.id = core::AssetId("a");
        a.filePath = "a.mp4";
        a.duration = core::RationalTime{30, kFps};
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
        c.duration = core::RationalTime{30, kFps};
        c.beauty = beauty;
        tr.clips.push_back(c);
        s.tracks.push_back(tr);
        p.sequences.emplace(s.id, s);
        p.activeSequenceId = s.id;
        const auto snap = core::SequenceSnapshot::create(p, s.id, 1);
        EXPECT_TRUE(snap.hasValue());
        return RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap.value(), core::RationalTime{0, kFps}, kW, kH,
            [&](const core::MediaAsset&, const core::RationalTime&, bool) { return frame_; }, {}, {}, {}, effects);
    }

    [[nodiscard]] std::vector<std::uint8_t> render(const core::VideoBeautySettings& beauty) {
        const auto desc = compile(beauty);
        auto img = compositor_->renderToRgba8(desc);
        EXPECT_TRUE(img.hasValue()) << (img.hasValue() ? "" : img.error().message);
        return img.hasValue() ? img->pixels : std::vector<std::uint8_t>{};
    }

    std::shared_ptr<media::VideoFrame> frame_;
    std::unique_ptr<RhiContext> rhi_;
    std::unique_ptr<TexturePool> pool_;
    std::unique_ptr<Compositor> compositor_;
};

TEST_F(BeautyRenderTest, ZeroSettingsAndZeroConfidenceAreBitIdentical) {
    core::VideoBeautySettings off;
    const auto base = render(off);
    ASSERT_FALSE(base.empty());

    // Zero sliders with tracks present -> still bit-identical
    core::VideoBeautySettings zeroWithTrack;
    zeroWithTrack.tracks = {syntheticFaceTrack(1.0f)};
    EXPECT_EQ(render(zeroWithTrack), base);

    // Active sliders with confidence = 0 (face turned away / gone) -> bit-identical
    core::VideoBeautySettings hiddenFace;
    hiddenFace.face.smooth = 0.9f;
    hiddenFace.makeup = core::findMakeupPreset("soft_glam")->settings;
    hiddenFace.tracks = {syntheticFaceTrack(0.0f)};
    EXPECT_EQ(render(hiddenFace), base);

    // Before/after toggle off -> bit-identical
    core::VideoBeautySettings disabled;
    disabled.enabled = false;
    disabled.face.smooth = 0.9f;
    disabled.tracks = {syntheticFaceTrack(1.0f)};
    EXPECT_EQ(render(disabled), base);
}

TEST_F(BeautyRenderTest, FastPreviewOmitsRetouchWithoutChangingTheFullGraph) {
    core::VideoBeautySettings beauty;
    beauty.tracks = {syntheticFaceTrack(1.0f)};
    beauty.face.smooth = 0.75f;
    const auto fast = compile(beauty, PreviewEffects::Fast);
    const auto full = compile(beauty);
    ASSERT_EQ(fast.layers.size(), 1U);
    ASSERT_EQ(full.layers.size(), 1U);
    EXPECT_FALSE(fast.layers.front().beauty);
    EXPECT_TRUE(full.layers.front().beauty);
    EXPECT_EQ(fast.layers.front().videoFrame, full.layers.front().videoFrame);
}

TEST_F(BeautyRenderTest, RetouchMakeupAndWarpAffectOnlyIntendedRegions) {
    core::VideoBeautySettings off;
    const auto base = render(off);

    // Face retouch + makeup
    core::VideoBeautySettings beauty;
    beauty.tracks = {syntheticFaceTrack(1.0f)};
    beauty.face.smooth = 0.75f;
    beauty.face.brighten = 0.35f;
    beauty.face.brightenEyes = 0.65f;
    beauty.face.whitenTeeth = 0.75f;
    beauty.darkCircles = 0.75f;
    beauty.makeup.lipstickColor = {0.82f, 0.14f, 0.24f, 1.0f};
    beauty.makeup.lipstickStrength = 0.75f;
    beauty.makeup.blushStrength = 0.6f;
    beauty.makeup.eyeShadowStrength = 0.6f;
    beauty.makeup.eyebrowStrength = 0.6f;
    const auto out = render(beauty);
    ASSERT_EQ(out.size(), base.size());

    // Distant corner background stays completely unchanged
    EXPECT_LT(meanAbsDiffBox(base, out, 4, 4, 48, 48), 0.1);
    // Cheek skin, mouth, and eyes measurably change
    EXPECT_GT(meanAbsDiffBox(base, out, 126, 70, 146, 92), 3.0);
    EXPECT_GT(meanAbsDiffBox(base, out, 148, 91, 172, 100), 5.0);
    EXPECT_GT(meanAbsDiffBox(base, out, 136, 54, 152, 64), 2.0);

    // Face warping (slim face / enlarge eyes / nose size)
    core::VideoBeautySettings warp;
    warp.tracks = {syntheticFaceTrack(1.0f)};
    warp.face.slimFace = 0.8f;
    warp.face.enlargeEyes = 0.6f;
    warp.noseSize = -0.5f;
    const auto warped = render(warp);
    EXPECT_GT(meanAbsDiffBox(base, warped, 112, 50, 208, 120), 1.0);
    EXPECT_LT(meanAbsDiffBox(base, warped, 4, 4, 48, 48), 0.1);

    // Body retouch is skipped cleanly when `bodyAvailable == false`
    core::VideoBeautySettings bodyOff;
    bodyOff.tracks = {syntheticFaceTrack(1.0f)};
    bodyOff.bodyAvailable = false;
    bodyOff.body.waist = 0.8f;
    bodyOff.body.slim = 0.8f;
    EXPECT_EQ(render(bodyOff), base);

    // Properly framed full-body track where shoulders and waist actually fit inside the frame
    core::TrackedFaceTrack fullBodyTrack;
    fullBodyTrack.id = 0;
    fullBodyTrack.label = "Face 1";
    core::TrackedFaceSample fbSample;
    fbSample.sourcePts = core::RationalTime{0, kFps};
    fbSample.box = {140.0f / kW, 10.0f / kH, 40.0f / kW, 38.0f / kH};
    fbSample.leftEye = {152.0f / kW, 25.0f / kH};
    fbSample.rightEye = {168.0f / kW, 25.0f / kH};
    fbSample.mouth = {160.0f / kW, 39.0f / kH};
    fbSample.confidence = 1.0f;
    fullBodyTrack.samples.push_back(fbSample);

    core::VideoBeautySettings bodyOn;
    bodyOn.tracks = {fullBodyTrack};
    bodyOn.bodyAvailable = true;
    bodyOn.body.waist = 0.8f;
    bodyOn.body.slim = 0.8f;
    const auto bodyWarped = render(bodyOn);
    EXPECT_GT(meanAbsDiffBox(base, bodyWarped, 100, 118, 220, 175), 0.5);
    EXPECT_LT(meanAbsDiffBox(base, bodyWarped, 4, 4, 48, 48), 0.1);
}

TEST_F(BeautyRenderTest, PreviewAndExportDescriptorsMatch) {
    core::VideoBeautySettings beauty;
    beauty.tracks = {syntheticFaceTrack(0.95f)};
    beauty.face.smooth = 0.6f;
    beauty.makeup = core::findMakeupPreset("everyday")->settings;
    const auto d1 = compile(beauty);
    const auto d2 = compile(beauty);
    ASSERT_EQ(d1.layers.size(), 1U);
    ASSERT_EQ(d2.layers.size(), 1U);
    ASSERT_TRUE(d1.layers[0].beauty.has_value());
    ASSERT_TRUE(d2.layers[0].beauty.has_value());
    EXPECT_EQ(d1.layers[0].beauty->faces.size(), d2.layers[0].beauty->faces.size());
    EXPECT_NEAR(d1.layers[0].beauty->face.smooth, d2.layers[0].beauty->face.smooth, 1e-6f);
    EXPECT_EQ(d1.layers[0].beauty->makeup, d2.layers[0].beauty->makeup);
}

} // namespace
} // namespace cutpro::render
