#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/mask_rasterizer.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::render {
namespace {

[[nodiscard]] std::size_t countBrightPixels(const R8MattePlane& buf, std::uint8_t threshold = 128U) {
    std::size_t cnt = 0;
    for (std::uint8_t v : buf.r8Pixels) {
        if (v >= threshold) ++cnt;
    }
    return cnt;
}

TEST(MasksRenderTest,
     MaskRasterizerProducesSmoothAntiAliasedBezierFeatherExpansionInvertAndBooleanCombiners) {
    MaskRasterizer rasterizer{16ULL * 1024ULL * 1024ULL};
    const core::RationalTime t0{0, core::kRate30};

    // 1. Curved closed BezierPath -> 255 inside, 0 outside, smooth anti-aliased edge (`0 < alpha < 255`)
    core::Mask bezMask;
    bezMask.id = core::MaskId{"m_curve"};
    bezMask.shapeType = core::MaskShapeType::BezierPath;
    core::BezierPath circleLike;
    circleLike.closed = true;
    constexpr float kK = 0.55228475f * 0.30f;
    circleLike.vertices = {
        core::BezierVertex{core::Vec2{0.50f, 0.20f}, core::Vec2{-kK, 0.0f}, core::Vec2{kK, 0.0f}},
        core::BezierVertex{core::Vec2{0.80f, 0.50f}, core::Vec2{0.0f, -kK}, core::Vec2{0.0f, kK}},
        core::BezierVertex{core::Vec2{0.50f, 0.80f}, core::Vec2{kK, 0.0f}, core::Vec2{-kK, 0.0f}},
        core::BezierVertex{core::Vec2{0.20f, 0.50f}, core::Vec2{0.0f, kK}, core::Vec2{0.0f, -kK}},
    };
    bezMask.path.setStaticValue(circleLike);

    const std::vector<core::Mask> bezList{bezMask};
    const auto bezBuf = rasterizer.rasterizeCombined(bezList, t0, 200, 200);
    ASSERT_NE(bezBuf, nullptr);
    EXPECT_EQ(bezBuf->r8Pixels[100U * 200U + 100U], 255U); // Center inside
    EXPECT_EQ(bezBuf->r8Pixels[5U * 200U + 5U], 0U);       // Outer corner

    std::size_t aaEdgePixels = 0;
    for (std::uint8_t v : bezBuf->r8Pixels) {
        if (v > 0U && v < 255U) ++aaEdgePixels;
    }
    EXPECT_GT(aaEdgePixels, 80U); // Smooth anti-aliased curved perimeter!

    // Cache hit check on identical static mask query
    const std::uint64_t hitsBefore = rasterizer.cacheHitCount();
    const auto bezBufCached = rasterizer.rasterizeCombined(bezList, t0, 200, 200);
    EXPECT_EQ(bezBufCached.get(), bezBuf.get());
    EXPECT_EQ(rasterizer.cacheHitCount(), hitsBefore + 1U);

    // 2. Invert flips center -> 0 and corner -> 255
    core::Mask invMask = bezMask;
    invMask.inverted = true;
    const std::vector<core::Mask> invList{invMask};
    const auto invBuf = rasterizer.rasterizeCombined(invList, t0, 200, 200);
    ASSERT_NE(invBuf, nullptr);
    EXPECT_EQ(invBuf->r8Pixels[100U * 200U + 100U], 0U);
    EXPECT_EQ(invBuf->r8Pixels[5U * 200U + 5U], 255U);

    // 3. Feather creates smooth monotonic gradient across rectangle edge (`x = 50` on `200x200`)
    const core::Mask baseRect =
        core::makeDefaultRectMask(core::MaskId{"r_base"}, "Base", core::RectF{0.25f, 0.25f, 0.50f, 0.50f});
    core::Mask featheredRect = baseRect;
    featheredRect.feather.setStaticValue(54.0f); // `54 * 200 / 1080 = 10 px` feather radius at 200p
    const std::vector<core::Mask> featList{featheredRect};
    const auto featBuf = rasterizer.rasterizeCombined(featList, t0, 200, 200);
    ASSERT_NE(featBuf, nullptr);
    const std::uint8_t outSample = featBuf->r8Pixels[100U * 200U + 25U];
    const std::uint8_t midOuter = featBuf->r8Pixels[100U * 200U + 45U];
    const std::uint8_t onEdge = featBuf->r8Pixels[100U * 200U + 50U];
    const std::uint8_t midInner = featBuf->r8Pixels[100U * 200U + 55U];
    const std::uint8_t inSample = featBuf->r8Pixels[100U * 200U + 75U];
    EXPECT_EQ(outSample, 0U);
    EXPECT_GT(midOuter, 10U);
    EXPECT_LT(midOuter, onEdge);
    EXPECT_GT(onEdge, 85U);
    EXPECT_LT(onEdge, 170U);
    EXPECT_GT(midInner, onEdge);
    EXPECT_EQ(inSample, 255U);

    // 4. Signed Expansion (`+54` dilates area; `-54` erodes area)
    const std::vector<core::Mask> unexpandedList{baseRect};
    const auto unexpandedBuf = rasterizer.rasterizeCombined(unexpandedList, t0, 200, 200);
    core::Mask grownRect = baseRect;
    grownRect.expansion.setStaticValue(54.0f);
    core::Mask shrunkRect = baseRect;
    shrunkRect.expansion.setStaticValue(-54.0f);
    const std::vector<core::Mask> grownList{grownRect};
    const std::vector<core::Mask> shrunkList{shrunkRect};
    const auto grownBuf = rasterizer.rasterizeCombined(grownList, t0, 200, 200);
    const auto shrunkBuf = rasterizer.rasterizeCombined(shrunkList, t0, 200, 200);
    EXPECT_GT(countBrightPixels(*grownBuf), countBrightPixels(*unexpandedBuf) + 2000U);
    EXPECT_LT(countBrightPixels(*shrunkBuf) + 2000U, countBrightPixels(*unexpandedBuf));

    // 5. Boolean Combiners (`Add`, `Subtract`, `Intersect`)
    core::Mask leftBox =
        core::makeDefaultRectMask(core::MaskId{"b_l"}, "L", core::RectF{0.10f, 0.25f, 0.50f, 0.50f});
    leftBox.combineMode = core::MaskCombineMode::Add;
    core::Mask rightBox =
        core::makeDefaultRectMask(core::MaskId{"b_r"}, "R", core::RectF{0.40f, 0.25f, 0.50f, 0.50f});

    // Add (Union `[0.10 .. 0.90]`)
    rightBox.combineMode = core::MaskCombineMode::Add;
    const std::vector<core::Mask> unionList{leftBox, rightBox};
    const auto unionBuf = rasterizer.rasterizeCombined(unionList, t0, 200, 200);
    EXPECT_EQ(unionBuf->r8Pixels[100U * 200U + 40U], 255U);  // Left-only
    EXPECT_EQ(unionBuf->r8Pixels[100U * 200U + 100U], 255U); // Overlap
    EXPECT_EQ(unionBuf->r8Pixels[100U * 200U + 160U], 255U); // Right-only

    // Subtract (`leftBox - rightBox` = `[0.10 .. 0.40)`)
    rightBox.combineMode = core::MaskCombineMode::Subtract;
    const std::vector<core::Mask> subList{leftBox, rightBox};
    const auto subBuf = rasterizer.rasterizeCombined(subList, t0, 200, 200);
    EXPECT_EQ(subBuf->r8Pixels[100U * 200U + 40U], 255U);  // Left survives
    EXPECT_EQ(subBuf->r8Pixels[100U * 200U + 100U], 0U);    // Overlap punched out!
    EXPECT_EQ(subBuf->r8Pixels[100U * 200U + 160U], 0U);    // Right empty

    // Intersect (`leftBox & rightBox` = `[0.40 .. 0.60]`)
    rightBox.combineMode = core::MaskCombineMode::Intersect;
    const std::vector<core::Mask> intList{leftBox, rightBox};
    const auto intBuf = rasterizer.rasterizeCombined(intList, t0, 200, 200);
    EXPECT_EQ(intBuf->r8Pixels[100U * 200U + 40U], 0U);
    EXPECT_EQ(intBuf->r8Pixels[100U * 200U + 100U], 255U); // Overlap preserved!
    EXPECT_EQ(intBuf->r8Pixels[100U * 200U + 160U], 0U);
}

TEST(MasksRenderTest,
     MaskedAdjustmentLayerSelectivelyGradesUnderlyingLayersWhileLeavingUpperTrackUntouched) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    core::Project proj;
    core::Sequence seq;
    seq.id = core::SequenceId{"seq_masked_adj"};
    seq.width = 320;
    seq.height = 180;
    seq.frameRate = core::kRate30;

