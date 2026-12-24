#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/video_fx_catalog.h>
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

// Builds a structured premultiplied RGBA8 test pattern (`160x96`):
// - Dark neutral background `(28, 32, 42, 255)`
// - Crisp bright vertical bar `x in [72..88)` `(242, 244, 248, 255)`
// - Crisp warm horizontal bar `y in [42..54)` `(220, 140, 55, 255)`
// - Off-center cyan accent square `[24..44) x [18..36)` `(40, 210, 235, 255)`
[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeStructuredTestPatternRgba(std::uint32_t w,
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
            std::array<std::uint8_t, 4> c{28, 32, 42, 255};
            if (x >= 24U && x < 44U && y >= 18U && y < 36U) {
                c = {40, 210, 235, 255};
            }
            if (y >= h / 2U - 6U && y < h / 2U + 6U) {
                c = {220, 140, 55, 255};
            }
            if (x >= w / 2U - 8U && x < w / 2U + 8U) {
                c = {242, 244, 248, 255};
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

[[nodiscard]] double computeMeanAbsRgbDiff(const ReadbackRgbaFrame& a,
                                           const ReadbackRgbaFrame& b) {
    if (a.width != b.width || a.height != b.height || a.width == 0 || a.height == 0) {
        return 999.0;
    }
    double sum = 0.0;
    const std::size_t count = static_cast<std::size_t>(a.width) * a.height * 3U;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const auto pa = a.pixelAt(x, y);
            const auto pb = b.pixelAt(x, y);
            sum += std::abs(static_cast<int>(pa[0]) - static_cast<int>(pb[0]));
            sum += std::abs(static_cast<int>(pa[1]) - static_cast<int>(pb[1]));
            sum += std::abs(static_cast<int>(pa[2]) - static_cast<int>(pb[2]));
        }
    }
    return sum / static_cast<double>(count);
}

[[nodiscard]] int computeMaxChannelDiff(const ReadbackRgbaFrame& a, const ReadbackRgbaFrame& b) {
    int maxDiff = 0;
    for (std::uint32_t y = 0; y < a.height; ++y) {
        for (std::uint32_t x = 0; x < a.width; ++x) {
            const auto pa = a.pixelAt(x, y);
            const auto pb = b.pixelAt(x, y);
            for (int ch = 0; ch < 4; ++ch) {
                maxDiff =
                    std::max(maxDiff, std::abs(static_cast<int>(pa[ch]) - static_cast<int>(pb[ch])));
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

TEST(VideoFxRenderTest,
     All30EffectsCompilePassIdentityAtZeroAndProduceMeasurableChangeAtFullIntensity) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 96;
    const auto srcPattern = makeStructuredTestPatternRgba(kW, kH);

    // Baseline raw frame without any Video FX
    RenderFrameDescriptor baseDesc;
    baseDesc.targetWidth = kW;
    baseDesc.targetHeight = kH;
    LayerRenderItem baseLayer;
    baseLayer.rgbaFrame = srcPattern;
    baseLayer.fitMode = SpatialFitMode::Stretch;
    baseDesc.layers.push_back(baseLayer);

    const auto rawRes = comp.renderToRgba8(baseDesc);
    ASSERT_TRUE(rawRes.hasValue()) << rawRes.error().message;
    const ReadbackRgbaFrame& rawFrame = rawRes.value();

    const auto& specs = core::VideoFxCatalog::builtInEffects();
    ASSERT_EQ(specs.size(), 30U);

    for (const core::VideoFxSpec& spec : specs) {
        // 1. Identity at `intensity = 0.0f` directly through the shader pipeline
        {
            RenderFrameDescriptor zeroDesc = baseDesc;
            VideoFxPassParams zeroPass;
            zeroPass.shaderPass = spec.shaderPass;
            zeroPass.shaderMode = spec.shaderMode;
            zeroPass.intensity = 0.00005f; // Exercises shader identity branch (`<= 0.0001`)
            zeroPass.speed = spec.defaultSpeed;
            zeroPass.paramA = spec.defaultParamA;
            zeroPass.paramB = spec.defaultParamB;
            zeroPass.tintColor = spec.accentColor;
            zeroPass.timeSeconds = 0.25f;
            zeroDesc.layers[0].videoFxPasses = {zeroPass};

            const auto zeroRes = comp.renderToRgba8(zeroDesc);
            ASSERT_TRUE(zeroRes.hasValue()) << "FX zero-pass failed for " << spec.id << ": "
                                            << zeroRes.error().message;
            EXPECT_LE(computeMaxChannelDiff(rawFrame, zeroRes.value()), 1)
                << "Identity mismatch for FX: " << spec.id;
        }

        // 2. Full `intensity = 1.0f` produces valid premultiplied pixels & measurable visual change
        {
            RenderFrameDescriptor fullDesc = baseDesc;
            VideoFxPassParams fullPass;
            fullPass.shaderPass = spec.shaderPass;
            fullPass.shaderMode = spec.shaderMode;
            fullPass.intensity = 1.0f;
            fullPass.speed = std::max(spec.defaultSpeed, 1.0f);
            fullPass.paramA = spec.defaultParamA;
            fullPass.paramB = spec.defaultParamB;
            fullPass.tintColor = spec.accentColor;
            // Note: `strobe_flash` peaks at integer multiples of `0.25s / speed` (`0.25s` at `1.0x`)
            fullPass.timeSeconds = 0.25f;
            fullDesc.layers[0].videoFxPasses = {fullPass};

            const auto fullRes = comp.renderToRgba8(fullDesc);
            ASSERT_TRUE(fullRes.hasValue()) << "FX render failed for " << spec.id << ": "
                                            << fullRes.error().message;
            const auto& out = fullRes.value();
            ASSERT_EQ(out.width, kW);
            ASSERT_EQ(out.height, kH);

            // Check premultiplied invariant (`R, G, B <= A + 1`) across all pixels
            for (std::uint32_t y = 0; y < kH; y += 4U) {
                for (std::uint32_t x = 0; x < kW; x += 4U) {
                    const auto px = out.pixelAt(x, y);
                    EXPECT_LE(static_cast<int>(px[0]), static_cast<int>(px[3]) + 1) << spec.id;
                    EXPECT_LE(static_cast<int>(px[1]), static_cast<int>(px[3]) + 1) << spec.id;
                    EXPECT_LE(static_cast<int>(px[2]), static_cast<int>(px[3]) + 1) << spec.id;
                }
            }

            const double mad = computeMeanAbsRgbDiff(rawFrame, out);
            const int maxD = computeMaxChannelDiff(rawFrame, out);
            EXPECT_GT(mad, 0.15) << "Expected measurable frame change for FX: " << spec.id;
            EXPECT_GE(maxD, 8) << "Expected clear peak pixel delta for FX: " << spec.id;
        }
    }
}

TEST(VideoFxRenderTest, TargetedVisualAndMathematicalAssertionsAcrossKeyEffects) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 96;

    // Helper building a black-background (`0,0,0,255`) image with a sharp vertical white bar `x in [70..90)`
    auto whiteBarImg = std::make_shared<RgbaImageFrame>();
    whiteBarImg->width = kW;
    whiteBarImg->height = kH;
    whiteBarImg->strideBytes = kW * 4U;
    whiteBarImg->premulRgbaPixels.resize(static_cast<std::size_t>(kW) * kH * 4U, 0U);
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            const std::uint8_t v = (x >= 70U && x < 90U) ? 255U : 0U;
            const std::size_t idx = (static_cast<std::size_t>(y) * kW + x) * 4U;
            whiteBarImg->premulRgbaPixels[idx + 0] = v;
            whiteBarImg->premulRgbaPixels[idx + 1] = v;
            whiteBarImg->premulRgbaPixels[idx + 2] = v;
            whiteBarImg->premulRgbaPixels[idx + 3] = 255U;
        }
    }

    auto renderWithSingleFx = [&](const std::shared_ptr<RgbaImageFrame>& src,
                                  const std::string& fxId,
                                  float intensity,
                                  float timeSec,
                                  float paramA,
                                  float paramB,
                                  core::ColorRGBA clearCol = {0.0f, 0.0f, 0.0f, 1.0f}) {
        const auto* spec = core::VideoFxCatalog::findEffect(fxId);
        RenderFrameDescriptor d;
        d.targetWidth = kW;
        d.targetHeight = kH;
        d.clearColor = clearCol;
        LayerRenderItem l;
        l.rgbaFrame = src;
        l.fitMode = SpatialFitMode::Stretch;
        VideoFxPassParams p;
        p.shaderPass = spec->shaderPass;
        p.shaderMode = spec->shaderMode;
        p.intensity = intensity;
        p.speed = 1.0f;
        p.paramA = paramA;
        p.paramB = paramB;
        p.tintColor = spec->accentColor;
        p.timeSeconds = timeSec;
        l.videoFxPasses.push_back(p);
        d.layers.push_back(std::move(l));
        return comp.renderToRgba8(d);
    };

    // 1. `rgb_split` (`angle = 0`, pure horizontal): separates R & B on vertical white bar edges!
    {
        const auto res = renderWithSingleFx(whiteBarImg, "rgb_split", 1.0f, 0.0f, 0.0f, 0.8f);
        ASSERT_TRUE(res.hasValue());
        // `sR = fetch(uv - shift)` shifts R right (`x ~ 92`), `sB = fetch(uv + shift)` shifts B left (`x ~ 67`)
        const auto leftFringe = res->pixelAt(67, kH / 2U);
        const auto rightFringe = res->pixelAt(92, kH / 2U);
        EXPECT_GT(static_cast<int>(leftFringe[2]), static_cast<int>(leftFringe[0]) + 120);
        EXPECT_GT(static_cast<int>(rightFringe[0]), static_cast<int>(rightFringe[2]) + 120);
    }

    // 2. `gaussian_blur`: softens the sharp black->white step at `x = 70`!
    {
        const auto res = renderWithSingleFx(whiteBarImg, "gaussian_blur", 1.0f, 0.0f, 0.8f, 0.8f);
        ASSERT_TRUE(res.hasValue());
        const auto outsideBeforeEdge = res->pixelAt(67, kH / 2U);
        const auto insideAfterEdge = res->pixelAt(72, kH / 2U);
        EXPECT_GT(outsideBeforeEdge[0], 15U);
        EXPECT_LT(outsideBeforeEdge[0], 220U);
        EXPECT_GT(insideAfterEdge[0], outsideBeforeEdge[0]);
        EXPECT_LT(insideAfterEdge[0], 250U);
    }

    // 3. `neon_edge`: flat background `(12, 12)` stays dark while bar edge `(70, 48)` glows brightly!
    {
        const auto res = renderWithSingleFx(whiteBarImg, "neon_edge", 1.0f, 0.0f, 0.55f, 0.8f);
        ASSERT_TRUE(res.hasValue());
        const auto flatBg = res->pixelAt(12, 12);
        const auto edgePx = res->pixelAt(70, kH / 2U);
        EXPECT_LE(std::max({flatBg[0], flatBg[1], flatBg[2]}), 5U);
        EXPECT_GT(std::max({edgePx[0], edgePx[1], edgePx[2]}), 160U);
    }

    // 4. `light_leak` & `lens_flare`: strictly boost frame brightness over dark input
    {
        const auto structured = makeStructuredTestPatternRgba(kW, kH);
        const auto raw = renderWithSingleFx(structured, "light_leak", 0.0f, 0.2f, 0.65f, 0.5f);
        const auto leak = renderWithSingleFx(structured, "light_leak", 1.0f, 0.2f, 0.65f, 0.5f);
        const auto flare = renderWithSingleFx(structured, "lens_flare", 1.0f, 0.2f, 0.5f, 0.5f);
        ASSERT_TRUE(raw.hasValue() && leak.hasValue() && flare.hasValue());
        const double rawLum = computeMeanLuma(raw.value());
        EXPECT_GT(computeMeanLuma(leak.value()), rawLum + 8.0);
        EXPECT_GT(computeMeanLuma(flare.value()), rawLum + 8.0);
    }

    // 5. `camera_shake`: shifts frame content across `t0 != t1`
    {
        const auto structured = makeStructuredTestPatternRgba(kW, kH);
        const auto t0 = renderWithSingleFx(structured, "camera_shake", 1.0f, 0.05f, 0.6f, 0.5f);
        const auto t1 = renderWithSingleFx(structured, "camera_shake", 1.0f, 0.23f, 0.6f, 0.5f);
        ASSERT_TRUE(t0.hasValue() && t1.hasValue());
        EXPECT_GT(computeMeanAbsRgbDiff(t0.value(), t1.value()), 2.0);
    }

    // 6. `strobe_flash`: peak flash (`t = 0.0s`) strongly brighter than raw & trough (`t = 0.18s`)
    {
        const auto structured = makeStructuredTestPatternRgba(kW, kH);
        const auto raw = renderWithSingleFx(structured, "strobe_flash", 0.0f, 0.0f, 0.4f, 0.2f);
        const auto peak = renderWithSingleFx(structured, "strobe_flash", 1.0f, 0.0f, 0.4f, 0.2f);
        const auto trough = renderWithSingleFx(structured, "strobe_flash", 1.0f, 0.18f, 0.4f, 0.2f);
        ASSERT_TRUE(raw.hasValue() && peak.hasValue() && trough.hasValue());
        EXPECT_GT(computeMeanLuma(peak.value()), computeMeanLuma(raw.value()) + 65.0);
        EXPECT_GT(computeMeanLuma(peak.value()), computeMeanLuma(trough.value()) + 55.0);
    }

    // 7. `wave_ripple` & `fisheye`: warp off-center vertical lines away from straight column
    {
        auto offCenterLine = std::make_shared<RgbaImageFrame>();
        offCenterLine->width = kW;
        offCenterLine->height = kH;
        offCenterLine->strideBytes = kW * 4U;
        offCenterLine->premulRgbaPixels.resize(static_cast<std::size_t>(kW) * kH * 4U, 0U);
        for (std::uint32_t y = 0; y < kH; ++y) {
            for (std::uint32_t x = 0; x < kW; ++x) {
                const std::uint8_t v = (x >= 38U && x < 44U) ? 255U : 0U;
                const std::size_t idx = (static_cast<std::size_t>(y) * kW + x) * 4U;
                offCenterLine->premulRgbaPixels[idx + 0] = v;
                offCenterLine->premulRgbaPixels[idx + 1] = v;
                offCenterLine->premulRgbaPixels[idx + 2] = v;
                offCenterLine->premulRgbaPixels[idx + 3] = 255U;
            }
        }
        const auto raw = renderWithSingleFx(offCenterLine, "wave_ripple", 0.0f, 0.1f, 0.6f, 0.5f);
        const auto rippled =
            renderWithSingleFx(offCenterLine, "wave_ripple", 1.0f, 0.1f, 0.6f, 0.5f);
        const auto fisheye =
            renderWithSingleFx(offCenterLine, "fisheye", 1.0f, 0.0f, 0.85f, 0.2f);
        ASSERT_TRUE(raw.hasValue() && rippled.hasValue() && fisheye.hasValue());
        EXPECT_GT(computeMeanAbsRgbDiff(raw.value(), rippled.value()), 1.0);
        EXPECT_GT(computeMeanAbsRgbDiff(raw.value(), fisheye.value()), 1.0);
    }

    // 8. `drop_shadow`: adds dark alpha halo behind masked/cutout foreground (`alpha = 0` outside)
    {
        auto cutoutFg = std::make_shared<RgbaImageFrame>();
        cutoutFg->width = kW;
        cutoutFg->height = kH;
        cutoutFg->strideBytes = kW * 4U;
        cutoutFg->premulRgbaPixels.assign(static_cast<std::size_t>(kW) * kH * 4U, 0U);
        for (std::uint32_t y = 24; y < 64; ++y) {
            for (std::uint32_t x = 48; x < 96; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * kW + x) * 4U;
                cutoutFg->premulRgbaPixels[idx + 0] = 240U;
                cutoutFg->premulRgbaPixels[idx + 1] = 240U;
                cutoutFg->premulRgbaPixels[idx + 2] = 240U;
                cutoutFg->premulRgbaPixels[idx + 3] = 255U;
            }
        }
        const auto shadowRes = renderWithSingleFx(
            cutoutFg, "drop_shadow", 1.0f, 0.0f, 0.65f, 0.45f, {0.0f, 0.0f, 0.0f, 0.0f});
        ASSERT_TRUE(shadowRes.hasValue());
        // Down-right of `[48..96) x [24..64)` at `(102, 50)` has dark premul shadow with `A > 60`!
        const auto haloPx = shadowRes->pixelAt(102, 50);
        const auto farTopLeft = shadowRes->pixelAt(20, 10);
        const auto fgInside = shadowRes->pixelAt(72, 44);
        EXPECT_GT(haloPx[3], 60U);
        EXPECT_LE(haloPx[0], 12U);
        EXPECT_LE(haloPx[1], 12U);
        EXPECT_LE(haloPx[2], 12U);
        EXPECT_EQ(farTopLeft[3], 0U);
        EXPECT_GT(fgInside[0], 230U);
    }

    // 9. Procedural overlays are bit-deterministic at identical `t` and animate across `t0 != t1`
    const std::array<std::string, 7> kAnimatedOverlays = {
        "digital_glitch",
        "vhs_tape",
        "film_grain_scratches",
        "snow_dust_bokeh",
        "sparks",
        "lightning_bolt",
        "ember_glow",
    };
    const auto structured = makeStructuredTestPatternRgba(kW, kH);
    for (const std::string& fxId : kAnimatedOverlays) {
        const auto runA = renderWithSingleFx(structured, fxId, 1.0f, 0.30f, 0.60f, 0.60f);
        const auto runB = renderWithSingleFx(structured, fxId, 1.0f, 0.30f, 0.60f, 0.60f);
        const auto runLater = renderWithSingleFx(structured, fxId, 1.0f, 0.72f, 0.60f, 0.60f);
        ASSERT_TRUE(runA.hasValue() && runB.hasValue() && runLater.hasValue()) << fxId;

        EXPECT_EQ(computeMaxChannelDiff(runA.value(), runB.value()), 0)
            << "Non-deterministic output at identical timestamp for: " << fxId;
        EXPECT_GT(computeMeanAbsRgbDiff(runA.value(), runLater.value()), 0.4)
            << "Expected temporal animation across t0 != t1 for: " << fxId;
    }

    // 10. Newly added 6 effects (`fire_flames`, `smoke_mist`, `analog_vhs_glitch`,
    //     `rgb_barrel_distortion`, `anamorphic_flare`, `dreamy_halation`):
    //     deterministic at identical `t`, time-animated across `t0 != t1`, and physically accurate!
    const std::array<std::string, 6> kNewSixFx = {
        "fire_flames",
        "smoke_mist",
        "analog_vhs_glitch",
        "rgb_barrel_distortion",
        "anamorphic_flare",
        "dreamy_halation",
    };
    for (const std::string& fxId : kNewSixFx) {
        const auto r0A = renderWithSingleFx(structured, fxId, 1.0f, 0.22f, 0.65f, 0.65f);
        const auto r0B = renderWithSingleFx(structured, fxId, 1.0f, 0.22f, 0.65f, 0.65f);
        const auto r1 = renderWithSingleFx(structured, fxId, 1.0f, 0.78f, 0.65f, 0.65f);
        ASSERT_TRUE(r0A.hasValue() && r0B.hasValue() && r1.hasValue()) << fxId;
        EXPECT_EQ(computeMaxChannelDiff(r0A.value(), r0B.value()), 0)
            << "Non-deterministic output for new FX: " << fxId;
        EXPECT_GT(computeMeanAbsRgbDiff(r0A.value(), r1.value()), 0.25)
            << "Expected temporal animation across t0 != t1 for new FX: " << fxId;
    }

    // Specific optical checks on the new effects:
    // - `fire_flames`: adds warm flame glow near the bottom of a black frame (`R > B + 50`)
    {
        const auto fireOnBlack = renderWithSingleFx(whiteBarImg, "fire_flames", 1.0f, 0.35f, 0.80f, 0.85f);
        ASSERT_TRUE(fireOnBlack.hasValue());
        double bottomR = 0.0;
        double bottomB = 0.0;
        for (std::uint32_t x = 10; x < 60; ++x) {
            const auto px = fireOnBlack->pixelAt(x, kH - 6U);
            bottomR += px[0];
            bottomB += px[2];
        }
        EXPECT_GT((bottomR - bottomB) / 50.0, 45.0);
    }

    // - `smoke_mist`: cool mist (`paramB = 0`) has `B > R`, warm mist (`paramB = 1`) has `R > B`
    {
        const auto coolSmoke = renderWithSingleFx(whiteBarImg, "smoke_mist", 1.0f, 0.40f, 0.85f, 0.0f);
        const auto warmSmoke = renderWithSingleFx(whiteBarImg, "smoke_mist", 1.0f, 0.40f, 0.85f, 1.0f);
        ASSERT_TRUE(coolSmoke.hasValue() && warmSmoke.hasValue());
        const auto cp = coolSmoke->pixelAt(24, kH - 16U);
        const auto wp = warmSmoke->pixelAt(24, kH - 16U);
        EXPECT_GT(cp[2], cp[0]);
        EXPECT_GT(wp[0], wp[2]);
    }

    // - `anamorphic_flare` (`paramB = 0`, cyan): spreads horizontal cyan streak outside `[70..90)` white bar
    // - `dreamy_halation`: spreads warm red-orange film bleed outside `[70..90)` white bar
    {
        const auto anaRes = renderWithSingleFx(whiteBarImg, "anamorphic_flare", 1.0f, 0.0f, 0.85f, 0.0f);
        const auto halRes = renderWithSingleFx(whiteBarImg, "dreamy_halation", 1.0f, 0.0f, 0.80f, 0.85f);
        ASSERT_TRUE(anaRes.hasValue() && halRes.hasValue());
        const auto anaLeft = anaRes->pixelAt(58, kH / 2U);
        const auto halLeft = halRes->pixelAt(64, kH / 2U);
        EXPECT_GT(anaLeft[2], anaLeft[0] + 15U);
        EXPECT_GT(halLeft[0], halLeft[2] + 20U);
    }
}

