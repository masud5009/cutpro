#include <cutpro/core/commands/template_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/template_serializer.h>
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
#include <string>
#include <vector>

namespace cutpro::render {
namespace {

[[nodiscard]] std::array<int, 4> pixelRgba(const ReadbackRgbaFrame& img,
                                           std::uint32_t x,
                                           std::uint32_t y) noexcept {
    const std::size_t off =
        static_cast<std::size_t>(y) * img.strideBytes + static_cast<std::size_t>(x) * 4U;
    return {
        static_cast<int>(img.pixels[off + 0]),
        static_cast<int>(img.pixels[off + 1]),
        static_cast<int>(img.pixels[off + 2]),
        static_cast<int>(img.pixels[off + 3]),
    };
}

[[nodiscard]] LayerRenderItem makeSolidLayer(float r, float g, float b, float a = 1.0f) {
    LayerRenderItem item;
    item.solidColor = core::ColorRGBA{r, g, b, a};
    item.fitMode = SpatialFitMode::Stretch;
    item.opacity = 1.0f;
    return item;
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeSolidNv12Frame(std::uint32_t w,
                                                                    std::uint32_t h,
                                                                    std::uint8_t r8,
                                                                    std::uint8_t g8,
                                                                    std::uint8_t b8) {
    const double r = static_cast<double>(r8) / 255.0;
    const double g = static_cast<double>(g8) / 255.0;
    const double b = static_cast<double>(b8) / 255.0;
    constexpr double kr = 0.2126;
    constexpr double kb = 0.0722;
    constexpr double kg = 1.0 - kr - kb;

    const double yNorm = kr * r + kg * g + kb * b;
    const double cbNorm = (b - yNorm) / (2.0 * (1.0 - kb));
    const double crNorm = (r - yNorm) / (2.0 * (1.0 - kr));

    auto clampByte = [](double v) -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::llround(v), 0LL, 255LL));
    };

    const std::uint8_t yCode = clampByte(16.0 + yNorm * 219.0);
    const std::uint8_t uCode = clampByte(128.0 + cbNorm * 224.0);
    const std::uint8_t vCode = clampByte(128.0 + crNorm * 224.0);

    auto frame = std::make_shared<media::VideoFrame>();
    frame->format = media::VideoPixelFormat::NV12;
    frame->width = w;
    frame->height = h;
    frame->strideY = w;
    frame->strideUV = w;
    frame->colorSpace = core::ColorSpace::bt709Limited();
    frame->planeY.assign(static_cast<std::size_t>(w) * h, yCode);
    frame->planeUV.resize(static_cast<std::size_t>(w) * (h / 2U));
    for (std::size_t i = 0; i + 1 < frame->planeUV.size(); i += 2) {
        frame->planeUV[i + 0] = uCode;
        frame->planeUV[i + 1] = vCode;
    }
    return frame;
}

[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeSplitPatternRgba(
    std::uint32_t w,
    std::uint32_t h,
    std::array<std::uint8_t, 3> leftRgb,
    std::array<std::uint8_t, 3> rightRgb) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->referenceCanvasWidth = static_cast<float>(w);
    img->referenceCanvasHeight = static_cast<float>(h);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(img->strideBytes) * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const auto& c = (x < w / 2U) ? leftRgb : rightRgb;
            const std::size_t off =
                static_cast<std::size_t>(y) * img->strideBytes + static_cast<std::size_t>(x) * 4U;
            img->premulRgbaPixels[off + 0] = c[0];
            img->premulRgbaPixels[off + 1] = c[1];
            img->premulRgbaPixels[off + 2] = c[2];
            img->premulRgbaPixels[off + 3] = 255;
        }
    }
    return img;
}

