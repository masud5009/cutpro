#include <cutpro/core/math/blend_math.h>
#include <cutpro/core/model/filter_preset_catalog.h>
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
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::render {
namespace {

[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeBlendTestPattern(std::uint32_t w,
                                                                   std::uint32_t h,
                                                                   bool isForeground) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->referenceCanvasWidth = static_cast<float>(w);
    img->referenceCanvasHeight = static_cast<float>(h);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(w) * h * 4U, 0U);

    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x) / static_cast<float>(std::max(1U, w - 1U));
            const float fy = static_cast<float>(y) / static_cast<float>(std::max(1U, h - 1U));

            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            float a = 1.0f;
            if (isForeground) {
                r = fx;
                g = fy;
                b = 1.0f - 0.5f * (fx + fy);
                // Exercise both opaque (`a = 1.0`) and straight/semi-transparent (`a = 0.65`) pixels!
                a = ((x + y) % 3U == 0U) ? 0.65f : 1.0f;
            } else {
                r = 1.0f - fx;
                g = 0.5f * fx + 0.5f * (1.0f - fy);
                b = fy;
                a = ((x * 3U + y) % 4U == 0U) ? 0.75f : 1.0f;
            }

            const auto a8 = static_cast<std::uint8_t>(std::clamp(std::llround(a * 255.0f), 0LL, 255LL));
            const float aQuant = static_cast<float>(a8) / 255.0f;
            const auto r8 = static_cast<std::uint8_t>(
                std::clamp(std::llround(r * aQuant * 255.0f), 0LL, static_cast<long long>(a8)));
            const auto g8 = static_cast<std::uint8_t>(
                std::clamp(std::llround(g * aQuant * 255.0f), 0LL, static_cast<long long>(a8)));
            const auto b8 = static_cast<std::uint8_t>(
                std::clamp(std::llround(b * aQuant * 255.0f), 0LL, static_cast<long long>(a8)));

            const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4U;
            img->premulRgbaPixels[idx + 0] = r8;
            img->premulRgbaPixels[idx + 1] = g8;
            img->premulRgbaPixels[idx + 2] = b8;
            img->premulRgbaPixels[idx + 3] = a8;
        }
    }
    return img;
}

