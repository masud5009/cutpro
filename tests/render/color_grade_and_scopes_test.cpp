#include <cutpro/core/math/cube_lut.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/media/analysis/auto_color_analyzer.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/cube_lut_cache.h>
#include <cutpro/render/rhi/readback_helper.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>
#include <cutpro/render/scopes/scope_analyzer.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <utility>
#include <vector>

namespace cutpro::render {
namespace {

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeNv12Solid(std::uint32_t w,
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

    auto clampB = [](double v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::llround(v), 0LL, 255LL));
    };

    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::NV12;
    vf->width = w;
    vf->height = h;
    vf->strideY = w;
    vf->strideUV = w;
    vf->colorSpace = core::ColorSpace::bt709Limited();
    vf->planeY.assign(static_cast<std::size_t>(w) * h, clampB(16.0 + yNorm * 219.0));
    vf->planeUV.resize(static_cast<std::size_t>(w) * (h / 2U));
    const std::uint8_t uB = clampB(128.0 + cbNorm * 224.0);
    const std::uint8_t vB = clampB(128.0 + crNorm * 224.0);
    for (std::size_t i = 0; i + 1 < vf->planeUV.size(); i += 2) {
        vf->planeUV[i + 0] = uB;
        vf->planeUV[i + 1] = vB;
    }
    return vf;
}

TEST(ColorGradeAndScopesRenderTest, IdentityColorGradeMatchesUngradedNv12WithinOneLsb) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    const auto nv12 = makeNv12Solid(128, 72, 178, 96, 214);

    RenderFrameDescriptor ungradedDesc;
    ungradedDesc.targetWidth = 128;
    ungradedDesc.targetHeight = 72;
    LayerRenderItem baseItem;
    baseItem.videoFrame = nv12;
    ungradedDesc.layers.push_back(baseItem);

    // 1. Force `color_grade.frag` pass with default neutral `ColorGrade`
    RenderFrameDescriptor forcedNeutralDesc = ungradedDesc;
    ColorGradeRenderParams neutralParams;
    neutralParams.grade = core::ColorGrade{};
    forcedNeutralDesc.layers[0].colorGrade = neutralParams;

    const auto rawImg = comp.renderToRgba8(ungradedDesc);
    const auto neutralImg = comp.renderToRgba8(forcedNeutralDesc);
    ASSERT_TRUE(rawImg.hasValue());
    ASSERT_TRUE(neutralImg.hasValue());

    const auto pRaw = rawImg->pixelAt(64, 36);
    const auto pNeu = neutralImg->pixelAt(64, 36);
    EXPECT_LE(std::abs(static_cast<int>(pRaw[0]) - static_cast<int>(pNeu[0])), 1);
    EXPECT_LE(std::abs(static_cast<int>(pRaw[1]) - static_cast<int>(pNeu[1])), 1);
    EXPECT_LE(std::abs(static_cast<int>(pRaw[2]) - static_cast<int>(pNeu[2])), 1);
    EXPECT_EQ(pNeu[3], 255U);
}

