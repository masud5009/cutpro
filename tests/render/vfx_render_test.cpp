#include <cutpro/core/model/project.h>
#include <cutpro/core/model/vfx_effects.h>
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
#include <vector>

namespace cutpro::render {
namespace {

// Builds a premultiplied RGBA8 test frame for Chroma Key verification:
//   - Left third   (`x < w/3`):      Pure studio green screen `(0, 217, 26, 255)`
//   - Center third (`w/3 .. 2w/3`):  Green-spilled neutral foreground `(110, 172, 104, 255)`
//   - Right third  (`x >= 2w/3`):    Vivid red foreground `(230, 35, 35, 255)`
[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeChromaKeyTestRgba(std::uint32_t w,
                                                                    std::uint32_t h) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->referenceCanvasWidth = static_cast<float>(w);
    img->referenceCanvasHeight = static_cast<float>(h);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(w) * h * 4U, 255U);

    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            std::array<std::uint8_t, 4> c{0, 217, 26, 255};
            if (x >= (2U * w) / 3U) {
                c = {230, 35, 35, 255};
            } else if (x >= w / 3U) {
                c = {110, 172, 104, 255};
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

// Builds a Full-Range BT.709 NV12 frame with a bright vertical bar (`Y=235`) on a dark background (`Y=20`).
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeVerticalBarNv12(
    std::uint32_t w,
    std::uint32_t h,
    int barStartX,
    int barEndX,
    const core::RationalTime& pts,
    const core::RationalTime& dur) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->width = w;
    vf->height = h;
    vf->format = media::VideoPixelFormat::NV12;
    vf->strideY = w;
    vf->strideUV = w;
    vf->pts = pts;
    vf->duration = dur;
    vf->colorSpace = core::ColorSpace{
        core::ColorPrimaries::BT709,
        core::TransferCharacteristics::BT709,
        core::MatrixCoefficients::BT709,
        core::ColorRange::Full,
    };
    vf->planeY.assign(static_cast<std::size_t>(w) * h, 20U);
    vf->planeUV.assign(static_cast<std::size_t>(w) * (h / 2U), 128U);

    for (std::uint32_t y = 20; y + 20 < h; ++y) {
        for (int x = std::max(0, barStartX); x < std::min(static_cast<int>(w), barEndX); ++x) {
            vf->planeY[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = 235U;
        }
    }
    return vf;
}

// Builds a non-black Full-Range BT.709 NV12 frame (`Y=145`, warm neutral) with a bright target square.
[[nodiscard]] std::shared_ptr<media::VideoFrame> makeShiftedSquareNv12(
    std::uint32_t w,
    std::uint32_t h,
    int centerX,
    int centerY) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->width = w;
    vf->height = h;
    vf->format = media::VideoPixelFormat::NV12;
    vf->strideY = w;
    vf->strideUV = w;
    vf->pts = core::RationalTime{0, core::kRate30};
    vf->duration = core::RationalTime{1, core::kRate30};
    vf->colorSpace = core::ColorSpace{
        core::ColorPrimaries::BT709,
        core::TransferCharacteristics::BT709,
        core::MatrixCoefficients::BT709,
        core::ColorRange::Full,
    };
    vf->planeY.assign(static_cast<std::size_t>(w) * h, 115U);
    vf->planeUV.assign(static_cast<std::size_t>(w) * (h / 2U), 128U);

    for (int y = std::max(0, centerY - 12); y < std::min(static_cast<int>(h), centerY + 12); ++y) {
        for (int x = std::max(0, centerX - 12); x < std::min(static_cast<int>(w), centerX + 12); ++x) {
            vf->planeY[static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x)] = 240U;
        }
    }
    return vf;
}

TEST(VfxRenderTest,
     ChromaKeyGpuShaderMatchesCpuReferenceStripsSpillAndCompositesOverBackground) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 180;
    constexpr std::uint32_t kH = 96;

    core::ChromaKeySettings ck;
    ck.enabled = true;
    ck.keyColor = core::ColorRGBA{0.0f, 217.0f / 255.0f, 26.0f / 255.0f, 1.0f};
    ck.similarity = 0.22f;
    ck.smoothness = 0.08f;
    ck.spillSuppression = 0.85f;
    ck.feather = 0.0f;

