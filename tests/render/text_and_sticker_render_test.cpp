#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QtCore/QFile>
#include <QtGui/QImage>
#include <QtGui/QPainter>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>

namespace cutpro::render {
namespace {

struct PixelStats {
    std::size_t nonBgPixels = 0;
    int minX = 999999;
    int maxX = -1;
    int minY = 999999;
    int maxY = -1;
};

[[nodiscard]] PixelStats measureForegroundPixels(const ReadbackRgbaFrame& img,
                                                 std::uint8_t bgR,
                                                 std::uint8_t bgG,
                                                 std::uint8_t bgB,
                                                 int diffThreshold = 20) {
    PixelStats st;
    for (std::uint32_t y = 0; y < img.height; ++y) {
        const std::uint8_t* row = img.pixels.data() + static_cast<std::size_t>(y) * img.strideBytes;
        for (std::uint32_t x = 0; x < img.width; ++x) {
            const int r = row[x * 4U + 0];
            const int g = row[x * 4U + 1];
            const int b = row[x * 4U + 2];
            if (std::abs(r - bgR) > diffThreshold || std::abs(g - bgG) > diffThreshold ||
                std::abs(b - bgB) > diffThreshold) {
                ++st.nonBgPixels;
                st.minX = std::min(st.minX, static_cast<int>(x));
                st.maxX = std::max(st.maxX, static_cast<int>(x));
                st.minY = std::min(st.minY, static_cast<int>(y));
                st.maxY = std::max(st.maxY, static_cast<int>(y));
            }
        }
    }
    return st;
}

TEST(TextAndStickerRenderTest, ReportsSupportedQtImageFormatsAndLoadsBuiltInStickers) {
    const auto formats = StickerCache::supportedImageFormats();
    ASSERT_FALSE(formats.empty());

    std::cout << "[StickerCache] Supported Qt 6.8.3 image formats:";
    bool hasPng = false;
    bool hasJpeg = false;
    bool hasGif = false;
    bool hasSvg = false;
    for (const auto& f : formats) {
        std::cout << " " << f;
        if (f == "png") hasPng = true;
        if (f == "jpeg" || f == "jpg") hasJpeg = true;
        if (f == "gif") hasGif = true;
        if (f == "svg") hasSvg = true;
    }
    std::cout << std::endl;

    EXPECT_TRUE(hasPng);
    EXPECT_TRUE(hasJpeg);
    EXPECT_TRUE(hasGif);
    EXPECT_TRUE(hasSvg);

    StickerCache cache(16ULL * 1024ULL * 1024ULL);
    for (const auto& info : StickerCache::builtInStickers()) {
        core::StickerClipSource src;
        src.stickerId = info.stickerId;
        auto frame0 = cache.sampleFrame(src, core::RationalTime{0, core::kRate30});
        ASSERT_NE(frame0, nullptr) << "Failed built-in sticker: " << info.stickerId;
        EXPECT_GT(frame0->width, 16u);
        EXPECT_GT(frame0->height, 16u);
    }
}

TEST(TextAndStickerRenderTest, RichTextStrokeShadowRoundedBoxAndBanglaUnicodeCompositePixels) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    // 1. Rich styled title (Yellow fill + Red stroke + Drop Shadow + Blue Rounded Box)
    core::TextClipSource styledSrc;
    styledSrc.text = "CUTPRO STUDIO";
    styledSrc.style.fontFamily = "Segoe UI";
    styledSrc.style.fontSize = 84.0f;
    styledSrc.style.bold = true;
    styledSrc.style.fillColor = core::ColorRGBA{1.0f, 0.95f, 0.1f, 1.0f};
    styledSrc.style.strokeEnabled = true;
    styledSrc.style.strokeColor = core::ColorRGBA{0.9f, 0.1f, 0.1f, 1.0f};
    styledSrc.style.strokeWidth = 5.0f;
    styledSrc.style.shadow = core::TextShadowStyle{
        true, core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.85f}, 6.0f, 6.0f, 8.0f};
    styledSrc.style.backgroundBox = core::TextBoxStyle{
        true, core::ColorRGBA{0.08f, 0.20f, 0.65f, 0.90f}, 28.0f, 16.0f, 14.0f};

    TextRasterizer rasterizer(16ULL * 1024ULL * 1024ULL);
    auto styledFrame = rasterizer.rasterize(styledSrc, 1.0f, 640, 360);
    ASSERT_NE(styledFrame, nullptr);
    EXPECT_GT(styledFrame->width, 80u);
    EXPECT_GT(styledFrame->height, 30u);