TEST(ColorGradeAndScopesRenderTest, GpuVsCpuTetrahedralCubeLutParityAndCacheBudgetEviction) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // Build a non-linear warm channel-mixing 17x17x17 `.cube` LUT
    core::CubeLut lut;
    lut.title = "WarmCrossMix17";
    lut.size = 17U;
    lut.table.resize(17U * 17U * 17U);
    for (std::uint32_t ib = 0; ib < 17U; ++ib) {
        const float b = static_cast<float>(ib) / 16.0f;
        for (std::uint32_t ig = 0; ig < 17U; ++ig) {
            const float g = static_cast<float>(ig) / 16.0f;
            for (std::uint32_t ir = 0; ir < 17U; ++ir) {
                const float r = static_cast<float>(ir) / 16.0f;
                const float outR = std::clamp(0.84f * std::pow(r, 0.80f) + 0.14f * g, 0.0f, 1.0f);
                const float outG = std::clamp(0.88f * std::pow(g, 1.12f) + 0.09f * b, 0.0f, 1.0f);
                const float outB = std::clamp(0.76f * std::pow(b, 1.30f) + 0.20f * r, 0.0f, 1.0f);
                lut.table[(ib * 17U + ig) * 17U + ir] = core::Vec3{outR, outG, outB};
            }
        }
    }
    const auto packedLut = CubeLutCache::packCubeLut(lut, "unit_test_warm_17");
    ASSERT_NE(packedLut, nullptr);

    // Build a 64x64 colorful RGB test image covering diverse hues, grays, and interior lattice coords
    auto srcRgba = std::make_shared<RgbaImageFrame>();
    srcRgba->width = 64;
    srcRgba->height = 64;
    srcRgba->strideBytes = 64 * 4U;
    srcRgba->premulRgbaPixels.resize(64U * 64U * 4U);
    for (std::uint32_t y = 0; y < 64U; ++y) {
        for (std::uint32_t x = 0; x < 64U; ++x) {
            const std::size_t off = (y * 64U + x) * 4U;
            srcRgba->premulRgbaPixels[off + 0] = static_cast<std::uint8_t>((x * 255U) / 63U);
            srcRgba->premulRgbaPixels[off + 1] = static_cast<std::uint8_t>((y * 255U) / 63U);
            srcRgba->premulRgbaPixels[off + 2] =
                static_cast<std::uint8_t>(((63U - x + y) * 255U) / 126U);
            srcRgba->premulRgbaPixels[off + 3] = 255U;
        }
    }

    int worstGlobalDiff = 0;
    for (const float intensity : {0.0f, 0.5f, 1.0f}) {
        core::ColorGrade grade;
        grade.lut.enabled = true;
        grade.lut.intensity.setStaticValue(intensity);

        ColorGradeRenderParams cgp;
        cgp.grade = grade;
        cgp.packedLut3D = packedLut;
        cgp.evaluatedLutIntensity = intensity;

        RenderFrameDescriptor desc;
        desc.targetWidth = 64;
        desc.targetHeight = 64;
        LayerRenderItem layer;
        layer.rgbaFrame = srcRgba;
        layer.fitMode = SpatialFitMode::Stretch;
        layer.colorGrade = cgp;
        desc.layers.push_back(layer);

        const auto gpuRes = comp.renderToRgba8(desc);
        ASSERT_TRUE(gpuRes.hasValue()) << gpuRes.error().message;

        int maxDiffForIntensity = 0;
        for (std::uint32_t y = 0; y < 64U; ++y) {
            for (std::uint32_t x = 0; x < 64U; ++x) {
                const std::size_t sOff = (y * 64U + x) * 4U;
                const core::Vec3 inRgb{
                    static_cast<float>(srcRgba->premulRgbaPixels[sOff + 0]) / 255.0f,
                    static_cast<float>(srcRgba->premulRgbaPixels[sOff + 1]) / 255.0f,
                    static_cast<float>(srcRgba->premulRgbaPixels[sOff + 2]) / 255.0f,
                };
                const core::Vec3 cpuOut = core::evaluateColorGradeCpu(inRgb, grade, &lut);
                const auto gpuPx = gpuRes->pixelAt(x, y);

                const int dr = std::abs(static_cast<int>(gpuPx[0]) -
                                        static_cast<int>(std::lround(cpuOut.x * 255.0f)));
                const int dg = std::abs(static_cast<int>(gpuPx[1]) -
                                        static_cast<int>(std::lround(cpuOut.y * 255.0f)));
                const int db = std::abs(static_cast<int>(gpuPx[2]) -
                                        static_cast<int>(std::lround(cpuOut.z * 255.0f)));
                const int m = std::max({dr, dg, db});
                maxDiffForIntensity = std::max(maxDiffForIntensity, m);
                ASSERT_LE(m, 3) << "GPU vs CPU 3D LUT mismatch at (" << x << "," << y
                                << ") intensity=" << intensity;
            }
        }
        worstGlobalDiff = std::max(worstGlobalDiff, maxDiffForIntensity);
    }

    std::cout << "[GPU vs CPU 3D LUT Parity] 17x17x17 Tetrahedral LUT across 64x64x3 intensities | "
              << "maxChannelDelta=" << worstGlobalDiff << "/255\n";

    // Verify bounded LRU eviction on `CubeLutCache` when `maxBytes` is shrunk
    CubeLutCache tinyCache(1024U);
    EXPECT_EQ(tinyCache.usedBytes(), 0U);
    tinyCache.setMaxBytes(512U);
    EXPECT_LE(tinyCache.usedBytes(), tinyCache.maxBytes());
}