    RenderFrameDescriptor desc;
    desc.targetWidth = kW;
    desc.targetHeight = kH;

    // Layer 0 (`V1`): Solid royal-blue studio backdrop `(20, 60, 230)`
    LayerRenderItem bg;
    bg.solidColor = core::ColorRGBA{20.0f / 255.0f, 60.0f / 255.0f, 230.0f / 255.0f, 1.0f};
    bg.fitMode = SpatialFitMode::Stretch;
    desc.layers.push_back(bg);

    // Layer 1 (`V2`): Foreground green-screen + spilled center + red right
    LayerRenderItem fg;
    fg.rgbaFrame = makeChromaKeyTestRgba(kW, kH);
    fg.fitMode = SpatialFitMode::Stretch;
    fg.chromaKey = ChromaKeyRenderParams{ck, nullptr};
    desc.layers.push_back(fg);

    const auto rbRes = comp.renderToRgba8(desc);
    ASSERT_TRUE(rbRes.hasValue()) << rbRes.error().message;
    const auto& out = rbRes.value();

    // 1. Left region (pure green) keyed out cleanly -> royal-blue V1 backdrop visible!
    const auto leftPx = out.pixelAt(24, kH / 2U);
    EXPECT_NEAR(leftPx[0], 20, 3);
    EXPECT_NEAR(leftPx[1], 60, 3);
    EXPECT_NEAR(leftPx[2], 230, 3);

    // 2. Center region (green-spilled neutral) remains opaque AND matches CPU despill reference!
    const auto midPx = out.pixelAt(kW / 2U, kH / 2U);
    const core::ColorRGBA cpuMid = core::VfxEffectCatalog::evaluateChromaKeyPixelCpu(
        core::ColorRGBA{110.0f / 255.0f, 172.0f / 255.0f, 104.0f / 255.0f, 1.0f}, ck);
    EXPECT_GT(cpuMid.a, 0.95f);
    EXPECT_NEAR(midPx[0], static_cast<int>(std::lround(cpuMid.r * 255.0f)), 4);
    EXPECT_NEAR(midPx[1], static_cast<int>(std::lround(cpuMid.g * 255.0f)), 4);
    EXPECT_NEAR(midPx[2], static_cast<int>(std::lround(cpuMid.b * 255.0f)), 4);
    EXPECT_LT(midPx[1], 145); // Green fringe stripped down from 172!

    // 3. Right region (vivid red subject) untouched!
    const auto rightPx = out.pixelAt(kW - 24U, kH / 2U);
    EXPECT_NEAR(rightPx[0], 230, 3);
    EXPECT_NEAR(rightPx[1], 35, 3);
    EXPECT_NEAR(rightPx[2], 35, 3);
}

TEST(VfxRenderTest,
     MotionBlurGpuMultiTapAccumulationSpreadsMovingEdgeProportionallyToShutterAngle) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 192;
    constexpr std::uint32_t kH = 96;
    const auto barFrame = makeVerticalBarNv12(
        kW, kH, 86, 106, core::RationalTime{0, core::kRate30}, core::RationalTime{1, core::kRate30});

    auto countBlurredCols = [&](float shutterDeg) -> int {
        RenderFrameDescriptor desc;
        desc.targetWidth = kW;
        desc.targetHeight = kH;

        LayerRenderItem layer;
        layer.videoFrame = barFrame;
        layer.fitMode = SpatialFitMode::Stretch;
        if (shutterDeg > 0.0f) {
            MotionBlurRenderParams mb;
            mb.settings.enabled = true;
            mb.settings.shutterAngleDegrees = shutterDeg;
            mb.settings.samples = 12;
            mb.velocity.translationUv = core::Vec2{0.16f * (shutterDeg / 180.0f), 0.0f};
            layer.motionBlur = mb;
        }
        desc.layers.push_back(std::move(layer));

        const auto rb = comp.renderToRgba8(desc);
        EXPECT_TRUE(rb.hasValue());
        int litCols = 0;
        for (std::uint32_t x = 0; x < kW; ++x) {
            if (rb->pixelAt(x, kH / 2U)[0] > 40U) {
                ++litCols;
            }
        }
        return litCols;
    };

    const int spanNoBlur = countBlurredCols(0.0f);
    const int span180 = countBlurredCols(180.0f);
    const int span360 = countBlurredCols(360.0f);

    EXPECT_NEAR(spanNoBlur, 20, 2);
    EXPECT_GT(span180, spanNoBlur + 18);
    EXPECT_GT(span360, span180 + 18);
}

