#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

namespace cutpro::render {
namespace {

// Builds a 4-quadrant RGBA8 test frame:
//   Top-Left  = Pure Red    (240,  20,  20)
//   Top-Right = Pure Green  ( 20, 235,  30)
//   Bot-Left  = Pure Blue   ( 25,  40, 240)
//   Bot-Right = Pure Yellow (240, 230,  20)
[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeFourQuadrantRgba(std::uint32_t w,
                                                                   std::uint32_t h) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->referenceCanvasWidth = static_cast<float>(w);
    img->referenceCanvasHeight = static_cast<float>(h);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(w) * h * 4U, 255U);

    for (std::uint32_t y = 0; y < h; ++y) {
        const bool bottom = (y >= h / 2U);
        for (std::uint32_t x = 0; x < w; ++x) {
            const bool right = (x >= w / 2U);
            std::array<std::uint8_t, 4> c{240, 20, 20, 255};
            if (!bottom && right) {
                c = {20, 235, 30, 255};
            } else if (bottom && !right) {
                c = {25, 40, 240, 255};
            } else if (bottom && right) {
                c = {240, 230, 20, 255};
            }
            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            img->premulRgbaPixels[idx + 0] = c[0];
            img->premulRgbaPixels[idx + 1] = c[1];
            img->premulRgbaPixels[idx + 2] = c[2];
            img->premulRgbaPixels[idx + 3] = c[3];
        }
    }
    return img;
}

// Builds a Full-Range BT.709 NV12 frame with Left = Vivid Red, Right = Vivid Blue,
// Top = Bright, Bottom = Dark so both Flip H and Flip V are uniquely distinguishable!
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeSplitHorizontalVerticalNv12(
    std::uint32_t w,
    std::uint32_t h) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->width = w;
    vf->height = h;
    vf->format = media::VideoPixelFormat::NV12;
    vf->strideY = w;
    vf->strideUV = w;
    vf->colorSpace = core::ColorSpace{
        core::ColorPrimaries::BT709,
        core::TransferCharacteristics::BT709,
        core::MatrixCoefficients::BT709,
        core::ColorRange::Full,
    };
    vf->planeY.resize(static_cast<std::size_t>(w) * h, 128U);
    vf->planeUV.resize(static_cast<std::size_t>(w) * (h / 2U), 128U);

    for (std::uint32_t y = 0; y < h; ++y) {
        const bool bottom = (y >= h / 2U);
        const std::uint8_t luma = bottom ? 70U : 210U;
        for (std::uint32_t x = 0; x < w; ++x) {
            vf->planeY[static_cast<std::size_t>(y) * w + x] = luma;
        }
    }
    for (std::uint32_t uvY = 0; uvY < h / 2U; ++uvY) {
        for (std::uint32_t uvX = 0; uvX < w / 2U; ++uvX) {
            const bool right = (uvX >= w / 4U);
            const std::size_t idx = static_cast<std::size_t>(uvY) * w + uvX * 2U;
            // Left: Red-biased (Cb=90, Cr=220); Right: Blue-biased (Cb=220, Cr=90)
            vf->planeUV[idx + 0] = right ? 220U : 90U;
            vf->planeUV[idx + 1] = right ? 90U : 220U;
        }
    }
    return vf;
}