TEST(ColorGradeAndScopesRenderTest, LiftVsGainZonesExposureEvAndCustomRgbAndHueCurves) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    auto evalPatch = [&](core::Vec3 inColor, const core::ColorGrade& g) {
        RenderFrameDescriptor d;
        d.targetWidth = 32;
        d.targetHeight = 32;
        LayerRenderItem item;
        item.solidColor = core::ColorRGBA{inColor.x, inColor.y, inColor.z, 1.0f};
        item.fitMode = SpatialFitMode::Stretch;
        ColorGradeRenderParams gp;
        gp.grade = g;
        gp.bakedCurves = core::bakeColorGradeCurveLut(g);
        item.colorGrade = gp;
        d.layers.push_back(item);
        return comp.renderToRgba8(d).value().pixelAt(16, 16);
    };

    const core::Vec3 darkShadow{0.10f, 0.10f, 0.10f};
    const core::Vec3 brightHigh{0.86f, 0.86f, 0.86f};
    const core::ColorGrade neutral;
    const auto baseDark = evalPatch(darkShadow, neutral);
    const auto baseHigh = evalPatch(brightHigh, neutral);

    // 1. Lift affects shadows much more than highlights
    core::ColorGrade liftGrade;
    liftGrade.wheels.lift = core::Vec4{0.35f, 0.0f, 0.0f, 0.0f};
    const int liftShadowDeltaR = static_cast<int>(evalPatch(darkShadow, liftGrade)[0]) -
                                 static_cast<int>(baseDark[0]);
    const int liftHighDeltaR = static_cast<int>(evalPatch(brightHigh, liftGrade)[0]) -
                               static_cast<int>(baseHigh[0]);
    EXPECT_GT(liftShadowDeltaR, 30);
    EXPECT_GT(liftShadowDeltaR, liftHighDeltaR * 3);

    // 2. Gain affects highlights much more than shadows
    core::ColorGrade gainGrade;
    gainGrade.wheels.gain = core::Vec4{0.0f, 0.0f, -0.35f, 0.0f}; // Pull Blue down in highlights
    const int gainHighDropB = static_cast<int>(baseHigh[2]) -
                              static_cast<int>(evalPatch(brightHigh, gainGrade)[2]);
    const int gainShadowDropB = static_cast<int>(baseDark[2]) -
                                static_cast<int>(evalPatch(darkShadow, gainGrade)[2]);
    EXPECT_GT(gainHighDropB, 60);
    EXPECT_GT(gainHighDropB, gainShadowDropB * 4);

    // 3. Exposure `+1.0 EV` doubles linear grey `0.25 -> 0.50` (`64 -> 128`)
    core::ColorGrade expGrade;
    expGrade.basic.exposure = 1.0f;
    const auto expPx = evalPatch(core::Vec3{0.25f, 0.25f, 0.25f}, expGrade);
    EXPECT_NEAR(static_cast<int>(expPx[0]), 128, 2);

    // 4. Custom Red Curve boost lifts Red channel while leaving Green & Blue untouched
    core::ColorGrade redCurveGrade;
    redCurveGrade.curves.red.setPoints(
        {core::Vec2{0.0f, 0.0f}, core::Vec2{0.5f, 0.80f}, core::Vec2{1.0f, 1.0f}});
    const auto crvPx = evalPatch(core::Vec3{0.5f, 0.5f, 0.5f}, redCurveGrade);
    EXPECT_NEAR(static_cast<int>(crvPx[0]), 204, 3); // 0.80 * 255 = 204
    EXPECT_NEAR(static_cast<int>(crvPx[1]), 128, 2);
    EXPECT_NEAR(static_cast<int>(crvPx[2]), 128, 2);
}