TEST(VfxRenderTest,
     OpticalFlowFrameBlendingInterpolatesMovingBarAtMidpointWithoutGhostDoubling) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 96;

    // Frame 0: 18 px bar at `[50, 68)` (center 59). Frame 1: shifted +10 px to `[60, 78)` (center 69).
    // At `alpha = 0.5`, true optical-flow midpoint is `[55, 73)` (center 64)!
    // Note: in `Frame0` (`[50, 68)`) vs `Frame1` (`[60, 78)`), column `52` is ONLY lit in `Frame0`
    // and column `75` is ONLY lit in `Frame1`!
    const auto f0 = makeVerticalBarNv12(
        kW, kH, 50, 68, core::RationalTime{0, core::kRate30}, core::RationalTime{1, core::kRate30});
    const auto f1 = makeVerticalBarNv12(
        kW, kH, 60, 78, core::RationalTime{1, core::kRate30}, core::RationalTime{1, core::kRate30});

    auto renderSlowMo = [&](core::FrameBlendMode mode) -> ReadbackRgbaFrame {
        core::Project proj;
        core::MediaAsset asset;
        asset.id = core::AssetId{"a_flow"};
        asset.filePath = "flow.mkv";
        asset.duration = core::RationalTime{10, core::kRate30};
        core::VideoStreamInfo vsi;
        vsi.width = kW;
        vsi.height = kH;
        vsi.nominalFps = core::kRate30;
        asset.video = vsi;
        proj.assets[asset.id] = asset;

        core::Sequence seq;
        seq.id = core::SequenceId{"seq_flow"};
        seq.width = kW;
        seq.height = kH;
        seq.frameRate = core::kRate30;

        core::Track trk;
        trk.id = core::TrackId{"v1"};
        trk.type = core::TrackType::Video;

        core::Clip clip;
        clip.id = core::ClipId{"c1"};
        clip.source = core::MediaClipSource{asset.id};
        clip.timelineStart = core::RationalTime{0, core::kRate30};
        clip.duration = core::RationalTime{4, core::kRate30};
        clip.sourceIn = core::RationalTime{0, core::kRate30};
        clip.timeRemap.rate = 0.5; // 0.5x slow motion: timeline frame 1 -> sourcePts = 0.5/30s!
        clip.timeRemap.frameBlend = mode;
        trk.clips.push_back(clip);
        seq.tracks.push_back(trk);
        proj.sequences[seq.id] = seq;
        proj.activeSequenceId = seq.id;

        const auto snapRes = core::SequenceSnapshot::create(proj, seq.id, 1);
        EXPECT_TRUE(snapRes.hasValue());
        const auto snap = snapRes.value();
        auto lookup = [&](const core::MediaAsset&,
                          const core::RationalTime& pts,
                          bool) -> std::shared_ptr<const media::VideoFrame> {
            return (pts.toSecondsDouble() < (1.0 / 30.0 - 1e-5)) ? f0 : f1;
        };
        const auto desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap, core::RationalTime{1, core::kRate30}, kW, kH, lookup);
        auto rb = comp.renderToRgba8(desc);
        EXPECT_TRUE(rb.hasValue());
        return std::move(rb.value());
    };

    const auto linearImg = renderSlowMo(core::FrameBlendMode::FrameBlend);
    const auto flowImg = renderSlowMo(core::FrameBlendMode::OpticalFlow);

    // Linear `FrameBlend` produces ghost-doubled ~50% shoulders at `x=52` and `x=75`:
    const int linearLeftGhost = linearImg.pixelAt(52, kH / 2U)[0];
    const int linearRightGhost = linearImg.pixelAt(75, kH / 2U)[0];
    EXPECT_GT(linearLeftGhost, 105);
    EXPECT_LT(linearLeftGhost, 150);
    EXPECT_GT(linearRightGhost, 105);
    EXPECT_LT(linearRightGhost, 150);

    // `OpticalFlow` shifts the entire bar cleanly to `[55, 73)`:
    //   - Center `x=64` stays full brightness (`> 215`)
    //   - Trailing `x=51` and leading `x=76` are dark background (`< 55`) instead of 50% ghosts!
    const int flowCenter = flowImg.pixelAt(64, kH / 2U)[0];
    const int flowLeftTrail = flowImg.pixelAt(51, kH / 2U)[0];
    const int flowRightLead = flowImg.pixelAt(76, kH / 2U)[0];
    EXPECT_GT(flowCenter, 215);
    EXPECT_LT(flowLeftTrail, linearLeftGhost - 50);
    EXPECT_LT(flowRightLead, linearRightGhost - 50);
}