TEST(NestAdjBlendRenderTest, GpuBlendShaderMatchesCpuReferenceAcrossAll26ModesWithinThreeLsb) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 16;
    constexpr std::uint32_t kH = 16;
    const auto bgImg = makeBlendTestPattern(kW, kH, /*isForeground=*/false);
    const auto fgImg = makeBlendTestPattern(kW, kH, /*isForeground=*/true);

    int globalMaxDelta = 0;
    std::string worstModeName = "normal";

    for (const float testOpacity : {1.0f, 0.5f}) {
        for (const core::BlendModeSpec& spec : core::allBlendModes()) {
            RenderFrameDescriptor desc;
            desc.targetWidth = kW;
            desc.targetHeight = kH;
            desc.clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.0f};

            LayerRenderItem bgLayer;
            bgLayer.rgbaFrame = bgImg;
            bgLayer.fitMode = SpatialFitMode::Stretch;
            bgLayer.opacity = 1.0f;
            bgLayer.blendMode = core::BlendMode::Normal;

            LayerRenderItem fgLayer;
            fgLayer.rgbaFrame = fgImg;
            fgLayer.fitMode = SpatialFitMode::Stretch;
            fgLayer.opacity = testOpacity;
            fgLayer.blendMode = spec.mode;

            desc.layers = {bgLayer, fgLayer};

            auto gpuRes = comp.renderToRgba8(desc);
            ASSERT_TRUE(gpuRes.hasValue()) << gpuRes.error().message;

            int modeMaxDelta = 0;
            for (std::uint32_t y = 0; y < kH; ++y) {
                for (std::uint32_t x = 0; x < kW; ++x) {
                    const std::size_t idx = (static_cast<std::size_t>(y) * kW + x) * 4U;
                    const core::ColorRGBA dstPremul{
                        static_cast<float>(bgImg->premulRgbaPixels[idx + 0]) / 255.0f,
                        static_cast<float>(bgImg->premulRgbaPixels[idx + 1]) / 255.0f,
                        static_cast<float>(bgImg->premulRgbaPixels[idx + 2]) / 255.0f,
                        static_cast<float>(bgImg->premulRgbaPixels[idx + 3]) / 255.0f,
                    };
                    const core::ColorRGBA srcPremul{
                        static_cast<float>(fgImg->premulRgbaPixels[idx + 0]) / 255.0f,
                        static_cast<float>(fgImg->premulRgbaPixels[idx + 1]) / 255.0f,
                        static_cast<float>(fgImg->premulRgbaPixels[idx + 2]) / 255.0f,
                        static_cast<float>(fgImg->premulRgbaPixels[idx + 3]) / 255.0f,
                    };

                    const core::ColorRGBA cpuRef = core::compositePremultipliedBlend(
                        spec.mode, srcPremul, dstPremul, testOpacity);

                    const auto expR =
                        static_cast<int>(std::clamp(std::llround(cpuRef.r * 255.0f), 0LL, 255LL));
                    const auto expG =
                        static_cast<int>(std::clamp(std::llround(cpuRef.g * 255.0f), 0LL, 255LL));
                    const auto expB =
                        static_cast<int>(std::clamp(std::llround(cpuRef.b * 255.0f), 0LL, 255LL));
                    const auto expA =
                        static_cast<int>(std::clamp(std::llround(cpuRef.a * 255.0f), 0LL, 255LL));

                    const auto got = gpuRes->pixelAt(x, y);
                    const int dR = std::abs(static_cast<int>(got[0]) - expR);
                    const int dG = std::abs(static_cast<int>(got[1]) - expG);
                    const int dB = std::abs(static_cast<int>(got[2]) - expB);
                    const int dA = std::abs(static_cast<int>(got[3]) - expA);
                    const int pxMax = std::max({dR, dG, dB, dA});
                    if (pxMax > modeMaxDelta) {
                        modeMaxDelta = pxMax;
                    }
                    if (pxMax > globalMaxDelta) {
                        globalMaxDelta = pxMax;
                        worstModeName = std::string(spec.id) +
                                        (testOpacity < 0.9f ? " (op=0.5)" : " (op=1.0)");
                    }
                }
            }

            EXPECT_LE(modeMaxDelta, 3)
                << "BlendMode '" << spec.id << "' at opacity=" << testOpacity
                << " exceeded 3/255 tolerance (delta=" << modeMaxDelta << ")";
        }
    }

    std::cout << "[Step 4.5] GPU vs CPU 26-mode worst-case pixel delta: " << globalMaxDelta
              << " / 255 (worst: " << worstModeName << ")\n";
    EXPECT_LE(globalMaxDelta, 3);
}