    RenderFrameDescriptor desc;
    desc.targetWidth = 640;
    desc.targetHeight = 360;
    desc.clearColor = core::ColorRGBA{0.05f, 0.05f, 0.05f, 1.0f};
    LayerRenderItem item;
    item.rgbaFrame = styledFrame;
    item.fitMode = SpatialFitMode::NaturalOverlay;
    desc.layers.push_back(item);

    const auto rb = compositor.renderToRgba8(desc);
    ASSERT_TRUE(rb.hasValue()) << rb.error().message;
    const PixelStats styledStats = measureForegroundPixels(rb.value(), 13, 13, 13, 25);
    EXPECT_GT(styledStats.nonBgPixels, 2000u);

    // 2. Bangla / Complex-Script Unicode Shaping Test (`স্বাগতম কাটপ্রো বাংলা টেক্সট`)
    core::TextClipSource banglaSrc;
    banglaSrc.text = reinterpret_cast<const char*>(u8"স্বাগতম কাটপ্রো বাংলা টেক্সট");
    banglaSrc.style.fontFamily = "Nirmala UI";
    banglaSrc.style.fontSize = 90.0f;
    banglaSrc.style.bold = true;
    banglaSrc.style.fillColor = core::ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
    banglaSrc.style.strokeEnabled = true;
    banglaSrc.style.strokeColor = core::ColorRGBA{0.0f, 0.6f, 1.0f, 1.0f};
    banglaSrc.style.strokeWidth = 3.0f;

    auto banglaFrame = rasterizer.rasterize(banglaSrc, 1.0f, 640, 360);
    ASSERT_NE(banglaFrame, nullptr);
    desc.layers[0].rgbaFrame = banglaFrame;

    const auto banglaRb = compositor.renderToRgba8(desc);
    ASSERT_TRUE(banglaRb.hasValue()) << banglaRb.error().message;
    const PixelStats banglaStats = measureForegroundPixels(banglaRb.value(), 13, 13, 13, 30);
    EXPECT_GT(banglaStats.nonBgPixels, 800u);
    EXPECT_GT(banglaStats.maxX - banglaStats.minX, 120);
}

TEST(TextAndStickerRenderTest, TextAnimationsProduceExpectedPixelProgressionAcrossTimeline) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue());
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    core::Project proj;
    core::Sequence seq;
    seq.id = core::SequenceId{"seq_anim"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;

    core::TextClipSource twSrc;
    twSrc.text = "TYPEWRITER REVEAL CHECK";
    twSrc.style.fontSize = 72.0f;
    twSrc.style.bold = true;
    twSrc.style.strokeEnabled = false;
    twSrc.inAnimation = core::TextInOutAnimation{
        core::TextInOutAnimationType::Typewriter, core::RationalTime{30, core::kRate30}};
    twSrc.outAnimation = core::TextInOutAnimation{
        core::TextInOutAnimationType::Fade, core::RationalTime{15, core::kRate30}};

    core::Clip clip;
    clip.id = core::ClipId{"c1"};
    clip.source = twSrc;
    clip.timelineStart = core::RationalTime{0, core::kRate30};
    clip.duration = core::RationalTime{60, core::kRate30}; // 2.0s
    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    auto evalAtFrame = [&](int frame) {
        const auto d = RenderGraphCompiler::compile(
            *snap.value(),
            core::RationalTime{frame, core::kRate30},
            PreviewScale::Full,
            nullptr,
            core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f});
        return compositor.renderToRgba8(d).value();
    };

    const PixelStats earlyStats = measureForegroundPixels(evalAtFrame(4), 0, 0, 0, 20);  // ~13% chars
    const PixelStats midStats = measureForegroundPixels(evalAtFrame(15), 0, 0, 0, 20);   // 50% chars
    const PixelStats fullStats = measureForegroundPixels(evalAtFrame(35), 0, 0, 0, 20);  // 100% chars
    const PixelStats endStats = measureForegroundPixels(evalAtFrame(60), 0, 0, 0, 20);   // faded out

    EXPECT_GT(earlyStats.nonBgPixels, 20u);
    EXPECT_GT(midStats.nonBgPixels, earlyStats.nonBgPixels);
    EXPECT_GT(fullStats.nonBgPixels, midStats.nonBgPixels);
    EXPECT_EQ(endStats.nonBgPixels, 0u);
}