    // V1: Full-frame Vivid Red (`0.92, 0.08, 0.08`)
    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip cRed;
    cRed.id = core::ClipId{"c_red"};
    cRed.source = core::SolidColorSource{core::ColorRGBA{0.92f, 0.08f, 0.08f, 1.0f}};
    cRed.duration = core::RationalTime{30, core::kRate30};
    v1.clips = {cRed};

    // V2: Adjustment Layer with `noir_bw` + centered Ellipse mask (`[0.20..0.80, 0.15..0.85]`, feathered!)
    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::Clip cAdj;
    cAdj.id = core::ClipId{"c_adj"};
    cAdj.source = core::AdjustmentLayerSource{};
    cAdj.duration = core::RationalTime{30, core::kRate30};
    core::FilterPresetCatalog::setOrUpdateClipFilter(cAdj, "noir_bw", 1.0f, true);
    core::Mask adjEllipse = core::makeDefaultEllipseMask(
        core::MaskId{"m_adj_ell"}, "Grade Spot", core::RectF{0.20f, 0.15f, 0.60f, 0.70f});
    adjEllipse.feather.setStaticValue(24.0f);
    cAdj.masks = {adjEllipse};
    v2.clips = {cAdj};

    // V3: Vivid Green patch (`[0.44..0.56, 0.44..0.56]`) ABOVE Adjustment Layer V2!
    core::Track v3;
    v3.id = core::TrackId{"v3"};
    v3.type = core::TrackType::Video;
    core::Clip cTopGreen;
    cTopGreen.id = core::ClipId{"c_top_green"};
    cTopGreen.source = core::SolidColorSource{core::ColorRGBA{0.08f, 0.90f, 0.12f, 1.0f}};
    cTopGreen.duration = core::RationalTime{30, core::kRate30};
    cTopGreen.transform.crop.left.setStaticValue(0.44f);
    cTopGreen.transform.crop.right.setStaticValue(0.44f);
    cTopGreen.transform.crop.top.setStaticValue(0.44f);
    cTopGreen.transform.crop.bottom.setStaticValue(0.44f);
    v3.clips = {cTopGreen};