TEST(NestAdjBlendRenderTest,
     MultiDepthNestedSequenceMixedFps24Into30Into60EvaluatesAccuratelyAndCapsRecursion) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    const core::Rational r24{24, 1};
    const core::Rational r30{30, 1};
    const core::Rational r60{60, 1};

    core::Project proj;

    // Level 3 Grandchild (`24 fps`): `[0..12/24)` Vivid Red, `[12/24..24/24)` Vivid Green
    core::Sequence seqGrand;
    seqGrand.id = core::SequenceId{"seq_24"};
    seqGrand.width = 64;
    seqGrand.height = 64;
    seqGrand.frameRate = r24;
    {
        core::Track v1;
        v1.id = core::TrackId{"vg1"};
        v1.type = core::TrackType::Video;

        core::Clip gRed;
        gRed.id = core::ClipId{"g_red"};
        gRed.source = core::SolidColorSource{core::ColorRGBA{0.92f, 0.08f, 0.08f, 1.0f}};
        gRed.timelineStart = core::RationalTime{0, r24};
        gRed.duration = core::RationalTime{12, r24}; // [0.0s .. 0.5s)

        core::Clip gGreen;
        gGreen.id = core::ClipId{"g_green"};
        gGreen.source = core::SolidColorSource{core::ColorRGBA{0.08f, 0.92f, 0.12f, 1.0f}};
        gGreen.timelineStart = core::RationalTime{12, r24};
        gGreen.duration = core::RationalTime{12, r24}; // [0.5s .. 1.0s)

        v1.clips = {gRed, gGreen};
        seqGrand.tracks = {v1};
    }

    // Level 2 Child (`30 fps`): embeds `seq_24` scaled to `0.5x` centered (transparent surround!)
    core::Sequence seqChild;
    seqChild.id = core::SequenceId{"seq_30"};
    seqChild.width = 64;
    seqChild.height = 64;
    seqChild.frameRate = r30;
    {
        core::Track v1;
        v1.id = core::TrackId{"vc1"};
        v1.type = core::TrackType::Video;

        core::Clip cNest;
        cNest.id = core::ClipId{"c_nest24"};
        cNest.source = core::SequenceClipSource{seqGrand.id};
        cNest.timelineStart = core::RationalTime{0, r30};
        cNest.duration = core::RationalTime{30, r30};
        cNest.sourceIn = core::RationalTime{0, r24};
        cNest.transform.scale.setStaticValue(core::Vec2{0.5f, 0.5f});

        v1.clips = {cNest};
        seqChild.tracks = {v1};
    }

    // Level 1 Parent (`60 fps`): `V1` Solid Blue + `V2` embeds `seq_30`
    core::Sequence seqParent;
    seqParent.id = core::SequenceId{"seq_60"};
    seqParent.width = 64;
    seqParent.height = 64;
    seqParent.frameRate = r60;
    {
        core::Track v1;
        v1.id = core::TrackId{"vp1"};
        v1.type = core::TrackType::Video;
        core::Clip bgBlue;
        bgBlue.id = core::ClipId{"p_blue"};
        bgBlue.source = core::SolidColorSource{core::ColorRGBA{0.08f, 0.12f, 0.92f, 1.0f}};
        bgBlue.timelineStart = core::RationalTime{0, r60};
        bgBlue.duration = core::RationalTime{60, r60};
        v1.clips = {bgBlue};

        core::Track v2;
        v2.id = core::TrackId{"vp2"};
        v2.type = core::TrackType::Video;
        core::Clip pNest;
        pNest.id = core::ClipId{"p_nest30"};
        pNest.source = core::SequenceClipSource{seqChild.id};
        pNest.timelineStart = core::RationalTime{0, r60};
        pNest.duration = core::RationalTime{60, r60};
        pNest.sourceIn = core::RationalTime{0, r30};
        v2.clips = {pNest};

        seqParent.tracks = {v1, v2};
    }

    proj.activeSequenceId = seqParent.id;
    proj.sequences.emplace(seqGrand.id, seqGrand);
    proj.sequences.emplace(seqChild.id, seqChild);
    proj.sequences.emplace(seqParent.id, seqParent);

    const auto snapRes = core::SequenceSnapshot::create(proj, seqParent.id, 1);
    ASSERT_TRUE(snapRes.hasValue()) << snapRes.error().message;

    // 1. At `t = 12/60` (`0.20s`): Center `(32, 32)` is Grandchild Red, Corner `(4, 4)` is Parent Blue!
    {
        const auto desc = RenderGraphCompiler::compileForTargetSize(
            *snapRes.value(), core::RationalTime{12, r60}, 64, 64, {});
        const auto out = comp.renderToRgba8(desc);
        ASSERT_TRUE(out.hasValue()) << out.error().message;
        const auto center = out->pixelAt(32, 32);
        const auto corner = out->pixelAt(4, 4);
        EXPECT_GT(center[0], 215U);
        EXPECT_LT(center[1], 40U);
        EXPECT_LT(center[2], 40U);
        EXPECT_GT(corner[2], 215U);
        EXPECT_LT(corner[0], 40U);
    }

    // 2. At `t = 36/60` (`0.60s`): Center `(32, 32)` switches to Grandchild Green, Corner stays Blue!
    {
        const auto desc = RenderGraphCompiler::compileForTargetSize(
            *snapRes.value(), core::RationalTime{36, r60}, 64, 64, {});
        const auto out = comp.renderToRgba8(desc);
        ASSERT_TRUE(out.hasValue()) << out.error().message;
        const auto center = out->pixelAt(32, 32);
        const auto corner = out->pixelAt(4, 4);
        EXPECT_GT(center[1], 215U);
        EXPECT_LT(center[0], 40U);
        EXPECT_GT(corner[2], 215U);
    }

    // 3. Hard recursion-depth guard (`> kMaxRenderNestingDepth = 8`) terminates cleanly without crash
    auto curDesc = std::make_shared<RenderFrameDescriptor>();
    curDesc->targetWidth = 32;
    curDesc->targetHeight = 32;
    LayerRenderItem leaf;
    leaf.solidColor = core::ColorRGBA{1.0f, 0.5f, 0.0f, 1.0f};
    curDesc->layers = {leaf};
    for (int d = 0; d < 12; ++d) {
        auto wrapper = std::make_shared<RenderFrameDescriptor>();
        wrapper->targetWidth = 32;
        wrapper->targetHeight = 32;
        LayerRenderItem nItem;
        nItem.nestedSequencePass = curDesc;
        wrapper->layers = {nItem};
        curDesc = wrapper;
    }
    const auto deepRes = comp.renderToRgba8(*curDesc);
    ASSERT_TRUE(deepRes.hasValue()) << deepRes.error().message;
}