TEST(FlipAndCanvasBgRenderTest,
     FlipHorizontalAndVerticalMirrorCleanlyAroundClipCenterIncludingOffCenterAnchor) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 128;
    constexpr std::uint32_t kH = 128;
    const auto quadImg = makeFourQuadrantRgba(kW, kH);

    auto renderWithFlip = [&](bool flipH,
                              bool flipV,
                              core::Vec2 anchor = {0.5f, 0.5f},
                              core::Vec2 scale = {1.0f, 1.0f}) {
        RenderFrameDescriptor desc;
        desc.targetWidth = kW;
        desc.targetHeight = kH;
        LayerRenderItem item;
        item.rgbaFrame = quadImg;
        item.fitMode = SpatialFitMode::Fit;
        item.transform.flipHorizontal = flipH;
        item.transform.flipVertical = flipV;
        item.transform.anchor = anchor;
        item.transform.scale = scale;
        desc.layers.push_back(std::move(item));
        auto rb = comp.renderToRgba8(desc);
        EXPECT_TRUE(rb.hasValue()) << rb.error().message;
        return rb.value();
    };

    const auto normImg = renderWithFlip(false, false);
    const auto flipHImg = renderWithFlip(true, false);
    const auto flipVImg = renderWithFlip(false, true);
    const auto flipHVImg = renderWithFlip(true, true);

    // Normal: TL=Red, TR=Green, BL=Blue, BR=Yellow
    EXPECT_GT(normImg.pixelAt(32, 32)[0], 220);
    EXPECT_GT(normImg.pixelAt(96, 32)[1], 220);
    EXPECT_GT(normImg.pixelAt(32, 96)[2], 220);
    EXPECT_GT(normImg.pixelAt(96, 96)[0], 220);
    EXPECT_GT(normImg.pixelAt(96, 96)[1], 210);

    // Flip H: TL=Green, TR=Red, BL=Yellow, BR=Blue
    EXPECT_GT(flipHImg.pixelAt(32, 32)[1], 220);
    EXPECT_LT(flipHImg.pixelAt(32, 32)[0], 40);
    EXPECT_GT(flipHImg.pixelAt(96, 32)[0], 220);
    EXPECT_GT(flipHImg.pixelAt(32, 96)[0], 220);
    EXPECT_GT(flipHImg.pixelAt(32, 96)[1], 210);
    EXPECT_GT(flipHImg.pixelAt(96, 96)[2], 220);

    // Flip V: TL=Blue, TR=Yellow, BL=Red, BR=Green
    EXPECT_GT(flipVImg.pixelAt(32, 32)[2], 220);
    EXPECT_GT(flipVImg.pixelAt(96, 32)[0], 220);
    EXPECT_GT(flipVImg.pixelAt(96, 32)[1], 210);
    EXPECT_GT(flipVImg.pixelAt(32, 96)[0], 220);
    EXPECT_GT(flipVImg.pixelAt(96, 96)[1], 220);

    // Flip H + V: TL=Yellow, BR=Red
    EXPECT_GT(flipHVImg.pixelAt(32, 32)[0], 220);
    EXPECT_GT(flipHVImg.pixelAt(32, 32)[1], 210);
    EXPECT_GT(flipHVImg.pixelAt(96, 96)[0], 220);
    EXPECT_LT(flipHVImg.pixelAt(96, 96)[1], 40);

    // Off-center anchor `(0.0, 0.0)` with `scale = 0.5`:
    // Quad occupies exact `[0..64) x [0..64)` both unflipped and flipped (never flips outside `[0..64)`)!
    const auto offCenterUnflipped = renderWithFlip(false, false, {0.0f, 0.0f}, {0.5f, 0.5f});
    const auto offCenterFlippedH = renderWithFlip(true, false, {0.0f, 0.0f}, {0.5f, 0.5f});
    EXPECT_GT(offCenterUnflipped.pixelAt(16, 16)[0], 220); // Left half of placed quad = Red
    EXPECT_GT(offCenterFlippedH.pixelAt(16, 16)[1], 220);  // Flipped in-place: Left half = Green!
    EXPECT_GT(offCenterFlippedH.pixelAt(48, 16)[0], 220);  // Right half of placed quad = Red!
    EXPECT_EQ(offCenterFlippedH.pixelAt(96, 96)[0], 0);    // Outside `[0..64)` stays untouched black!
}