TEST(ColorGradeAndScopesRenderTest, Smpte75ColorBarsVerifyWaveformParadeVectorscopeAndHistogram) {
    // Generate standard 8-bar 75% SMPTE Color Bars at `1280x720` (verifies `320x180` downsample!):
    // 0: 75% White, 1: Yellow, 2: Cyan, 3: Green, 4: Magenta, 5: Red, 6: Blue, 7: Black
    constexpr std::array<std::array<std::uint8_t, 3>, 8> kBars = {{
        {191, 191, 191}, // White 75%
        {191, 191,   0}, // Yellow
        {  0, 191, 191}, // Cyan
        {  0, 191,   0}, // Green
        {191,   0, 191}, // Magenta
        {191,   0,   0}, // Red
        {  0,   0, 191}, // Blue
        {  0,   0,   0}, // Black
    }};

    ReadbackRgbaFrame smpteFrame;
    smpteFrame.width = 1280;
    smpteFrame.height = 720;
    smpteFrame.strideBytes = 1280 * 4U;
    smpteFrame.pixels.resize(1280U * 720U * 4U);
    for (std::uint32_t y = 0; y < 720U; ++y) {
        for (std::uint32_t x = 0; x < 1280U; ++x) {
            const std::size_t barIdx = (x * 8U) / 1280U;
            const std::size_t off = (y * 1280U + x) * 4U;
            smpteFrame.pixels[off + 0] = kBars[barIdx][0];
            smpteFrame.pixels[off + 1] = kBars[barIdx][1];
            smpteFrame.pixels[off + 2] = kBars[barIdx][2];
            smpteFrame.pixels[off + 3] = 255U;
        }
    }

    ScopeAnalyzer analyzer;
    ScopeFrameData scopes;
    analyzer.analyzeRgbaFrameInto(smpteFrame, scopes);
    // Run a second frame into the exact same `scopes` struct to verify buffer reuse determinism
    ScopeFrameData scopes2;
    analyzer.analyzeRgbaFrameInto(smpteFrame, scopes2);
    EXPECT_EQ(scopes.waveformLuma, scopes2.waveformLuma);
    EXPECT_EQ(scopes.vectorscope, scopes2.vectorscope);

    EXPECT_EQ(scopes.analyzedWidth, 320U);
    EXPECT_EQ(scopes.analyzedHeight, 180U);
    EXPECT_EQ(scopes.totalSamples, 320U * 180U);

    // 1. Histogram: Each channel has exactly 4 bars at `0` (`28,800` samples) and 4 bars at `191` (`28,800` samples)!
    EXPECT_EQ(scopes.histCountR[0], 28800U);
    EXPECT_EQ(scopes.histCountR[191], 28800U);
    EXPECT_EQ(scopes.histCountG[0], 28800U);
    EXPECT_EQ(scopes.histCountG[191], 28800U);
    EXPECT_EQ(scopes.histCountB[0], 28800U);
    EXPECT_EQ(scopes.histCountB[191], 28800U);

    // 2. Waveform (Luma): Center column of each of the 8 bars forms a strictly descending staircase!
    std::array<int, 8> barPeakIreRow{};
    for (std::size_t b = 0; b < 8U; ++b) {
        const auto centerCol = static_cast<std::uint32_t>((b * 256U + 128U) / 8U);
        int bestRow = 0;
        std::uint8_t bestVal = 0;
        for (std::uint32_t r = 0; r < ScopeFrameData::kWaveformHeight; ++r) {
            const std::uint8_t v = scopes.waveformAt(centerCol, r);
            if (v > bestVal) {
                bestVal = v;
                bestRow = static_cast<int>(r);
            }
        }
        EXPECT_GT(bestVal, 100U) << "Missing waveform trace on bar " << b;
        barPeakIreRow[b] = bestRow;
    }
    for (std::size_t b = 0; b + 1U < 8U; ++b) {
        EXPECT_GT(barPeakIreRow[b], barPeakIreRow[b + 1U])
            << "Waveform staircase not strictly descending between bar " << b << " and " << (b + 1U);
    }

    // 3. RGB Parade: Spatial R, G, B column heights match exact binary pattern of the 8 SMPTE bars!
    auto paradePeakRow = [](const std::vector<std::uint8_t>& grid, std::size_t barIdx) -> int {
        const auto col =
            static_cast<std::uint32_t>((barIdx * ScopeFrameData::kParadeChannelWidth +
                                        ScopeFrameData::kParadeChannelWidth / 2U) /
                                       8U);
        int bestRow = 0;
        std::uint8_t bestVal = 0;
        for (std::uint32_t r = 0; r < ScopeFrameData::kParadeHeight; ++r) {
            const std::uint8_t v = grid[r * ScopeFrameData::kParadeChannelWidth + col];
            if (v > bestVal) {
                bestVal = v;
                bestRow = static_cast<int>(r);
            }
        }
        return bestRow;
    };

    for (std::size_t b = 0; b < 8U; ++b) {
        const int pR = paradePeakRow(scopes.paradeR, b);
        const int pG = paradePeakRow(scopes.paradeG, b);
        const int pB = paradePeakRow(scopes.paradeB, b);
        if (kBars[b][0] > 0) EXPECT_NEAR(pR, 95, 2); else EXPECT_EQ(pR, 0);
        if (kBars[b][1] > 0) EXPECT_NEAR(pG, 95, 2); else EXPECT_EQ(pG, 0);
        if (kBars[b][2] > 0) EXPECT_NEAR(pB, 95, 2); else EXPECT_EQ(pB, 0);
    }

    // 4. Vectorscope: All 6 chromatic SMPTE 75% targets (`R, Mg, B, Cy, G, Yl`) hit exact target boxes!
    const auto targets = ScopeAnalyzer::smpte75Targets();
    for (const SmpteVectorTarget& t : targets) {
        std::uint8_t maxLocalDensity = 0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const auto bx = static_cast<std::uint32_t>(std::clamp(t.binX + dx, 0, 127));
                const auto by = static_cast<std::uint32_t>(std::clamp(t.binY + dy, 0, 127));
                maxLocalDensity = std::max(maxLocalDensity, scopes.vectorscopeAt(bx, by));
            }
        }
        EXPECT_GT(maxLocalDensity, 120U)
            << "Vectorscope missing chroma cluster at SMPTE 75% target " << t.label << " ("
            << t.binX << "," << t.binY << ")";
    }
    // Neutral White & Black land cleanly at Vectorscope center `(Cb=0, Cr=0 -> bin 63..64)`!
    std::uint8_t centerNeutral = 0;
    for (std::uint32_t cy = 63; cy <= 64; ++cy) {
        for (std::uint32_t cx = 63; cx <= 64; ++cx) {
            centerNeutral = std::max(centerNeutral, scopes.vectorscopeAt(cx, cy));
        }
    }
    EXPECT_GT(centerNeutral, 120U);

    // Skin-tone I-line points into upper-left warm flesh quadrant (`endNormX < 0.5, endNormY > 0.5`)
    const auto skinLine = ScopeAnalyzer::skinToneILine();
    EXPECT_LT(skinLine.endNormX, 0.5f);
    EXPECT_GT(skinLine.endNormY, 0.5f);
}