TEST(TextAndStickerRenderTest, AnimatedSpriteSheetStickerPremultipliedCompositeAndLooping) {
    static std::atomic<std::uint64_t> sId{1};
    const auto tempDir = std::filesystem::temp_directory_path() /
                         ("cutpro_step21_sticker_test_" + std::to_string(sId.fetch_add(1)) + "_" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(tempDir);

    // Build a 2-frame sprite sheet: Frame 0 = Pure Red (50% alpha), Frame 1 = Pure Green (100% alpha)
    const auto sheetPng = tempDir / "two_frame_sheet.png";
    const auto sheetJson = tempDir / "two_frame_anim.json";
    {
        QImage sheet(128, 64, QImage::Format_RGBA8888);
        sheet.fill(Qt::transparent);
        QPainter p(&sheet);
        p.fillRect(0, 0, 64, 64, QColor(255, 0, 0, 128)); // Frame 0: 50% alpha red
        p.fillRect(64, 0, 64, 64, QColor(0, 255, 0, 255)); // Frame 1: 100% alpha green
        p.end();
        ASSERT_TRUE(sheet.save(QString::fromStdString(sheetPng.string()), "PNG"));

        QFile jf(QString::fromStdString(sheetJson.string()));
        ASSERT_TRUE(jf.open(QIODevice::WriteOnly));
        jf.write(R"({"image":"two_frame_sheet.png","columns":2,"rows":1,"frameCount":2,"fps":2.0})");
        jf.close();
    }

    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue());
    TexturePool pool(rhiRes.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    StickerCache cache(16ULL * 1024ULL * 1024ULL);
    core::StickerClipSource src;
    src.filePath = sheetJson;
    src.loopAnimation = true;
    src.playbackRate = 1.0; // 2 fps => [0..0.5s) = Frame 0 (Red 50%), [0.5s..1.0s) = Frame 1 (Green), [1.0s..1.5s) = wraps to Frame 0!

    auto renderSampleAtSec = [&](double sec, bool loop) {
        src.loopAnimation = loop;
        const auto ticks = static_cast<std::int64_t>(std::llround(sec * 1000.0));
        auto sf = cache.sampleFrame(src, core::RationalTime{ticks, core::Rational{1000, 1}});
        EXPECT_NE(sf, nullptr);

        RenderFrameDescriptor d;
        d.targetWidth = 240;
        d.targetHeight = 240;
        d.clearColor = core::ColorRGBA{0.0f, 0.0f, 1.0f, 1.0f}; // Pure Blue background (0, 0, 255)
        LayerRenderItem layer;
        layer.rgbaFrame = sf;
        layer.fitMode = SpatialFitMode::Stretch; // Fill canvas to inspect exact center pixel blend
        d.layers.push_back(layer);
        return compositor.renderToRgba8(d).value();
    };

    // At t = 0.2s: 50% alpha Red over opaque Blue => R ~ 128, G ~ 0, B ~ 127!
    const auto f0 = renderSampleAtSec(0.20, true);
    const std::size_t midOff = (120U * f0.strideBytes) + 120U * 4U;
    EXPECT_NEAR(f0.pixels[midOff + 0], 128, 4);
    EXPECT_NEAR(f0.pixels[midOff + 1], 0, 4);
    EXPECT_NEAR(f0.pixels[midOff + 2], 127, 4);

    // At t = 0.7s: 100% alpha Green => R ~ 0, G ~ 255, B ~ 0
    const auto f1 = renderSampleAtSec(0.70, true);
    EXPECT_NEAR(f1.pixels[midOff + 0], 0, 4);
    EXPECT_NEAR(f1.pixels[midOff + 1], 255, 4);
    EXPECT_NEAR(f1.pixels[midOff + 2], 0, 4);

    // At t = 1.2s with loop=true -> wraps back to Frame 0 (50% Red over Blue)!
    const auto fLoop = renderSampleAtSec(1.20, true);
    EXPECT_NEAR(fLoop.pixels[midOff + 0], 128, 4);
    EXPECT_NEAR(fLoop.pixels[midOff + 1], 0, 4);

    // At t = 1.2s with loop=false -> holds final Frame 1 (100% Green)!
    const auto fHold = renderSampleAtSec(1.20, false);
    EXPECT_NEAR(fHold.pixels[midOff + 1], 255, 4);

    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
}

TEST(TextAndStickerRenderTest, TextRasterizerAndStickerCacheEnforceStrictByteBudgetLruEviction) {
    // 1. TextRasterizer strict byte budget
    TextRasterizer textCache(120 * 1024); // Tight 120 KB cap
    for (int i = 0; i < 20; ++i) {
        core::TextClipSource ts;
        ts.text = "Unique Cached Title Entry #" + std::to_string(i);
        ts.style.fontSize = 64.0f;
        auto frame = textCache.rasterize(ts, 1.0f, 640, 360);
        ASSERT_NE(frame, nullptr);
        EXPECT_LE(textCache.usedBytes(), textCache.maxBytes());
    }
    EXPECT_GT(textCache.evictionCount(), 0u);

    // 2. StickerCache strict byte budget
    StickerCache stkCache(260 * 1024); // Tight 260 KB cap
    for (const auto& b : StickerCache::builtInStickers()) {
        core::StickerClipSource ss;
        ss.stickerId = b.stickerId;
        auto frame = stkCache.sampleFrame(ss, core::RationalTime{0, core::kRate30});
        ASSERT_NE(frame, nullptr);
        EXPECT_LE(stkCache.usedBytes(), stkCache.maxBytes());
    }
    EXPECT_GT(stkCache.evictionCount(), 0u);
}

TEST(TextAndStickerRenderTest, WordLevelCaptionHighlightShiftsAccuratelyAcrossEnglishAndBanglaWords) {
    auto rhiRes = RhiContext::createOffscreen();
    ASSERT_TRUE(rhiRes.hasValue()) << rhiRes.error().message;
    TexturePool pool(rhiRes.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhiRes.value(), pool);

    auto verifyTwoWordShift = [&](const std::string& w0, const std::string& w1, const char* fontName) {
        core::CaptionStyle st = core::CaptionStyle::defaultAutoCaptionStyle();
        st.fontFamily = fontName;
        st.fontSize = 96.0f;
        st.fillColor = core::ColorRGBA{1.0f, 1.0f, 1.0f, 1.0f};
        st.highlightColor = core::ColorRGBA{1.0f, 0.90f, 0.0f, 1.0f}; // Pure Gold/Yellow (`R > B + 120`)
        st.wordHighlightEnabled = true;
        st.wordHighlightPillEnabled = true;
        st.wordHighlightPillColor = core::ColorRGBA{0.95f, 0.15f, 0.15f, 0.95f}; // Bright Red pill

        core::CaptionSegment seg;
        seg.fullText = w0 + "   " + w1;
        seg.style = st;
        seg.words = {
            core::TimedWord{w0,
                            core::RationalTime{0, core::Rational{1000, 1}},
                            core::RationalTime{1000, core::Rational{1000, 1}},
                            1.0f},
            core::TimedWord{w1,
                            core::RationalTime{1000, core::Rational{1000, 1}},
                            core::RationalTime{1000, core::Rational{1000, 1}},
                            1.0f},
        };

        core::TextClipSource src;
        src.text = seg.fullText;
        src.style = st;
        src.captionData = seg;

        auto renderAtMs = [&](int ms) {
            auto bmp = sharedTextRasterizer().rasterize(
                src, 1.0f, 640, 360, core::RationalTime{ms, core::Rational{1000, 1}});
            EXPECT_NE(bmp, nullptr);
            RenderFrameDescriptor desc;
            desc.targetWidth = 640;
            desc.targetHeight = 360;
            desc.clearColor = core::ColorRGBA{0.05f, 0.05f, 0.08f, 1.0f};
            LayerRenderItem layer;
            layer.rgbaFrame = std::move(bmp);
            layer.fitMode = SpatialFitMode::NaturalOverlay;
            desc.layers.push_back(std::move(layer));
            return compositor.renderToRgba8(desc).value();
        };

        const auto earlyImg = renderAtMs(250);  // Active word 0 (left half!)
        const auto lateImg = renderAtMs(1350);  // Active word 1 (right half!)

        auto countWarmAccentPixels = [](const ReadbackRgbaFrame& img,
                                        std::uint32_t xStart,
                                        std::uint32_t xEnd) {
            std::size_t hits = 0;
            for (std::uint32_t y = 0; y < img.height; ++y) {
                for (std::uint32_t x = xStart; x < xEnd; ++x) {
                    const std::size_t off =
                        static_cast<std::size_t>(y) * img.strideBytes + x * 4U;
                    const int r = img.pixels[off + 0];
                    const int b = img.pixels[off + 2];
                    if (r > 180 && (r - b) > 100) {
                        ++hits;
                    }
                }
            }
            return hits;
        };

        const std::size_t earlyLeft = countWarmAccentPixels(earlyImg, 0, 320);
        const std::size_t earlyRight = countWarmAccentPixels(earlyImg, 320, 640);
        const std::size_t lateLeft = countWarmAccentPixels(lateImg, 0, 320);
        const std::size_t lateRight = countWarmAccentPixels(lateImg, 320, 640);

        EXPECT_GT(earlyLeft, earlyRight + 150u);
        EXPECT_GT(lateRight, lateLeft + 150u);
    };

    verifyTwoWordShift("HELLO", "WORLD", "Segoe UI");
    verifyTwoWordShift(reinterpret_cast<const char*>(u8"স্বাগতম"),
                       reinterpret_cast<const char*>(u8"বন্ধু"),
                       "Nirmala UI");
}

} // namespace
} // namespace cutpro::render