TEST(VfxRenderTest, StabilizationAutoZoomAndMirroredEdgeExtensionEliminateBlackBordersOnGpu) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 96;
    const auto frameShifted = makeShiftedSquareNv12(kW, kH, static_cast<int>(kW / 2 + 16), static_cast<int>(kH / 2 - 10));

    for (bool useMirrorEdges : {false, true}) {
        core::Project proj;
        core::MediaAsset asset;
        asset.id = core::AssetId{"a_stab"};
        asset.filePath = "stab.mkv";
        asset.duration = core::RationalTime{10, core::kRate30};
        core::VideoStreamInfo vsi;
        vsi.width = kW;
        vsi.height = kH;
        vsi.nominalFps = core::kRate30;
        asset.video = vsi;
        proj.assets[asset.id] = asset;

        core::Sequence seq;
        seq.id = core::SequenceId{"seq_stab"};
        seq.width = kW;
        seq.height = kH;
        seq.frameRate = core::kRate30;

        core::Track trk;
        trk.id = core::TrackId{"v1"};
        trk.type = core::TrackType::Video;

        core::Clip clip;
        clip.id = core::ClipId{"c_stab"};
        clip.source = core::MediaClipSource{asset.id};
        clip.duration = core::RationalTime{6, core::kRate30};
        clip.stabilization.enabled = true;
        clip.stabilization.smoothness = 0.80f;
        clip.stabilization.maxAutoCrop = 0.25f;
        clip.stabilization.edgeMirrorPadding = useMirrorEdges;
        for (int i = 0; i < 6; ++i) {
            const float sx = (i == 2) ? 0.10f : 0.0f;
            const float sy = (i == 2) ? -0.10f : 0.0f;
            clip.stabilization.samples.push_back(core::StabilizationSample{
                core::RationalTime{i, core::kRate30},
                core::Vec2{sx, sy},
                1.0f,
                0.0f,
                1.0f,
            });
        }
        trk.clips.push_back(clip);
        seq.tracks.push_back(trk);
        proj.sequences[seq.id] = seq;
        proj.activeSequenceId = seq.id;

        const auto snapRes = core::SequenceSnapshot::create(proj, seq.id, 1);
        EXPECT_TRUE(snapRes.hasValue());
        const auto snap = snapRes.value();
        auto lookup = [&](const core::MediaAsset&,
                          const core::RationalTime&,
                          bool) -> std::shared_ptr<const media::VideoFrame> {
            return frameShifted;
        };
        const auto desc = RenderGraphCompiler::compileForTargetSizeWithHints(
            *snap,
            core::RationalTime{2, core::kRate30},
            kW,
            kH,
            lookup,
            core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f});
        const auto rb = comp.renderToRgba8(desc);
        ASSERT_TRUE(rb.hasValue());

        // Verify all 4 extreme canvas corners have non-black video content (`> 80` luma, zero black border!)
        EXPECT_GT(rb->pixelAt(2, 2)[0], 80U);
        EXPECT_GT(rb->pixelAt(kW - 3U, 2)[0], 80U);
        EXPECT_GT(rb->pixelAt(2, kH - 3U)[0], 80U);
        EXPECT_GT(rb->pixelAt(kW - 3U, kH - 3U)[0], 80U);
    }
}

} // namespace
} // namespace cutpro::render