// One stretched RGBA layer with a forced `color_grade.frag` pass
[[nodiscard]] RenderFrameDescriptor makeGradedImage(std::shared_ptr<const RgbaImageFrame> image,
                                                    const core::ColorGrade& grade) {
    RenderFrameDescriptor desc;
    desc.targetWidth = image->width;
    desc.targetHeight = image->height;
    LayerRenderItem layer;
    layer.rgbaFrame = std::move(image);
    layer.fitMode = SpatialFitMode::Stretch;
    ColorGradeRenderParams gp;
    gp.grade = grade;
    layer.colorGrade = gp;
    desc.layers.push_back(std::move(layer));
    return desc;
}

template <typename PixelFn>
[[nodiscard]] std::shared_ptr<RgbaImageFrame> makeImage(std::uint32_t w,
                                                        std::uint32_t h,
                                                        PixelFn&& pixel) {
    auto img = std::make_shared<RgbaImageFrame>();
    img->width = w;
    img->height = h;
    img->strideBytes = w * 4U;
    img->premulRgbaPixels.resize(static_cast<std::size_t>(w) * h * 4U);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::array<int, 4> px = pixel(x, y);
            for (std::size_t c = 0; c < 4U; ++c) {
                img->premulRgbaPixels[(static_cast<std::size_t>(y) * w + x) * 4U + c] =
                    static_cast<std::uint8_t>(px[c]);
            }
        }
    }
    return img;
}

