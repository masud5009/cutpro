#include <cutpro/core/model/clip_animation.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/media/decode/video_frame.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace cutpro::render {
namespace {

[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeSolidRgbaFrame(std::uint32_t w,
                                                                 std::uint32_t h,
                                                                 std::uint8_t r,
                                                                 std::uint8_t g,
                                                                 std::uint8_t b,
                                                                 std::uint8_t a = 255) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->referenceCanvasWidth = static_cast<float>(w);
    img->referenceCanvasHeight = static_cast<float>(h);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(w) * h * 4U);
    for (std::size_t i = 0; i < img->premulRgbaPixels.size(); i += 4U) {
        img->premulRgbaPixels[i + 0] = r;
        img->premulRgbaPixels[i + 1] = g;
        img->premulRgbaPixels[i + 2] = b;
        img->premulRgbaPixels[i + 3] = a;
    }
    return img;
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeBrightNv12Frame(std::uint32_t w,
                                                                     std::uint32_t h) {
    auto f = std::make_shared<media::VideoFrame>();
    f->width = w;
    f->height = h;
    f->format = media::VideoPixelFormat::NV12;
    f->strideY = w;
    f->strideUV = w;
    f->pts = core::RationalTime{0, core::kRate30};
    f->duration = core::RationalTime{1, core::kRate30};
    f->planeY.assign(static_cast<std::size_t>(w) * h, 210U);
    f->planeUV.assign(static_cast<std::size_t>(w) * (h / 2U), 128U);
    for (std::size_t i = 0; i + 1U < f->planeUV.size(); i += 2U) {
        f->planeUV[i + 0] = 90U;  // Cb
        f->planeUV[i + 1] = 185U; // Cr (warm coral-orange)
    }
    return f;
}

[[nodiscard]] int computeMaxChannelDiff(const ReadbackRgbaFrame& a, const ReadbackRgbaFrame& b) {
    int maxDiff = 0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const auto pa = a.pixelAt(x, y);
            const auto pb = b.pixelAt(x, y);
            for (int ch = 0; ch < 4; ++ch) {
                maxDiff = std::max(
                    maxDiff, std::abs(static_cast<int>(pa[ch]) - static_cast<int>(pb[ch])));
            }
        }
    }
    return maxDiff;
}

[[nodiscard]] double computeMeanLuma(const ReadbackRgbaFrame& f) {
    double sum = 0.0;
    for (std::uint32_t y = 0; y < f.height; ++y) {
        for (std::uint32_t x = 0; x < f.width; ++x) {
            const auto p = f.pixelAt(x, y);
            sum += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
        }
    }
    return sum / static_cast<double>(std::max<std::size_t>(1U, f.width * f.height));
}

TEST(ClipAnimation3DRenderTest, Zero3DTiltMatchesBaseline2DOrthographicPathWithin1Ulp) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    const auto card = makeSolidRgbaFrame(320, 180, 240, 240, 245, 255);

    RenderFrameDescriptor orthoDesc;
    orthoDesc.targetWidth = 320;
    orthoDesc.targetHeight = 180;
    LayerRenderItem baseLayer;
    baseLayer.rgbaFrame = card;
    baseLayer.fitMode = SpatialFitMode::Fit;
    baseLayer.transform.scale = core::Vec2{0.65f, 0.65f};
    baseLayer.transform.rotationDegrees = 14.0f;
    baseLayer.transform.perspectiveStrength = 0.0f;
    orthoDesc.layers = {baseLayer};

    RenderFrameDescriptor zeroAnglePerspDesc = orthoDesc;
    zeroAnglePerspDesc.layers[0].transform.perspectiveStrength = 1.75f;
    zeroAnglePerspDesc.layers[0].transform.rotateXDegrees = 0.0f;
    zeroAnglePerspDesc.layers[0].transform.rotateYDegrees = 0.0f;
    zeroAnglePerspDesc.layers[0].transform.zDepthOffset = 0.0f;

    const auto orthoRes = comp.renderToRgba8(orthoDesc);
    const auto perspZeroRes = comp.renderToRgba8(zeroAnglePerspDesc);
    ASSERT_TRUE(orthoRes.hasValue()) << orthoRes.error().message;
    ASSERT_TRUE(perspZeroRes.hasValue()) << perspZeroRes.error().message;

    EXPECT_LE(computeMaxChannelDiff(orthoRes.value(), perspZeroRes.value()), 1);
}