[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeCenterBoxRgba(
    std::uint32_t w,
    std::uint32_t h,
    std::array<std::uint8_t, 3> outerRgb,
    std::array<std::uint8_t, 3> boxRgb) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->referenceCanvasWidth = static_cast<float>(w);
    img->referenceCanvasHeight = static_cast<float>(h);
    img->premulRgbaPixels.resize(static_cast<std::size_t>(img->strideBytes) * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const bool inBox =
                (x >= w / 4U && x < (3U * w) / 4U && y >= h / 4U && y < (3U * h) / 4U);
            const auto& c = inBox ? boxRgb : outerRgb;
            const std::size_t off =
                static_cast<std::size_t>(y) * img->strideBytes + static_cast<std::size_t>(x) * 4U;
            img->premulRgbaPixels[off + 0] = c[0];
            img->premulRgbaPixels[off + 1] = c[1];
            img->premulRgbaPixels[off + 2] = c[2];
            img->premulRgbaPixels[off + 3] = 255;
        }
    }
    return img;
}

TEST(TransitionsAndFiltersRenderTest, EmbeddedTransitionAndFilterQsbShadersLoadOnHeadlessD3D11) {
    ensureRenderShadersRegistered();

    const auto filterQsb = loadEmbeddedShader(":/cutpro/shaders/filter_layer.frag.qsb");
    ASSERT_TRUE(filterQsb.hasValue()) << filterQsb.error().message;
    EXPECT_TRUE(filterQsb->isValid());

    const auto transitionQsb = loadEmbeddedShader(":/cutpro/shaders/transition.frag.qsb");
    ASSERT_TRUE(transitionQsb.hasValue()) << transitionQsb.error().message;
    EXPECT_TRUE(transitionQsb->isValid());

    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    RenderFrameDescriptor desc;
    desc.targetWidth = 64;
    desc.targetHeight = 64;
    desc.layers.push_back(makeSolidLayer(0.2f, 0.4f, 0.8f));
    const auto rb = compositor.renderToRgba8(desc);
    ASSERT_TRUE(rb.hasValue()) << rb.error().message;
}