TEST(VideoFxRenderTest, MaskedVideoFxAndAdjustmentLayerIsolateEffectsCleanly) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    constexpr std::uint32_t kW = 160;
    constexpr std::uint32_t kH = 96;

    // Build high-contrast vertical 4px stripes across the entire canvas
    core::Project proj;
    core::MediaAsset stripeAsset;
    stripeAsset.id = core::AssetId{"asset_stripes"};
    stripeAsset.filePath = "virtual_stripes.mp4";
    stripeAsset.kind = core::MediaKind::Video;
    stripeAsset.duration = core::RationalTime{30, core::kRate30};
    core::VideoStreamInfo vsi;
    vsi.width = kW;
    vsi.height = kH;
    vsi.nominalFps = core::kRate30;
    vsi.pixelFormat = "nv12";
    stripeAsset.video = vsi;
    proj.assets.emplace(stripeAsset.id, stripeAsset);

    auto stripeNv12 = std::make_shared<media::VideoFrame>();
    stripeNv12->width = kW;
    stripeNv12->height = kH;
    stripeNv12->format = media::VideoPixelFormat::NV12;
    stripeNv12->strideY = kW;
    stripeNv12->strideUV = kW;
    stripeNv12->pts = core::RationalTime{0, core::kRate30};
    stripeNv12->duration = core::RationalTime{1, core::kRate30};
    stripeNv12->colorSpace = core::ColorSpace{
        core::ColorPrimaries::BT709,
        core::TransferCharacteristics::BT709,
        core::MatrixCoefficients::BT709,
        core::ColorRange::Full,
    };
    stripeNv12->planeY.resize(static_cast<std::size_t>(kW) * kH);
    stripeNv12->planeUV.assign(static_cast<std::size_t>(kW) * (kH / 2U), 128U);
    for (std::uint32_t y = 0; y < kH; ++y) {
        for (std::uint32_t x = 0; x < kW; ++x) {
            stripeNv12->planeY[static_cast<std::size_t>(y) * kW + x] =
                (((x / 4U) % 2U) == 0U) ? 240U : 20U;
        }
    }

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_masked_vfx"};
    seq.width = kW;
    seq.height = kH;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip baseClip;
    baseClip.id = core::ClipId{"c1"};
    baseClip.source = core::MediaClipSource{stripeAsset.id};
    baseClip.timelineStart = core::RationalTime{0, core::kRate30};
    baseClip.duration = core::RationalTime{30, core::kRate30};

    // Attach `gaussian_blur` (`intensity = 1.0`, high radius) masked to a centered ellipse!
    const auto blurId = core::VideoFxCatalog::addClipVideoFx(baseClip, "gaussian_blur");
    ASSERT_TRUE(blurId.has_value());
    core::VideoFxInstanceSettings blurSet = core::VideoFxCatalog::listClipVideoFx(baseClip)[0];
    blurSet.intensity = 1.0f;
    blurSet.paramA = 0.60f;
    blurSet.paramB = 0.60f;
    ASSERT_TRUE(core::VideoFxCatalog::updateClipVideoFx(baseClip, blurSet));
    baseClip.effects[0].masks.push_back(core::makeDefaultEllipseMask(
        core::MaskId{"m_ell"}, "Ellipse", core::RectF{0.30f, 0.25f, 0.40f, 0.50f}));
    v1.clips.push_back(baseClip);
    seq.tracks.push_back(v1);

    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    auto frameLookup = [&](const core::MediaAsset&, const core::RationalTime&, bool) {
        return stripeNv12;
    };

    const auto snapMasked = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snapMasked.hasValue());
    const auto descMasked = RenderGraphCompiler::compileForTargetSizeWithHints(
        *snapMasked.value(), core::RationalTime{0, core::kRate30}, kW, kH, frameLookup);
    const auto maskedRes = comp.renderToRgba8(descMasked);
    ASSERT_TRUE(maskedRes.hasValue()) << maskedRes.error().message;

    // Compare center stripe contrast (`x = 78 vs 82, y = 48`, inside ellipse) vs top-left corner (`x = 6 vs 10, y = 8`, outside ellipse)!
    const int centerStripeDelta =
        std::abs(static_cast<int>(maskedRes->pixelAt(78, 48)[0]) -
                 static_cast<int>(maskedRes->pixelAt(82, 48)[0]));
    const int cornerStripeDelta =
        std::abs(static_cast<int>(maskedRes->pixelAt(6, 8)[0]) -
                 static_cast<int>(maskedRes->pixelAt(10, 8)[0]));
    EXPECT_GT(cornerStripeDelta, 190) << "Outside ellipse mask must stay razor-sharp";
    EXPECT_LT(centerStripeDelta, 75) << "Inside ellipse mask must be strongly Gaussian-blurred";

    // Now add an Adjustment Layer on `V2` with `light_leak` + `rgb_split` and verify it affects `V1`!
    proj.sequences.at(seq.id).tracks[0].clips[0].effects.clear();
    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::Clip adj;
    adj.id = core::ClipId{"c_adj"};
    adj.source = core::AdjustmentLayerSource{};
    adj.timelineStart = core::RationalTime{0, core::kRate30};
    adj.duration = core::RationalTime{30, core::kRate30};
    ASSERT_TRUE(core::VideoFxCatalog::addClipVideoFx(adj, "rgb_split").has_value());
    ASSERT_TRUE(core::VideoFxCatalog::addClipVideoFx(adj, "light_leak").has_value());
    v2.clips.push_back(adj);
    proj.sequences.at(seq.id).tracks.push_back(v2);

    const auto snapAdj = core::SequenceSnapshot::create(proj, seq.id, 2);
    ASSERT_TRUE(snapAdj.hasValue());
    const auto descAdj = RenderGraphCompiler::compileForTargetSizeWithHints(
        *snapAdj.value(), core::RationalTime{6, core::kRate30}, kW, kH, frameLookup);
    const auto adjRes = comp.renderToRgba8(descAdj);
    ASSERT_TRUE(adjRes.hasValue()) << adjRes.error().message;

    // Neutral gray stripes now exhibit RGB chroma separation (`R != B`) from the Adjustment Layer!
    bool foundChromaSeparation = false;
    for (std::uint32_t x = 20; x < 140; ++x) {
        const auto px = adjRes->pixelAt(x, 48);
        if (std::abs(static_cast<int>(px[0]) - static_cast<int>(px[2])) > 40) {
            foundChromaSeparation = true;
            break;
        }
    }
    EXPECT_TRUE(foundChromaSeparation);
}

} // namespace
} // namespace cutpro::render