    seq.tracks = {v1, v2, v3};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const RenderFrameDescriptor desc = RenderGraphCompiler::compile(
        *snap.value(),
        core::RationalTime{5, core::kRate30},
        PreviewScale::Full,
        [](const core::MediaAsset&, const core::RationalTime&) {
            return std::shared_ptr<const media::VideoFrame>{};
        });

    const auto outRes = comp.renderToRgba8(desc);
    ASSERT_TRUE(outRes.hasValue()) << outRes.error().message;

    // 1. Inside V2 ellipse (away from V3, at `(160, 48)`): V1 Red is graded to neutral grayscale!
    const auto gradedInside = outRes->pixelAt(160, 48);
    EXPECT_LE(std::abs(static_cast<int>(gradedInside[0]) - static_cast<int>(gradedInside[1])), 5);
    EXPECT_LE(std::abs(static_cast<int>(gradedInside[1]) - static_cast<int>(gradedInside[2])), 5);

    // 2. Outside V2 ellipse (outer corner `(16, 16)`): V1 stays ungraded Vivid Red!
    const auto ungradedOutside = outRes->pixelAt(16, 16);
    EXPECT_GT(ungradedOutside[0], 220U);
    EXPECT_LT(ungradedOutside[1], 30U);
    EXPECT_LT(ungradedOutside[2], 30U);

    // 3. On V3 above V2 (center `(160, 90)`): V3 stays ungraded Vivid Green!
    const auto upperGreen = outRes->pixelAt(160, 90);
    EXPECT_LT(upperGreen[0], 35U);
    EXPECT_GT(upperGreen[1], 215U);
    EXPECT_LT(upperGreen[2], 45U);
}