TEST(ClipAnimation3DRenderTest, True3DPerspectiveYawProducesAsymmetricTrapezoidForeshortening) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 320;
    constexpr std::uint32_t kH = 180;
    const auto whiteRect = makeSolidRgbaFrame(kW, kH, 245, 245, 245, 255);

    RenderFrameDescriptor desc;
    desc.targetWidth = kW;
    desc.targetHeight = kH;
    LayerRenderItem item;
    item.rgbaFrame = whiteRect;
    item.fitMode = SpatialFitMode::Fit;
    item.transform.scale = core::Vec2{0.55f, 0.55f};
    item.transform.rotateYDegrees = 38.0f;
    item.transform.perspectiveStrength = 1.6f;
    desc.layers = {item};

    const auto res = comp.renderToRgba8(desc);
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    const ReadbackRgbaFrame& img = res.value();

    auto countLitRowsInColumn = [&](std::uint32_t x) -> int {
        int count = 0;
        for (std::uint32_t y = 0; y < kH; ++y) {
            if (img.pixelAt(x, y)[0] > 160) {
                ++count;
            }
        }
        return count;
    };

    // Sample symmetric columns left (`x = 118`) and right (`x = 202`) around center `x = 160`.
    // Under pure 2D affine scale, both columns would have identical vertical height; under true
    // 3D perspective (`wClip = zCam / focalPx`), one side is closer to the camera (taller) and
    // the opposite side recedes into depth (shorter)!
    const int leftHeightPx = countLitRowsInColumn(118);
    const int rightHeightPx = countLitRowsInColumn(202);
    EXPECT_GT(leftHeightPx, 40);
    EXPECT_GT(rightHeightPx, 40);
    EXPECT_GE(std::abs(leftHeightPx - rightHeightPx), 8)
        << "Expected genuine 3D perspective foreshortening: left=" << leftHeightPx
        << " right=" << rightHeightPx;
}

TEST(ClipAnimation3DRenderTest,
     UniversalAnimationsCompileAndRenderOnVideoNv12AndStickerLayersPlusMatteParallax) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    core::Project proj;
    core::MediaAsset vidAsset;
    vidAsset.id = core::AssetId{"asset_vid"};
    vidAsset.kind = core::MediaKind::Video;
    vidAsset.duration = core::RationalTime{90, core::kRate30};
    vidAsset.video = core::VideoStreamInfo{320, 180, core::kRate30, false, "nv12", {}};
    proj.assets.emplace(vidAsset.id, vidAsset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_anim_render"};
    seq.width = 320;
    seq.height = 180;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip vClip;
    vClip.id = core::ClipId{"c_vid"};
    vClip.source = core::MediaClipSource{vidAsset.id};
    vClip.duration = core::RationalTime{60, core::kRate30};
    vClip.animation.inAnimation.type = core::ClipInOutAnimationType::BounceIn;
    vClip.animation.inAnimation.duration = core::RationalTime{24, core::kRate30};
    vClip.animation.comboAnimation.type = core::ClipComboAnimationType::Zoom3DIn;
    vClip.animation.comboAnimation.intensity = 1.0f;
    v1.clips.push_back(vClip);

    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::Clip sClip;
    sClip.id = core::ClipId{"c_stk"};
    core::StickerClipSource stkSrc;
    stkSrc.stickerId = "builtin:subscribe_badge";
    sClip.source = stkSrc;
    sClip.duration = core::RationalTime{60, core::kRate30};
    sClip.animation.inAnimation.type = core::ClipInOutAnimationType::SlideLeft;
    sClip.animation.inAnimation.duration = core::RationalTime{20, core::kRate30};
    sClip.animation.comboAnimation.type = core::ClipComboAnimationType::CameraSway;
    v2.clips.push_back(sClip);

    seq.tracks = {v1, v2};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto nv12Frame = makeBrightNv12Frame(320, 180);
    auto frameLookup = [&](const core::MediaAsset&,
                           const core::RationalTime&) -> std::shared_ptr<const media::VideoFrame> {
        return nv12Frame;
    };

    const auto d0 = RenderGraphCompiler::compileForTargetSize(
        *snap.value(), core::RationalTime{1, core::kRate30}, 320, 180, frameLookup);
    const auto dMid = RenderGraphCompiler::compileForTargetSize(
        *snap.value(), core::RationalTime{30, core::kRate30}, 320, 180, frameLookup);
    ASSERT_EQ(d0.layers.size(), 2U);
    ASSERT_EQ(dMid.layers.size(), 2U);

    // Early frame is mid-BounceIn / SlideLeft; mid frame has larger Zoom3DIn scale!
    EXPECT_LT(d0.layers[0].opacity, dMid.layers[0].opacity);
    EXPECT_GT(dMid.layers[0].transform.scale.x, 1.05f);

    const auto r0 = comp.renderToRgba8(d0);
    const auto rMid = comp.renderToRgba8(dMid);
    ASSERT_TRUE(r0.hasValue()) << r0.error().message;
    ASSERT_TRUE(rMid.hasValue()) << rMid.error().message;
    EXPECT_GT(computeMeanLuma(rMid.value()), computeMeanLuma(r0.value()) + 15.0);

    // Verify AI R8 matte foreground parallax boost when `Zoom3DIn` is active
    auto matte = std::make_shared<R8MattePlane>();
    matte->width = 320;
    matte->height = 180;
    matte->strideBytes = 320;
    matte->r8Pixels.assign(320U * 180U, 255U);
    proj.sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval.enabled = true;
    const auto snapMatte = core::SequenceSnapshot::create(proj, seq.id, 2);
    ASSERT_TRUE(snapMatte.hasValue());

    const auto dWithMatte = RenderGraphCompiler::compileForTargetSizeWithHints(
        *snapMatte.value(),
        core::RationalTime{30, core::kRate30},
        320,
        180,
        [&](const core::MediaAsset&,
            const core::RationalTime&,
            bool) -> std::shared_ptr<const media::VideoFrame> { return nv12Frame; },
        core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
        [&](const core::Clip&,
            const core::MediaAsset&,
            const core::RationalTime&) -> std::shared_ptr<const R8MattePlane> { return matte; });
    ASSERT_EQ(dWithMatte.layers.size(), 2U);
    EXPECT_GT(dWithMatte.layers[0].transform.scale.x, dMid.layers[0].transform.scale.x + 0.01f);
}