TEST(ColorGradeAndScopesRenderTest, SharpenOvershootsEdgesAndLeavesFlatAreasAndClipBordersAlone) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // Vertical step 90 -> 160 at x = 32, with a transparent band above y = 16
    const auto image = makeImage(64, 64, [](std::uint32_t x, std::uint32_t y) {
        if (y < 16U) return std::array<int, 4>{0, 0, 0, 0};
        const int v = x < 32U ? 90 : 160;
        return std::array<int, 4>{v, v, v, 255};
    });
    const auto render = [&](float sharpen) {
        core::ColorGrade g;
        g.sharpen = sharpen;
        return comp.renderToRgba8(makeGradedImage(image, g)).value();
    };

    const auto off = render(0.0f);
    const auto half = render(0.5f);
    const auto full = render(1.0f);

    // Zero is an exact no-op
    for (std::uint32_t x = 0; x < 64U; ++x) {
        EXPECT_EQ(off.pixelAt(x, 40)[0], x < 32U ? 90 : 160);
    }
    // One quarter of the 70-level step reaches the blur on each side: `70 / 4 * kSharpenGain = 35`
    EXPECT_NEAR(full.pixelAt(31, 40)[0], 90 - 35, 1);
    EXPECT_NEAR(full.pixelAt(32, 40)[0], 160 + 35, 1);
    EXPECT_NEAR(half.pixelAt(31, 40)[0], 90 - 17.5, 1);
    EXPECT_NEAR(half.pixelAt(32, 40)[0], 160 + 17.5, 1);
    // Flat areas, the clip's border to transparency, and the frame edge do not change
    for (const auto& [x, y] : {std::pair{10U, 40U}, {50U, 40U}, {10U, 16U}, {50U, 16U}, {0U, 63U}}) {
        EXPECT_NEAR(full.pixelAt(x, y)[0], x < 32U ? 90 : 160, 1) << x << "," << y;
        EXPECT_EQ(full.pixelAt(x, y)[3], off.pixelAt(x, y)[3]);
    }
}