TEST(NestAdjBlendRenderTest,
     AdjustmentLayerIsolatesLowerTracksRespectsCropAndNeverLeaksFromNestedSequence) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // Part A: V1 (Vivid Red) -> V2 (Adjustment Layer with `noir_bw` cropped to left half)
    //         -> V3 (Vivid Red overlay box in upper-left quadrant ABOVE V2)
    core::Project proj;
    core::Sequence seq;
    seq.id = core::SequenceId{"seq_adj_iso"};
    seq.width = 128;
    seq.height = 72;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip cBase;
    cBase.id = core::ClipId{"c_v1_red"};
    cBase.source = core::SolidColorSource{core::ColorRGBA{0.90f, 0.08f, 0.08f, 1.0f}};
    cBase.timelineStart = core::RationalTime{0, core::kRate30};
    cBase.duration = core::RationalTime{30, core::kRate30};
    v1.clips = {cBase};

    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::Clip cAdj;
    cAdj.id = core::ClipId{"c_v2_adj"};
    cAdj.source = core::AdjustmentLayerSource{};
    cAdj.timelineStart = core::RationalTime{0, core::kRate30};
    cAdj.duration = core::RationalTime{30, core::kRate30};
    cAdj.transform.crop.right.setStaticValue(0.5f); // Left half `[0 .. 0.5]` ONLY!
    core::FilterPresetCatalog::setOrUpdateClipFilter(cAdj, "noir_bw", 1.0f, true);
    v2.clips = {cAdj};

    core::Track v3;
    v3.id = core::TrackId{"v3"};
    v3.type = core::TrackType::Video;
    core::Clip cTopRed;
    cTopRed.id = core::ClipId{"c_v3_top_red"};
    cTopRed.source = core::SolidColorSource{core::ColorRGBA{0.92f, 0.06f, 0.06f, 1.0f}};
    cTopRed.timelineStart = core::RationalTime{0, core::kRate30};
    cTopRed.duration = core::RationalTime{30, core::kRate30};
    cTopRed.transform.scale.setStaticValue(core::Vec2{0.30f, 0.30f});
    cTopRed.transform.position.setStaticValue(core::Vec2{-0.25f, -0.25f}); // Upper-left `(x ~ 0.25, y ~ 0.25)`
    v3.clips = {cTopRed};

    seq.tracks = {v1, v2, v3};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snapRes = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snapRes.hasValue());

    const auto desc = RenderGraphCompiler::compileForTargetSize(
        *snapRes.value(), core::RationalTime{5, core::kRate30}, 128, 72, {});
    const auto frame = comp.renderToRgba8(desc);
    ASSERT_TRUE(frame.hasValue()) << frame.error().message;

    // 1. Lower-left `(20, 56)` (`V1` underneath `V2` left half): desaturated `noir_bw` grayscale!
    const auto lowerLeft = frame->pixelAt(20, 56);
    EXPECT_LE(std::abs(static_cast<int>(lowerLeft[0]) - static_cast<int>(lowerLeft[1])), 3);
    EXPECT_LE(std::abs(static_cast<int>(lowerLeft[1]) - static_cast<int>(lowerLeft[2])), 3);

    // 2. Lower-right `(96, 56)` (`V1` outside `V2` right-half crop): untouched vivid Red!
    const auto lowerRight = frame->pixelAt(96, 56);
    EXPECT_GT(lowerRight[0], 215U);
    EXPECT_LT(lowerRight[1], 30U);
    EXPECT_LT(lowerRight[2], 30U);

    // 3. Upper-left `(32, 18)` (`V3` ABOVE `V2` Adjustment Layer): untouched vivid Red!
    const auto upperLeftAboveAdj = frame->pixelAt(32, 18);
    EXPECT_GT(upperLeftAboveAdj[0], 220U);
    EXPECT_LT(upperLeftAboveAdj[1], 30U);
    EXPECT_LT(upperLeftAboveAdj[2], 30U);

    // Part B: Nested Adjustment Layer inside a child sequence MUST NOT leak onto Parent V1!
    core::Project leakProj;
    core::Sequence childSeq;
    childSeq.id = core::SequenceId{"seq_child_with_adj"};
    childSeq.width = 128;
    childSeq.height = 72;
    childSeq.frameRate = core::kRate30;
    {
        core::Track cv1;
        cv1.id = core::TrackId{"cv1"};
        cv1.type = core::TrackType::Video;
        core::Clip smallCenter;
        smallCenter.id = core::ClipId{"c_small"};
        smallCenter.source = core::SolidColorSource{core::ColorRGBA{0.10f, 0.85f, 0.20f, 1.0f}};
        smallCenter.timelineStart = core::RationalTime{0, core::kRate30};
        smallCenter.duration = core::RationalTime{30, core::kRate30};
        smallCenter.transform.scale.setStaticValue(core::Vec2{0.35f, 0.35f});
        cv1.clips = {smallCenter};

        core::Track cv2;
        cv2.id = core::TrackId{"cv2"};
        cv2.type = core::TrackType::Video;
        core::Clip fullChildAdj;
        fullChildAdj.id = core::ClipId{"c_child_adj"};
        fullChildAdj.source = core::AdjustmentLayerSource{};
        fullChildAdj.timelineStart = core::RationalTime{0, core::kRate30};
        fullChildAdj.duration = core::RationalTime{30, core::kRate30};
        core::FilterPresetCatalog::setOrUpdateClipFilter(fullChildAdj, "noir_bw", 1.0f, true);
        cv2.clips = {fullChildAdj};

        childSeq.tracks = {cv1, cv2};
    }

    core::Sequence hostSeq;
    hostSeq.id = core::SequenceId{"seq_host"};
    hostSeq.width = 128;
    hostSeq.height = 72;
    hostSeq.frameRate = core::kRate30;
    {
        core::Track hv1 = v1; // Full-frame Vivid Red on Parent V1!
        core::Track hv2;
        hv2.id = core::TrackId{"hv2"};
        hv2.type = core::TrackType::Video;
        core::Clip hostNest;
        hostNest.id = core::ClipId{"h_nest"};
        hostNest.source = core::SequenceClipSource{childSeq.id};
        hostNest.timelineStart = core::RationalTime{0, core::kRate30};
        hostNest.duration = core::RationalTime{30, core::kRate30};
        hv2.clips = {hostNest};
        hostSeq.tracks = {hv1, hv2};
    }

    leakProj.activeSequenceId = hostSeq.id;
    leakProj.sequences.emplace(childSeq.id, childSeq);
    leakProj.sequences.emplace(hostSeq.id, hostSeq);

    const auto leakSnap = core::SequenceSnapshot::create(leakProj, hostSeq.id, 1);
    ASSERT_TRUE(leakSnap.hasValue());
    const auto leakDesc = RenderGraphCompiler::compileForTargetSize(
        *leakSnap.value(), core::RationalTime{5, core::kRate30}, 128, 72, {});
    const auto leakFrame = comp.renderToRgba8(leakDesc);
    ASSERT_TRUE(leakFrame.hasValue());

    // Center `(64, 36)` is Child's Green box graded grayscale by Child's Adjustment Layer
    const auto childCenter = leakFrame->pixelAt(64, 36);
    EXPECT_LE(std::abs(static_cast<int>(childCenter[0]) - static_cast<int>(childCenter[1])), 3);

    // Outer region `(10, 10)` is Parent V1 Vivid Red — ZERO leak from Child's Adjustment Layer!
    const auto parentOuter = leakFrame->pixelAt(10, 10);
    EXPECT_GT(parentOuter[0], 215U);
    EXPECT_LT(parentOuter[1], 30U);
    EXPECT_LT(parentOuter[2], 30U);
}

} // namespace
} // namespace cutpro::render