TEST(TransitionsAndFiltersRenderTest, AllElevenBuiltInTransitionsMidpointAndSingleClipPixelVerification) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 200;
    constexpr std::uint32_t kH = 120;

    auto renderTransition = [&](const std::string& slug,
                                float u,
                                std::vector<LayerRenderItem> outLayers,
                                std::vector<LayerRenderItem> inLayers,
                                core::ColorRGBA clear = {0.0f, 0.0f, 0.0f, 1.0f}) {
        const auto* spec = core::TransitionCatalog::findTransition(slug);
        EXPECT_NE(spec, nullptr) << slug;

        auto sub = std::make_shared<TransitionSubPass>();
        sub->shaderMode = (spec != nullptr) ? spec->shaderMode : 0;
        sub->progress01 = u;
        sub->softness = 0.04f;
        sub->blurRadius = 0.05f;
        sub->zoomFactor = 1.8f;
        sub->outgoingLayers = std::move(outLayers);
        sub->incomingLayers = std::move(inLayers);

        RenderFrameDescriptor desc;
        desc.targetWidth = kW;
        desc.targetHeight = kH;
        desc.clearColor = clear;

        LayerRenderItem item;
        item.transitionPass = std::move(sub);
        item.fitMode = SpatialFitMode::Stretch;
        item.opacity = 1.0f;
        desc.layers.push_back(std::move(item));

        auto res = compositor.renderToRgba8(desc);
        EXPECT_TRUE(res.hasValue()) << (res.hasValue() ? "" : res.error().message);
        return res.value();
    };

    const LayerRenderItem redLayer = makeSolidLayer(1.0f, 0.0f, 0.0f);
    const LayerRenderItem blueLayer = makeSolidLayer(0.0f, 0.0f, 1.0f);

    // 1. cross_dissolve (u = 0.5): Red (255,0,0) + Blue (0,0,255) -> ~(128, 0, 128)
    {
        const auto img = renderTransition("cross_dissolve", 0.5f, {redLayer}, {blueLayer});
        const auto px = pixelRgba(img, 100, 60);
        EXPECT_NEAR(px[0], 128, 3);
        EXPECT_NEAR(px[1], 0, 2);
        EXPECT_NEAR(px[2], 128, 3);
    }

    // 2. dip_to_black (u = 0.5): near pure black (0, 0, 0)
    {
        const auto img = renderTransition("dip_to_black", 0.5f, {redLayer}, {blueLayer});
        const auto px = pixelRgba(img, 100, 60);
        EXPECT_LE(px[0], 3);
        EXPECT_LE(px[1], 3);
        EXPECT_LE(px[2], 3);
    }

    // 3. dip_to_white (u = 0.5): near pure white (255, 255, 255)
    {
        const auto img = renderTransition("dip_to_white", 0.5f, {redLayer}, {blueLayer});
        const auto px = pixelRgba(img, 100, 60);
        EXPECT_GE(px[0], 252);
        EXPECT_GE(px[1], 252);
        EXPECT_GE(px[2], 252);
    }

    // 4. wipe_left (right -> left): left side still Red (A), right side already Blue (B)
    {
        const auto img = renderTransition("wipe_left", 0.5f, {redLayer}, {blueLayer});
        const auto leftPx = pixelRgba(img, 30, 60);
        const auto rightPx = pixelRgba(img, 170, 60);
        EXPECT_NEAR(leftPx[0], 255, 2);
        EXPECT_NEAR(leftPx[2], 0, 2);
        EXPECT_NEAR(rightPx[0], 0, 2);
        EXPECT_NEAR(rightPx[2], 255, 2);
    }

    // 5. wipe_right (left -> right): left side Blue (B), right side Red (A)
    {
        const auto img = renderTransition("wipe_right", 0.5f, {redLayer}, {blueLayer});
        const auto leftPx = pixelRgba(img, 30, 60);
        const auto rightPx = pixelRgba(img, 170, 60);
        EXPECT_NEAR(leftPx[0], 0, 2);
        EXPECT_NEAR(leftPx[2], 255, 2);
        EXPECT_NEAR(rightPx[0], 255, 2);
        EXPECT_NEAR(rightPx[2], 0, 2);
    }

    // 6. wipe_up (bottom -> top): top side Red (A), bottom side Blue (B)
    {
        const auto img = renderTransition("wipe_up", 0.5f, {redLayer}, {blueLayer});
        const auto topPx = pixelRgba(img, 100, 20);
        const auto botPx = pixelRgba(img, 100, 100);
        EXPECT_NEAR(topPx[0], 255, 2);
        EXPECT_NEAR(topPx[2], 0, 2);
        EXPECT_NEAR(botPx[0], 0, 2);
        EXPECT_NEAR(botPx[2], 255, 2);
    }

    // 7. wipe_down (top -> bottom): top side Blue (B), bottom side Red (A)
    {
        const auto img = renderTransition("wipe_down", 0.5f, {redLayer}, {blueLayer});
        const auto topPx = pixelRgba(img, 100, 20);
        const auto botPx = pixelRgba(img, 100, 100);
        EXPECT_NEAR(topPx[0], 0, 2);
        EXPECT_NEAR(topPx[2], 255, 2);
        EXPECT_NEAR(botPx[0], 255, 2);
        EXPECT_NEAR(botPx[2], 0, 2);
    }

    // 8 & 9. slide_left and slide_right with asymmetric 2-half frames to prove spatial shift!
    // Outgoing A: Left=Red(255,0,0), Right=Yellow(255,255,0)
    // Incoming B: Left=Cyan(0,255,255), Right=Blue(0,0,255)
    {
        LayerRenderItem splitA;
        splitA.rgbaFrame = makeSplitPatternRgba(kW, kH, {255, 0, 0}, {255, 255, 0});
        splitA.fitMode = SpatialFitMode::Stretch;

        LayerRenderItem splitB;
        splitB.rgbaFrame = makeSplitPatternRgba(kW, kH, {0, 255, 255}, {0, 0, 255});
        splitB.fitMode = SpatialFitMode::Stretch;

        // At u=0.5 in slide_left: A shifted left by 0.5 -> left half of screen shows A's RIGHT half (Yellow)!
        // B entered from right by 0.5 -> right half of screen shows B's LEFT half (Cyan)!
        const auto slLeft = renderTransition("slide_left", 0.5f, {splitA}, {splitB});
        const auto slLeftL = pixelRgba(slLeft, 50, 60);
        const auto slLeftR = pixelRgba(slLeft, 150, 60);
        EXPECT_NEAR(slLeftL[0], 255, 3);
        EXPECT_NEAR(slLeftL[1], 255, 3);
        EXPECT_NEAR(slLeftL[2], 0, 3);
        EXPECT_NEAR(slLeftR[0], 0, 3);
        EXPECT_NEAR(slLeftR[1], 255, 3);
        EXPECT_NEAR(slLeftR[2], 255, 3);

        // At u=0.5 in slide_right: B entered from left -> left half shows B's RIGHT half (Blue);
        // A shifted right -> right half shows A's LEFT half (Red)!
        const auto slRight = renderTransition("slide_right", 0.5f, {splitA}, {splitB});
        const auto slRightL = pixelRgba(slRight, 50, 60);
        const auto slRightR = pixelRgba(slRight, 150, 60);
        EXPECT_NEAR(slRightL[0], 0, 3);
        EXPECT_NEAR(slRightL[1], 0, 3);
        EXPECT_NEAR(slRightL[2], 255, 3);
        EXPECT_NEAR(slRightR[0], 255, 3);
        EXPECT_NEAR(slRightR[1], 0, 3);
        EXPECT_NEAR(slRightR[2], 0, 3);
    }

    // 10 & 11. zoom_in and blur_dissolve: intermediate u=0.5 differs from both u=0.0 and u=1.0
    {
        LayerRenderItem boxA;
        boxA.rgbaFrame = makeCenterBoxRgba(kW, kH, {20, 20, 20}, {240, 40, 40});
        boxA.fitMode = SpatialFitMode::Stretch;

        LayerRenderItem boxB;
        boxB.rgbaFrame = makeCenterBoxRgba(kW, kH, {20, 20, 220}, {40, 240, 40});
        boxB.fitMode = SpatialFitMode::Stretch;

        const auto z0 = renderTransition("zoom_in", 0.0f, {boxA}, {boxB});
        const auto zMid = renderTransition("zoom_in", 0.5f, {boxA}, {boxB});
        const auto z1 = renderTransition("zoom_in", 1.0f, {boxA}, {boxB});
        // Sample just outside original `[50..150]` box (`x = 40, y = 60`):
        // At u=0: outer A (R=20). At u=0.5: zoomed-in A expands its red box outward while blending B!
        const auto pZ0 = pixelRgba(z0, 40, 60);
        const auto pZMid = pixelRgba(zMid, 40, 60);
        const auto pZ1 = pixelRgba(z1, 40, 60);
        EXPECT_GT(std::abs(pZMid[0] - pZ0[0]), 40);
        EXPECT_GT(std::abs(pZMid[0] - pZ1[0]), 40);

        // blur_dissolve at u=0.5 blurs across the sharp box edge at `x = 50`!
        const auto b0 = renderTransition("blur_dissolve", 0.0f, {boxA}, {boxB});
        const auto bMid = renderTransition("blur_dissolve", 0.5f, {boxA}, {boxB});
        const auto b1 = renderTransition("blur_dissolve", 1.0f, {boxA}, {boxB});
        const auto edge0 = pixelRgba(b0, 48, 60);   // Just outside box at u=0 -> dark outer (R=20)
        const auto edgeMid = pixelRgba(bMid, 48, 60); // Blurred across box edge at u=0.5!
        const auto edge1 = pixelRgba(b1, 48, 60);
        EXPECT_GT(edgeMid[0], edge0[0] + 25);
        EXPECT_NE(edgeMid[2], edge1[2]);
    }

    // 12. Single-clip fade-in (empty outgoing -> Blue incoming) and fade-out (Red outgoing -> empty incoming)
    // over a pure Green `(0, 255, 0)` background canvas!
    {
        const core::ColorRGBA greenBg{0.0f, 1.0f, 0.0f, 1.0f};
        const auto fadeInMid = renderTransition("cross_dissolve", 0.5f, {}, {blueLayer}, greenBg);
        const auto pxIn = pixelRgba(fadeInMid, 100, 60);
        EXPECT_NEAR(pxIn[0], 0, 3);
        EXPECT_NEAR(pxIn[1], 127, 4);
        EXPECT_NEAR(pxIn[2], 128, 4);

        const auto fadeOutMid = renderTransition("cross_dissolve", 0.5f, {redLayer}, {}, greenBg);
        const auto pxOut = pixelRgba(fadeOutMid, 100, 60);
        EXPECT_NEAR(pxOut[0], 128, 4);
        EXPECT_NEAR(pxOut[1], 127, 4);
        EXPECT_NEAR(pxOut[2], 0, 3);
    }
}