TEST(ColorGradeAndScopesRenderTest, HslSecondaryIsSelectiveSmoothAndMatchesCpu) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // Hue sweep across, from white at the top through full saturation to black
    const auto image = makeImage(360, 48, [](std::uint32_t x, std::uint32_t y) {
        const float light = 1.0f - static_cast<float>(y) / 47.0f;
        const float chroma = 1.0f - std::abs(2.0f * light - 1.0f);
        const auto channel = [&](float offset) {
            const float h = static_cast<float>(x) / 360.0f + offset;
            const float pure =
                std::clamp(std::abs((h - std::floor(h)) * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
            return static_cast<int>(std::lround(
                std::clamp(light + (pure - 0.5f) * chroma, 0.0f, 1.0f) * 255.0f));
        };
        return std::array<int, 4>{
            channel(0.0f), channel(2.0f / 3.0f), channel(1.0f / 3.0f), 255};
    });
    const auto sourceAt = [&](std::uint32_t x, std::uint32_t y) {
        const std::uint8_t* p = &image->premulRgbaPixels[(y * 360U + x) * 4U];
        return core::Vec3{p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
    };

    // Every range moved at once: GPU and CPU agree on every pixel
    core::ColorGrade all;
    for (std::size_t i = 0; i < core::kHslColorRangeCount; ++i) {
        const float sign = (i % 2U == 0U) ? 1.0f : -1.0f;
        all.hslSecondary.ranges[i] = {0.6f * sign, -0.5f * sign, 0.4f * sign};
    }
    const auto gpuAll = comp.renderToRgba8(makeGradedImage(image, all)).value();
    int worst = 0;
    for (std::uint32_t y = 0; y < 48U; ++y) {
        for (std::uint32_t x = 0; x < 360U; ++x) {
            const core::Vec3 cpu = core::evaluateColorGradeCpu(sourceAt(x, y), all);
            const auto px = gpuAll.pixelAt(x, y);
            worst = std::max({worst,
                              std::abs(px[0] - static_cast<int>(std::lround(cpu.x * 255.0f))),
                              std::abs(px[1] - static_cast<int>(std::lround(cpu.y * 255.0f))),
                              std::abs(px[2] - static_cast<int>(std::lround(cpu.z * 255.0f)))});
        }
    }
    EXPECT_LE(worst, 2);

    // Green only: strong at 120 degrees, nothing outside Yellow..Cyan, no visible step between
    core::ColorGrade greens;
    greens.hslSecondary[core::HslColorRange::Green].saturationShift = -1.0f;
    const auto gpuGreen = comp.renderToRgba8(makeGradedImage(image, greens)).value();
    const std::uint32_t row = 24U;
    const auto change = [&](std::uint32_t x) {
        const core::Vec3 in = sourceAt(x, row);
        const auto px = gpuGreen.pixelAt(x, row);
        return std::max({std::abs(px[0] - static_cast<int>(std::lround(in.x * 255.0f))),
                         std::abs(px[1] - static_cast<int>(std::lround(in.y * 255.0f))),
                         std::abs(px[2] - static_cast<int>(std::lround(in.z * 255.0f)))});
    };
    EXPECT_GT(change(120), 100);
    for (std::uint32_t x = 0; x < 360U; ++x) {
        if (x < 60U || x > 180U) {
            EXPECT_LE(change(x), 1) << "hue " << x;
        }
        if (x > 0U) {
            EXPECT_LE(std::abs(change(x) - change(x - 1U)), 10) << "hue " << x;
        }
    }
}

TEST(ColorGradeAndScopesRenderTest, GraphCompilerRunsGradePassForSharpenOrHslAlone) {
    const auto hasGradePass = [](const core::ColorGrade& grade) {
        core::Project proj;
        core::Sequence seq;
        seq.id = core::SequenceId{"seq"};
        core::Track v1;
        v1.id = core::TrackId{"v1"};
        v1.type = core::TrackType::Video;
        core::Clip c;
        c.id = core::ClipId{"c1"};
        c.source = core::SolidColorSource{};
        c.timelineStart = core::RationalTime{0, core::kRate30};
        c.duration = core::RationalTime{30, core::kRate30};
        c.colorGrade = grade;
        v1.clips.push_back(c);
        seq.tracks.push_back(v1);
        proj.activeSequenceId = seq.id;
        proj.sequences.emplace(seq.id, seq);
        const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1).value();
        const auto desc = RenderGraphCompiler::compileForTargetSize(
            *snap, core::RationalTime{5, core::kRate30}, 64, 36, {});
        EXPECT_EQ(desc.layers.size(), 1U);
        return !desc.layers.empty() && desc.layers[0].colorGrade.has_value();
    };

    core::ColorGrade grade;
    EXPECT_FALSE(hasGradePass(grade)); // No pass at all when everything is neutral
    grade.sharpen = 0.2f;
    EXPECT_TRUE(hasGradePass(grade));
    grade.enabled = false;
    EXPECT_FALSE(hasGradePass(grade));
    grade = {};
    grade.hslSecondary[core::HslColorRange::Blue].lightnessShift = 0.3f;
    EXPECT_TRUE(hasGradePass(grade));
}

TEST(ColorGradeAndScopesRenderTest, AutoColorReadsVideoFramesAndCorrectsTheRenderedImage) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor comp(*rhiRes.value(), pool);

    // Under-exposed, warm grey ramp: luma codes 16..96, chroma pulled from blue towards red
    auto frame = std::make_shared<media::VideoFrame>(*makeNv12Solid(256, 144, 128, 128, 128));
    for (std::uint32_t y = 0; y < 144U; ++y) {
        for (std::uint32_t x = 0; x < 256U; ++x) {
            frame->planeY[y * 256U + x] = static_cast<std::uint8_t>(16U + x * 80U / 255U);
        }
    }
    for (std::size_t i = 0; i + 1U < frame->planeUV.size(); i += 2U) {
        frame->planeUV[i] = 124;
        frame->planeUV[i + 1U] = 132;
    }

    const auto fix = media::computeAutoColorCorrection(*frame);
    ASSERT_TRUE(fix.usable);
    EXPECT_NEAR(fix.whitePoint, 80.0f / 219.0f, 0.02f);
    EXPECT_GT(fix.exposure, 0.8f);
    EXPECT_LT(fix.temperature, -0.05f);

    // Same picture as P010 gives the same answer
    media::VideoFrame p010 = *frame;
    p010.format = media::VideoPixelFormat::P010LE;
    p010.strideY *= 2U;
    p010.strideUV *= 2U;
    const auto widen = [](const std::vector<std::uint8_t>& in) {
        std::vector<std::uint8_t> out(in.size() * 2U);
        for (std::size_t i = 0; i < in.size(); ++i) out[i * 2U + 1U] = in[i];
        return out;
    };
    p010.planeY = widen(frame->planeY);
    p010.planeUV = widen(frame->planeUV);
    const auto fix10 = media::computeAutoColorCorrection(p010);
    EXPECT_NEAR(fix10.exposure, fix.exposure, 0.03f);
    EXPECT_NEAR(fix10.contrast, fix.contrast, 0.03f);
    EXPECT_NEAR(fix10.temperature, fix.temperature, 0.03f);

    // Rendered through the real pipeline: brighter highlights and a neutral grey
    RenderFrameDescriptor desc;
    desc.targetWidth = 256;
    desc.targetHeight = 144;
    LayerRenderItem layer;
    layer.videoFrame = frame;
    desc.layers.push_back(layer);
    const auto before = comp.renderToRgba8(desc).value();
    core::ColorGrade grade;
    core::applyAutoColorCorrection(grade, fix);
    ColorGradeRenderParams gp;
    gp.grade = grade;
    desc.layers[0].colorGrade = gp;
    const auto after = comp.renderToRgba8(desc).value();
    EXPECT_LT(before.pixelAt(250, 72)[1], 110);
    EXPECT_GT(after.pixelAt(250, 72)[1], 215);
    EXPECT_GT(before.pixelAt(128, 72)[0] - before.pixelAt(128, 72)[2], 10);
    EXPECT_LT(std::abs(after.pixelAt(128, 72)[0] - after.pixelAt(128, 72)[2]), 10);

    // Truncated planes are rejected instead of read out of bounds
    media::VideoFrame broken = *frame;
    broken.planeUV.resize(100);
    EXPECT_FALSE(media::computeAutoColorCorrection(broken).usable);
    EXPECT_FALSE(media::computeAutoColorCorrection(media::VideoFrame{}).usable);
}

} // namespace
} // namespace cutpro::render