TEST(ClipAnimation3DRenderTest,
     BuiltInStickersAndAnimatedElementsLoadValidRgbaAndAdvanceFrames) {
    StickerCache cache(32ULL * 1024ULL * 1024ULL);
    const auto builtIns = StickerCache::builtInStickers();
    ASSERT_GE(builtIns.size(), 80U);

    int animatedCount = 0;
    for (const auto& info : builtIns) {
        core::StickerClipSource src;
        src.stickerId = info.stickerId;
        src.loopAnimation = true;
        src.playbackRate = 1.0;

        const auto f0 = cache.sampleFrame(src, core::RationalTime{2, core::kRate30});
        ASSERT_NE(f0, nullptr) << info.stickerId;
        EXPECT_GT(f0->width, 16U) << info.stickerId;
        EXPECT_GT(f0->height, 16U) << info.stickerId;

        std::uint8_t maxAlpha = 0;
        for (std::size_t i = 3; i < f0->premulRgbaPixels.size(); i += 4U) {
            maxAlpha = std::max(maxAlpha, f0->premulRgbaPixels[i]);
        }
        EXPECT_GT(maxAlpha, 200U) << "Sticker rendered empty alpha: " << info.stickerId;

        if (info.animated) {
            ++animatedCount;
            const auto fA = cache.sampleFrame(src, core::RationalTime{1, core::kRate30});
            const auto fB = cache.sampleFrame(src, core::RationalTime{14, core::kRate30});
            const auto fC = cache.sampleFrame(src, core::RationalTime{35, core::kRate30});
            ASSERT_NE(fA, nullptr);
            ASSERT_NE(fB, nullptr);
            ASSERT_NE(fC, nullptr);
            const bool differs =
                (fA->premulRgbaPixels != fB->premulRgbaPixels) ||
                (fB->premulRgbaPixels != fC->premulRgbaPixels);
            EXPECT_TRUE(differs) << "Animated element did not advance frames: " << info.stickerId;
        }
    }
    EXPECT_EQ(animatedCount, 20);
}

} // namespace
} // namespace cutpro::render