TEST(MasksRenderTest,
     CompositorMultipliesAiAlphaMatteWithUserMaskAndEnforcesLruByteCeiling) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // Create `160x120` NV12 Vivid Green foreground frame
    auto greenVf = std::make_shared<media::VideoFrame>();
    greenVf->format = media::VideoPixelFormat::NV12;
    greenVf->width = 160;
    greenVf->height = 120;
    greenVf->strideY = 160;
    greenVf->strideUV = 160;
    greenVf->colorSpace = core::ColorSpace::bt709Limited();
    greenVf->planeY.assign(160U * 120U, 173U);
    greenVf->planeUV.resize(160U * 60U);
    for (std::size_t i = 0; i < greenVf->planeUV.size(); i += 2U) {
        greenVf->planeUV[i + 0] = 42U;
        greenVf->planeUV[i + 1] = 26U;
    }

    // AI Matte (`R8MattePlane`) = Left Half (`x < 80`)
    auto aiMatte = std::make_shared<R8MattePlane>();
    aiMatte->width = 160;
    aiMatte->height = 120;
    aiMatte->strideBytes = 160;
    aiMatte->r8Pixels.assign(160U * 120U, 0U);
    for (std::uint32_t y = 0; y < 120U; ++y) {
        for (std::uint32_t x = 0; x < 80U; ++x) {
            aiMatte->r8Pixels[y * 160U + x] = 255U;
        }
    }

    // User Mask = Top Half (`y < 60`)
    MaskRasterizer smallLru{96ULL * 1024ULL};
    const std::vector<core::Mask> topHalfList{
        core::makeDefaultRectMask(core::MaskId{"m_top"}, "Top", core::RectF{0.0f, 0.0f, 1.0f, 0.50f})};
    const auto userMaskBuf =
        smallLru.rasterizeCombined(topHalfList, core::RationalTime{0, core::kRate30}, 160, 120);
    ASSERT_NE(userMaskBuf, nullptr);

    RenderFrameDescriptor desc;
    desc.targetWidth = 160;
    desc.targetHeight = 120;

    LayerRenderItem bgBlue;
    bgBlue.solidColor = core::ColorRGBA{0.08f, 0.16f, 0.92f, 1.0f};
    bgBlue.fitMode = SpatialFitMode::Stretch;

    LayerRenderItem fgGreen;
    fgGreen.videoFrame = greenVf;
    fgGreen.alphaMatte = aiMatte;
    fgGreen.matteParams = MatteRenderParams{0.0f, 0.0f, false};
    fgGreen.userMask = userMaskBuf;
    fgGreen.fitMode = SpatialFitMode::Stretch;

    desc.layers = {bgBlue, fgGreen};
    const auto imgRes = comp.renderToRgba8(desc);
    ASSERT_TRUE(imgRes.hasValue()) << imgRes.error().message;

    // Top-Left `(40, 30)`: `aiMatte(1) * userMask(1) == 1` -> Green!
    const auto tl = imgRes->pixelAt(40, 30);
    EXPECT_GT(tl[1], 200U);
    EXPECT_LT(tl[2], 60U);

    // Top-Right `(120, 30)`, Bottom-Left `(40, 90)`, Bottom-Right `(120, 90)` -> Blue!
    for (const auto pt : {std::pair{120U, 30U}, std::pair{40U, 90U}, std::pair{120U, 90U}}) {
        const auto px = imgRes->pixelAt(pt.first, pt.second);
        EXPECT_GT(px[2], 200U);
        EXPECT_LT(px[1], 70U);
    }

    // Verify deterministic LRU byte-ceiling enforcement (`96 KB` cap across twelve `40 KB` entries -> max 2 retained!)
    for (int i = 0; i < 12; ++i) {
        core::Mask m = core::makeDefaultEllipseMask(
            core::MaskId{"lru_" + std::to_string(i)},
            "LRU",
            core::RectF{0.05f * static_cast<float>(i % 5), 0.1f, 0.5f, 0.5f});
        m.feather.setStaticValue(static_cast<float>(i * 3));
        const std::vector<core::Mask> mList{m};
        const auto r = smallLru.rasterizeCombined(mList, core::RationalTime{0, core::kRate30}, 200, 200);
        ASSERT_NE(r, nullptr);
        EXPECT_LE(smallLru.usedCacheBytes(), smallLru.maxCacheBytes());
    }
    EXPECT_LE(smallLru.cachedEntryCount(), 2U);
}

} // namespace
} // namespace cutpro::render