TEST(TransitionsAndFiltersRenderTest, OneClickFiltersIdentityGrayscaleWarmCoolIntensityAndLayerTypes) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 120;
    const auto nv12Sample = makeSolidNv12Frame(kW, kH, 190, 120, 90);

    auto renderNv12WithDirectFilter = [&](std::optional<FilterRenderParams> flt) {
        RenderFrameDescriptor desc;
        desc.targetWidth = kW;
        desc.targetHeight = kH;
        LayerRenderItem item;
        item.videoFrame = nv12Sample;
        item.filter = flt;
        item.fitMode = SpatialFitMode::Stretch;
        desc.layers.push_back(std::move(item));
        return compositor.renderToRgba8(desc).value();
    };

    const auto unfilteredImg = renderNv12WithDirectFilter(std::nullopt);
    const auto basePx = pixelRgba(unfilteredImg, 80, 60);

    // 1. Direct `filter_layer.frag` test at `intensity = 0.0`: MUST equal unfiltered within <= 1/255!
    const auto* noirSpec = core::FilterPresetCatalog::findPreset("noir_bw");
    ASSERT_NE(noirSpec, nullptr);
    const auto zeroIntensityImg =
        renderNv12WithDirectFilter(FilterRenderParams{noirSpec->look, 0.0f});
    const auto zeroPx = pixelRgba(zeroIntensityImg, 80, 60);
    EXPECT_LE(std::abs(zeroPx[0] - basePx[0]), 1);
    EXPECT_LE(std::abs(zeroPx[1] - basePx[1]), 1);
    EXPECT_LE(std::abs(zeroPx[2] - basePx[2]), 1);

    // 2. `noir_bw` at `intensity = 1.0`: neutral grayscale (`|R - G| <= 2` and `|G - B| <= 2`)
    const auto noirImg = renderNv12WithDirectFilter(FilterRenderParams{noirSpec->look, 1.0f});
    const auto noirPx = pixelRgba(noirImg, 80, 60);
    EXPECT_LE(std::abs(noirPx[0] - noirPx[1]), 2);
    EXPECT_LE(std::abs(noirPx[1] - noirPx[2]), 2);

    // 3. `golden_hour` increases warmth (`R - B`) vs `nordic_cool` which decreases `R - B`
    const auto* goldenSpec = core::FilterPresetCatalog::findPreset("golden_hour");
    const auto* nordicSpec = core::FilterPresetCatalog::findPreset("nordic_cool");
    ASSERT_NE(goldenSpec, nullptr);
    ASSERT_NE(nordicSpec, nullptr);

    const auto neutralGrayNv12 = makeSolidNv12Frame(kW, kH, 128, 128, 128);
    auto renderGrayWithLook = [&](const core::FilterLookParams& look) {
        RenderFrameDescriptor d;
        d.targetWidth = kW;
        d.targetHeight = kH;
        LayerRenderItem item;
        item.videoFrame = neutralGrayNv12;
        item.filter = FilterRenderParams{look, 1.0f};
        item.fitMode = SpatialFitMode::Stretch;
        d.layers.push_back(std::move(item));
        return pixelRgba(compositor.renderToRgba8(d).value(), 80, 60);
    };

    const auto warmPx = renderGrayWithLook(goldenSpec->look);
    const auto coolPx = renderGrayWithLook(nordicSpec->look);
    const int warmDeltaRB = warmPx[0] - warmPx[2];
    const int coolDeltaRB = coolPx[0] - coolPx[2];
    EXPECT_GT(warmDeltaRB, 20);
    EXPECT_LT(coolDeltaRB, -20);

    // 4. `intensity = 0.5` via `SequenceSnapshot` + `RenderGraphCompiler` falls strictly between 0.0 and 1.0,
    // AND verify `filter_layer.frag` works cleanly over `TextClipSource` and `StickerClipSource`!
    const auto halfNoirImg = renderNv12WithDirectFilter(FilterRenderParams{noirSpec->look, 0.5f});
    const auto halfPx = pixelRgba(halfNoirImg, 80, 60);
    // Base pixel has `R > B` (~190 vs ~90); full noir has `R == B`; half noir has `0 < (R - B) < (baseR - baseB)`!
    const int baseChromaSpread = basePx[0] - basePx[2];
    const int halfChromaSpread = halfPx[0] - halfPx[2];
    EXPECT_GT(halfChromaSpread, 15);
    EXPECT_LT(halfChromaSpread, baseChromaSpread - 15);

    // Verify `RenderGraphCompiler` compiles filtered `TextClipSource` and `StickerClipSource` into neutral B&W!
    core::Project proj;
    core::Sequence seq;
    seq.id = core::SequenceId{"seq_flt_overlays"};
    seq.width = 320;
    seq.height = 180;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::StickerClipSource starSrc;
    starSrc.stickerId = "builtin:star_burst"; // Bright gold/yellow star
    core::Clip starClip;
    starClip.id = core::ClipId{"c_star"};
    starClip.source = starSrc;
    starClip.timelineStart = core::RationalTime{0, core::kRate30};
    starClip.duration = core::RationalTime{30, core::kRate30};
    starClip.transform.scale.setStaticValue(core::Vec2{2.5f, 2.5f});
    ASSERT_TRUE(core::FilterPresetCatalog::setOrUpdateClipFilter(starClip, "noir_bw", 1.0f, true));
    v1.clips.push_back(starClip);

    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::TextClipSource txtSrc;
    txtSrc.text = "COLORFUL BOX";
    txtSrc.style.fontSize = 64.0f;
    txtSrc.style.fillColor = core::ColorRGBA{1.0f, 0.1f, 0.1f, 1.0f};
    txtSrc.style.backgroundBox =
        core::TextBoxStyle{true, core::ColorRGBA{0.1f, 0.4f, 1.0f, 1.0f}, 20.0f, 12.0f, 6.0f};
    core::Clip txtClip;
    txtClip.id = core::ClipId{"c_txt"};
    txtClip.source = txtSrc;
    txtClip.timelineStart = core::RationalTime{0, core::kRate30};
    txtClip.duration = core::RationalTime{30, core::kRate30};
    ASSERT_TRUE(core::FilterPresetCatalog::setOrUpdateClipFilter(txtClip, "noir_bw", 1.0f, true));
    v2.clips.push_back(txtClip);

    seq.tracks.push_back(v1);
    seq.tracks.push_back(v2);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());
    const auto compiledDesc = RenderGraphCompiler::compile(
        *snap.value(), core::RationalTime{5, core::kRate30}, PreviewScale::Full, nullptr);
    const auto bwOverlayImg = compositor.renderToRgba8(compiledDesc).value();

    std::size_t nonBlackGrayPixels = 0;
    for (std::uint32_t y = 0; y < bwOverlayImg.height; ++y) {
        for (std::uint32_t x = 0; x < bwOverlayImg.width; ++x) {
            const auto p = pixelRgba(bwOverlayImg, x, y);
            if (p[0] > 25 || p[1] > 25 || p[2] > 25) {
                ++nonBlackGrayPixels;
                EXPECT_LE(std::abs(p[0] - p[1]), 2);
                EXPECT_LE(std::abs(p[1] - p[2]), 2);
            }
        }
    }
    EXPECT_GT(nonBlackGrayPixels, 400u);
}