TEST(FlipAndCanvasBgRenderTest,
     Vertical9x16CanvasSupportsFitFillCustomSolidColorAndGaussianBlurBackdrop) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // 16:9 (`320x180`) NV12 clip placed inside a 9:16 (`180x320`) vertical sequence!
    const auto nv12Frame = makeSplitHorizontalVerticalNv12(320, 180);

    core::Project proj;
    core::MediaAsset asset;
    asset.id = core::AssetId{"a_16x9"};
    asset.filePath = "wide.mp4";
    asset.duration = core::RationalTime{60, core::kRate30};
    asset.video = core::VideoStreamInfo{
        320, 180, core::kRate30, false, "nv12", "h264", nv12Frame->colorSpace};
    proj.assets.emplace(asset.id, asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_9x16"};
    seq.width = 180;
    seq.height = 320;
    seq.aspectLabel = "9:16";
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip clip;
    clip.id = core::ClipId{"c1"};
    clip.source = core::MediaClipSource{asset.id};
    clip.duration = core::RationalTime{60, core::kRate30};
    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    auto lookup = [&](const core::MediaAsset&, const core::RationalTime&, bool) {
        return nv12Frame;
    };

    // Case 1: `Fit` + Custom Royal Blue Solid Canvas Background `(30, 64, 175)`
    proj.sequences.at(seq.id).defaultScalingMode = core::CanvasFitMode::Fit;
    proj.sequences.at(seq.id).background = core::CanvasBackgroundSettings{
        core::CanvasBackgroundMode::SolidColor,
        core::ColorRGBA{30.0f / 255.0f, 64.0f / 255.0f, 175.0f / 255.0f, 1.0f},
        0.65f,
        0.12f,
    };
    {
        const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1).value();
        const auto desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap, core::RationalTime{0, core::kRate30}, 180, 320, lookup);
        const auto img = comp.renderToRgba8(desc).value();

        // Top & bottom letterbox bars (`y = 20`, `y = 300`) match Royal Blue `(30, 64, 175)`!
        const auto topBar = img.pixelAt(90, 20);
        const auto botBar = img.pixelAt(90, 300);
        EXPECT_NEAR(topBar[0], 30, 2);
        EXPECT_NEAR(topBar[1], 64, 2);
        EXPECT_NEAR(topBar[2], 175, 2);
        EXPECT_NEAR(botBar[2], 175, 2);

        // Center foreground (`y = 145`): Left (`x = 40`) is Red-dominant, Right (`x = 140`) is Blue-dominant!
        EXPECT_GT(img.pixelAt(40, 145)[0], img.pixelAt(40, 145)[2] + 80);
        EXPECT_GT(img.pixelAt(140, 145)[2], img.pixelAt(140, 145)[0] + 80);
    }

    // Case 2: `Fill` scaling fills the entire `180x320` vertical canvas from top (`y = 20`) to bottom (`y = 300`)!
    proj.sequences.at(seq.id).defaultScalingMode = core::CanvasFitMode::Fill;
    {
        const auto snap = core::SequenceSnapshot::create(proj, seq.id, 2).value();
        const auto desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap, core::RationalTime{0, core::kRate30}, 180, 320, lookup);
        const auto img = comp.renderToRgba8(desc).value();

        // Top (`y = 20`, bright half of source) is Red on left (`x = 40`), NOT solid blue!
        EXPECT_GT(img.pixelAt(40, 20)[0], 200);
        EXPECT_GT(img.pixelAt(40, 20)[0], img.pixelAt(40, 20)[2] + 80);
    }

    // Case 3: `Fit` + `BlurBackdrop` fills top/bottom bars with a smooth Gaussian-blurred copy of the clip!
    proj.sequences.at(seq.id).defaultScalingMode = core::CanvasFitMode::Fit;
    proj.sequences.at(seq.id).background.mode = core::CanvasBackgroundMode::BlurBackdrop;
    proj.sequences.at(seq.id).background.blurStrength = 0.85f;
    proj.sequences.at(seq.id).background.backdropDarken = 0.12f;
    {
        const auto snap = core::SequenceSnapshot::create(proj, seq.id, 3).value();
        const auto desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap, core::RationalTime{0, core::kRate30}, 180, 320, lookup);
        ASSERT_EQ(desc.layers.size(), 2U);
        EXPECT_TRUE(desc.layers[0].isBlurBackdrop);

        const auto img = comp.renderToRgba8(desc).value();

        // Top bar (`y = 30`) reflects source colors (Left Red-warm, Right Blue-cool, non-black!)
        const auto topLeftBlur = img.pixelAt(25, 30);
        const auto topRightBlur = img.pixelAt(155, 30);
        EXPECT_GT(topLeftBlur[0], 100);
        EXPECT_GT(topLeftBlur[0], topLeftBlur[2] + 40);
        EXPECT_GT(topRightBlur[2], 100);

        // Verify Gaussian blur smoothed the sharp center boundary (`x = 89 -> 90`):
        // Foreground (`y = 145`) jumps sharply across `x = 88..92`, whereas blurred backdrop (`y = 30`) transitions smoothly!
        const int fgStepR = std::abs(static_cast<int>(img.pixelAt(86, 145)[0]) -
                                     static_cast<int>(img.pixelAt(94, 145)[0]));
        const int blurStepR = std::abs(static_cast<int>(img.pixelAt(86, 30)[0]) -
                                       static_cast<int>(img.pixelAt(94, 30)[0]));
        EXPECT_GT(fgStepR, 90);
        EXPECT_LT(blurStepR, fgStepR / 3);
    }
}

} // namespace
} // namespace cutpro::render