TEST(TransitionsAndFiltersRenderTest, UnfilledTemplatePlaceholderRendersVisualSlateAndSwapsToRealVideo) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    const auto starters = core::buildBuiltInStarterTemplates();
    ASSERT_FALSE(starters.empty());
    auto projRes = core::instantiateTemplate(starters[0]); // `reels_opener_9x16`
    ASSERT_TRUE(projRes.hasValue()) << projRes.error().message;
    core::Project proj = std::move(projRes.value());

    // 1. Before swapping media: `slot_hook` at t=1.0s (frame 30) renders a legible dark-slate card
    //    even with `frameLookup == nullptr` (NOT a blank black frame)!
    const auto snapBefore =
        core::SequenceSnapshot::create(proj, core::SequenceId{"seq_main"}, 1);
    ASSERT_TRUE(snapBefore.hasValue());

    const auto slateDesc = RenderGraphCompiler::compile(
        *snapBefore.value(),
        core::RationalTime{30, core::kRate30},
        PreviewScale::Quarter, // 270x480
        nullptr);
    const auto slateImgRes = compositor.renderToRgba8(slateDesc);
    ASSERT_TRUE(slateImgRes.hasValue()) << slateImgRes.error().message;
    const auto& slateImg = slateImgRes.value();

    std::size_t slateCardPixels = 0;
    std::size_t brightGlyphOrBorderPixels = 0;
    for (std::uint32_t y = slateImg.height / 3U; y < (slateImg.height * 2U) / 3U; ++y) {
        for (std::uint32_t x = 16; x + 16 < slateImg.width; ++x) {
            const auto p = pixelRgba(slateImg, x, y);
            if (p[0] > 12 || p[1] > 16 || p[2] > 28) {
                ++slateCardPixels;
            }
            if (p[0] > 140 || p[1] > 150 || p[2] > 180) {
                ++brightGlyphOrBorderPixels;
            }
        }
    }
    EXPECT_GT(slateCardPixels, 4000u);
    EXPECT_GT(brightGlyphOrBorderPixels, 50u);

    // 2. Replace `slot_hook` with a real Green `NV12` video asset -> renders Green video instead of slate!
    core::MediaAsset greenAsset;
    greenAsset.id = core::AssetId{"asset_green_reel"};
    greenAsset.name = "Green Reel Clip";
    greenAsset.filePath = std::filesystem::path("virtual://green_reel.mp4");
    greenAsset.kind = core::MediaKind::Video;
    greenAsset.duration = core::RationalTime{90, core::kRate30};
    greenAsset.video = core::VideoStreamInfo{
        270, 480, core::kRate30, false, "nv12", "raw", core::ColorSpace::bt709Limited()};

    core::ReplacePlaceholderMediaCommand swapCmd(
        core::PlaceholderId{"slot_hook"},
        greenAsset,
        core::PlaceholderDurationPolicy::TrimToSlot);
    ASSERT_TRUE(swapCmd.execute(proj).hasValue());

    const auto snapAfter =
        core::SequenceSnapshot::create(proj, core::SequenceId{"seq_main"}, 2);
    ASSERT_TRUE(snapAfter.hasValue());

    const auto greenFrame = makeSolidNv12Frame(270, 480, 20, 230, 30);
    const auto swappedDesc = RenderGraphCompiler::compile(
        *snapAfter.value(),
        core::RationalTime{30, core::kRate30},
        PreviewScale::Quarter,
        [&](const core::MediaAsset& asset, const core::RationalTime&) -> std::shared_ptr<const media::VideoFrame> {
            if (asset.id == core::AssetId{"asset_green_reel"}) {
                return greenFrame;
            }
            return nullptr;
        });

    const auto swappedImgRes = compositor.renderToRgba8(swappedDesc);
    ASSERT_TRUE(swappedImgRes.hasValue()) << swappedImgRes.error().message;
    // Sample lower half (`x = 135, y = 360`, away from the top `y = -0.28` title box) -> bright Green!
    const auto centerPx = pixelRgba(swappedImgRes.value(), 135, 360);
    EXPECT_GT(centerPx[1], 180);
    EXPECT_LT(centerPx[0], 80);
    EXPECT_LT(centerPx[2], 80);
}

} // namespace
} // namespace cutpro::render
