#include <cutpro/core/model/project.h>
#include <cutpro/core/model/text_preset.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_graph_compiler.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/passes/font_registry.h>
#include <cutpro/render/passes/text_rasterizer.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::render {
namespace {

using core::ColorRGBA;
using core::Rational;
using core::RationalTime;
using FramePtr = std::shared_ptr<const RgbaImageFrame>;

constexpr std::uint32_t kW = 1280;
constexpr std::uint32_t kH = 720;
constexpr ColorRGBA kRed{1.0f, 0.0f, 0.0f, 1.0f};
constexpr ColorRGBA kGreen{0.0f, 1.0f, 0.0f, 1.0f};
constexpr ColorRGBA kBlue{0.0f, 0.0f, 1.0f, 1.0f};

struct Region {
    int count = 0;
    int minX = 1 << 20;
    int maxX = -1;
    int minY = 1 << 20;
    int maxY = -1;
    [[nodiscard]] int width() const { return maxX - minX + 1; }
    [[nodiscard]] int height() const { return maxY - minY + 1; }
};

// Bounds of the pixels matching `pick(r, g, b, a)`
template <typename Pick>
[[nodiscard]] Region findPixels(const RgbaImageFrame& f, const Pick& pick) {
    Region out;
    for (std::uint32_t y = 0; y < f.height; ++y) {
        const std::uint8_t* row =
            f.premulRgbaPixels.data() + static_cast<std::size_t>(y) * f.strideBytes;
        for (std::uint32_t x = 0; x < f.width; ++x) {
            const std::uint8_t* p = row + x * 4U;
            if (pick(p[0], p[1], p[2], p[3])) {
                ++out.count;
                out.minX = std::min(out.minX, static_cast<int>(x));
                out.maxX = std::max(out.maxX, static_cast<int>(x));
                out.minY = std::min(out.minY, static_cast<int>(y));
                out.maxY = std::max(out.maxY, static_cast<int>(y));
            }
        }
    }
    return out;
}

constexpr auto kIsRed = [](int r, int g, int b, int a) { return r > 200 && g < 60 && b < 60 && a > 200; };
constexpr auto kIsGreen = [](int r, int g, int b, int a) { return g > 200 && r < 60 && b < 60 && a > 200; };
constexpr auto kIsBlue = [](int r, int g, int b, int a) { return b > 200 && r < 60 && g < 60 && a > 200; };
constexpr auto kIsWhite = [](int r, int g, int b, int) { return r > 230 && g > 230 && b > 230; };
constexpr auto kIsInk = [](int, int, int, int a) { return a > 128; };

[[nodiscard]] core::TextClipSource plainText(const std::string& text, float size = 96.0f) {
    core::TextClipSource s;
    s.text = text;
    s.style.fontFamily = "Arial";
    s.style.fontSize = size;
    s.style.bold = true;
    s.style.strokeEnabled = false;
    return s;
}

[[nodiscard]] RationalTime frame30(std::int64_t f) {
    return RationalTime{f, Rational{30, 1}};
}

TEST(TextDesignRenderTest, OuterOutlineSurroundsStrokeWhichSurroundsFill) {
    TextRasterizer raster;
    auto src = plainText("HI");
    src.style.strokeEnabled = true;
    src.style.strokeColor = kGreen;
    src.style.strokeWidth = 9.0f;
    const FramePtr strokeOnly = raster.rasterize(src, 1.0f, kW, kH);
    src.style.outline = core::TextOutlineStyle{true, kRed, 9.0f};
    const FramePtr both = raster.rasterize(src, 1.0f, kW, kH);
    ASSERT_TRUE(strokeOnly && both);

    EXPECT_EQ(findPixels(*strokeOnly, kIsRed).count, 0);
    const Region red = findPixels(*both, kIsRed);
    const Region green = findPixels(*both, kIsGreen);
    const Region white = findPixels(*both, kIsWhite);
    ASSERT_GT(red.count, 200);
    ASSERT_GT(green.count, 200);
    ASSERT_GT(white.count, 200);
    // 9 reference pixels are 6 px on a 720p canvas, on each side
    EXPECT_NEAR(green.minX - red.minX, 6, 2);
    EXPECT_NEAR(white.minX - green.minX, 6, 2);
    EXPECT_NEAR(red.maxY - green.maxY, 6, 2);
}

TEST(TextDesignRenderTest, GradientRunsAlongItsAngle) {
    TextRasterizer raster;
    auto src = plainText("HHHH");
    src.style.fillColor = kRed;
    src.style.gradient = core::TextGradientStyle{true, kBlue, 90.0f};
    const FramePtr vertical = raster.rasterize(src, 1.0f, kW, kH);
    src.style.gradient.angleDegrees = 0.0f;
    const FramePtr horizontal = raster.rasterize(src, 1.0f, kW, kH);
    ASSERT_TRUE(vertical && horizontal);

    const auto redder = [](int r, int, int b, int a) { return a > 250 && r > b + 40; };
    const auto bluer = [](int r, int, int b, int a) { return a > 250 && b > r + 40; };
    EXPECT_LT(findPixels(*vertical, redder).maxY, findPixels(*vertical, bluer).minY);
    EXPECT_LT(findPixels(*horizontal, redder).maxX, findPixels(*horizontal, bluer).minX);
}

TEST(TextDesignRenderTest, ExtrusionRecedesInItsDirectionAndBevelLightsTheFace) {
    TextRasterizer raster;
    auto src = plainText("HI");
    src.style.fillColor = ColorRGBA{0.5f, 0.5f, 0.5f, 1.0f};
    src.style.extrusion = core::TextExtrusionStyle{true, kRed, 30.0f, 0.0f, 0.0f};
    const auto isSide = [](int r, int g, int b, int a) { return a > 200 && r > 110 && g < 40 && b < 40; };
    const auto isFace = [](int r, int g, int b, int a) {
        return a > 250 && std::abs(r - 128) < 6 && std::abs(g - 128) < 6 && std::abs(b - 128) < 6;
    };
    const FramePtr right = raster.rasterize(src, 1.0f, kW, kH);
    src.style.extrusion.angleDegrees = 180.0f;
    const FramePtr left = raster.rasterize(src, 1.0f, kW, kH);
    ASSERT_TRUE(right && left);
    // Depth 30 is 20 px at 720p
    EXPECT_NEAR(findPixels(*right, isSide).maxX - findPixels(*right, isFace).maxX, 20, 2);
    EXPECT_NEAR(findPixels(*left, isFace).minX - findPixels(*left, isSide).minX, 20, 2);

    const auto isLit = [](int r, int g, int b, int a) { return a > 250 && r > 160 && g > 160 && b > 160; };
    EXPECT_EQ(findPixels(*right, isLit).count, 0);
    src.style.extrusion.bevel = 1.0f;
    const FramePtr beveled = raster.rasterize(src, 1.0f, kW, kH);
    EXPECT_GT(findPixels(*beveled, isLit).count, 50);
}

TEST(TextDesignRenderTest, SecondLineUsesItsOwnSizeAndColor) {
    TextRasterizer raster;
    auto src = plainText("HHH\nHHH");
    src.style.fillColor = kRed;
    src.style.secondaryLine = core::TextSecondaryLineStyle{true, kBlue, 0.5f, true, 0.0f};
    const FramePtr f = raster.rasterize(src, 1.0f, kW, kH);
    ASSERT_TRUE(f);
    const Region first = findPixels(*f, kIsRed);
    const Region second = findPixels(*f, kIsBlue);
    ASSERT_GT(first.count, 100);
    ASSERT_GT(second.count, 100);
    EXPECT_GT(second.minY, first.maxY);
    EXPECT_NEAR(static_cast<double>(second.height()) / first.height(), 0.5, 0.06);
}

TEST(TextDesignRenderTest, AccentBarsSitOutsideTheTextBlock) {
    TextRasterizer raster;
    auto src = plainText("HHH");
    const auto render = [&](core::TextAccentType type) {
        src.style.accent = core::TextAccentStyle{type, kRed, 12.0f, 15.0f}; // 8 px bar, 10 px gap
        return raster.rasterize(src, 1.0f, kW, kH);
    };
    const FramePtr leftBar = render(core::TextAccentType::LeftBar);
    const FramePtr underline = render(core::TextAccentType::Underline);
    const FramePtr overline = render(core::TextAccentType::Overline);
    const FramePtr frame = render(core::TextAccentType::Frame);
    ASSERT_TRUE(leftBar && underline && overline && frame);

    const Region bar = findPixels(*leftBar, kIsRed);
    EXPECT_NEAR(bar.width(), 8, 1);
    EXPECT_LT(bar.maxX, findPixels(*leftBar, kIsWhite).minX);
    const Region under = findPixels(*underline, kIsRed);
    EXPECT_NEAR(under.height(), 8, 1);
    EXPECT_GT(under.minY, findPixels(*underline, kIsWhite).maxY);
    EXPECT_LT(findPixels(*overline, kIsRed).maxY, findPixels(*overline, kIsWhite).minY);
    const Region around = findPixels(*frame, kIsRed);
    const Region inside = findPixels(*frame, kIsWhite);
    EXPECT_LT(around.minX, inside.minX);
    EXPECT_GT(around.maxX, inside.maxX);
    EXPECT_LT(around.minY, inside.minY);
    EXPECT_GT(around.maxY, inside.maxY);
}

TEST(TextDesignRenderTest, WordsAppearInOrderWithoutMovingTheLayoutAndSettleToTheStaticImage) {
    TextRasterizer raster;
    auto src = plainText("HHH HHH HHH", 60.0f);
    const FramePtr still = raster.rasterize(src, 1.0f, kW, kH);
    src.style.unitAnimation.type = core::TextUnitAnimationType::Typewriter;
    src.style.unitAnimation.unit = core::TextAnimationUnit::Word;
    src.style.unitAnimation.duration = frame30(30);
    src.style.unitAnimation.animateOut = true;
    const RationalTime clip = frame30(120);
    const auto at = [&](std::int64_t f) {
        return raster.rasterize(src, 1.0f, kW, kH, frame30(f), clip);
    };
    ASSERT_TRUE(still);
    const Region all = findPixels(*still, kIsInk);
    // Distance of the text's left edge from the image center, which is what the compositor places
    const auto leftFromCenter = [](const RgbaImageFrame& f, const Region& r) {
        return r.minX - static_cast<int>(f.width / 2);
    };

    int previous = 0;
    for (const std::int64_t f : {0, 12, 22}) { // One, two, then three words
        const FramePtr frame = at(f);
        ASSERT_TRUE(frame);
        const Region ink = findPixels(*frame, kIsInk);
        EXPECT_GT(ink.count, previous + 100) << "frame " << f;
        EXPECT_NEAR(leftFromCenter(*frame, ink), leftFromCenter(*still, all), 1) << "frame " << f;
        previous = ink.count;
    }
    EXPECT_NEAR(previous, all.count, 4);

    const FramePtr settled = at(60);
    ASSERT_TRUE(settled);
    EXPECT_EQ(settled->premulRgbaPixels, still->premulRgbaPixels);
    EXPECT_EQ(at(61), settled); // One cached image while nothing moves
    EXPECT_EQ(findPixels(*at(120), kIsInk).count, 0);
}

TEST(TextDesignRenderTest, CaptionWordsAppearWhenSpoken) {
    TextRasterizer raster;
    auto src = plainText("HHH HHH", 60.0f);
    src.style.unitAnimation.type = core::TextUnitAnimationType::Fade;
    src.style.unitAnimation.duration = frame30(5);
    core::CaptionSegment seg;
    seg.fullText = src.text;
    seg.words = {core::TimedWord{"HHH", frame30(0), frame30(20), 1.0f},
                 core::TimedWord{"HHH", frame30(45), frame30(20), 1.0f}};
    src.captionData = seg;
    const auto ink = [&](std::int64_t f) {
        return findPixels(*raster.rasterize(src, 1.0f, kW, kH, frame30(f), frame30(90)), kIsInk).count;
    };
    const int oneWord = ink(30);
    EXPECT_GT(oneWord, 100);
    EXPECT_NEAR(ink(60), 2 * oneWord, oneWord / 10);
}

TEST(TextDesignRenderTest, HighlightSweepsAcrossWordsOfAnOrdinaryTitle) {
    TextRasterizer raster;
    auto src = plainText("HHH HHH HHH", 60.0f);
    src.style.highlightColor = kRed;
    src.style.unitAnimation.type = core::TextUnitAnimationType::Highlight;
    src.style.unitAnimation.duration = frame30(30);
    const auto redAt = [&](std::int64_t f) {
        return findPixels(*raster.rasterize(src, 1.0f, kW, kH, frame30(f), frame30(90)), kIsRed);
    };
    EXPECT_LT(redAt(2).maxX, redAt(15).minX);
    EXPECT_LT(redAt(15).maxX, redAt(28).minX);
    EXPECT_EQ(redAt(40).count, 0);
}

TEST(TextDesignRenderTest, ContinuousAnimationStaysInsideTheCacheBudget) {
    constexpr std::size_t kBudget = 4ULL * 1024ULL * 1024ULL;
    TextRasterizer raster(kBudget);
    auto src = plainText("Wavy", 90.0f);
    src.style.unitAnimation.type = core::TextUnitAnimationType::Wave;
    src.style.unitAnimation.unit = core::TextAnimationUnit::Character;
    for (int f = 0; f < 60; ++f) {
        ASSERT_TRUE(raster.rasterize(src, 1.0f, kW, kH, frame30(f), frame30(90)));
        ASSERT_LE(raster.usedBytes(), kBudget);
    }
    EXPECT_GT(raster.evictionCount(), 0U);
}

TEST(TextDesignRenderTest, EveryBuiltInPresetDrawsAtRestAndWhileAnimating) {
    TextRasterizer raster(64ULL * 1024ULL * 1024ULL);
    for (const core::TextPreset& p : core::TextPresetCatalog::builtInPresets()) {
        EXPECT_TRUE(FontRegistry::isFamilyAvailable(p.source.style.fontFamily)) << p.id;
        const FramePtr still = raster.rasterize(p.source, 1.0f, 640, 360);
        ASSERT_TRUE(still) << p.id;
        EXPECT_GT(findPixels(*still, kIsInk).count, 60) << p.id;
        EXPECT_TRUE(raster.rasterize(p.source, 1.0f, 640, 360, frame30(9), p.duration)) << p.id;
        // Fits a 16:9 canvas
        EXPECT_LT(still->width, 640U) << p.id;
        EXPECT_LT(still->height, 360U) << p.id;
    }
}

TEST(TextDesignRenderTest, LowerThirdKeepsItsLeftEdgeForAnyNameLength) {
    auto rhi = RhiContext::createOffscreen();
    ASSERT_TRUE(rhi.hasValue()) << rhi.error().message;
    TexturePool pool(rhi.value()->rhi(), 64ULL * 1024ULL * 1024ULL);
    Compositor compositor(*rhi.value(), pool);

    core::TextPreset preset = *core::TextPresetCatalog::find("lower_accent_bar");
    const auto leftEdge = [&](const std::string& text) {
        preset.source.text = text;
        const core::Vec2 size = sharedTextRasterizer().measureNormalizedSize(preset.source);
        core::Clip clip = core::makeClipFromTextPreset(
            preset, core::ClipId{"c"}, frame30(0), Rational{30, 1}, size.x);
        core::Project project;
        core::Sequence seq;
        seq.id = core::SequenceId{"s"};
        seq.width = 1920;
        seq.height = 1080;
        seq.frameRate = Rational{30, 1};
        core::Track track;
        track.id = core::TrackId{"v"};
        track.type = core::TrackType::Video;
        track.clips.push_back(std::move(clip));
        seq.tracks.push_back(std::move(track));
        project.sequences.emplace(seq.id, seq);
        project.activeSequenceId = seq.id;
        const auto snap = core::SequenceSnapshot::create(project, seq.id, 1);
        EXPECT_TRUE(snap.hasValue());
        const auto desc = RenderGraphCompiler::compile(
            *snap.value(), frame30(60), PreviewScale::Half, nullptr, ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f});
        const auto image = compositor.renderToRgba8(desc);
        EXPECT_TRUE(image.hasValue());
        int minX = 960;
        for (std::uint32_t y = 0; y < 540; ++y) {
            for (int x = 0; x < minX; ++x) {
                const std::uint8_t* px = image->pixels.data() + y * image->strideBytes + x * 4;
                if (px[2] > 180 && px[0] < 90) { // The blue bar
                    minX = x;
                }
            }
        }
        return minX;
    };
    const int shortName = leftEdge("Ann\nHost");
    const int longName = leftEdge("Alexandria Montgomery\nExecutive Producer");
    EXPECT_NEAR(shortName, longName, 2);
    EXPECT_NEAR(shortName, static_cast<int>(960 * 0.06), 8); // 0.44 left of center
}

// A system font renamed in memory, so the test needs no bundled font and the family is certain not
// to be installed.
[[nodiscard]] std::vector<std::uint8_t> renamedImpact() {
    std::ifstream in(std::filesystem::path("C:/Windows/Fonts/impact.ttf"), std::ios::binary);
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto replaceAll = [&bytes](const std::string& from, const std::string& to) {
        auto it = bytes.begin();
        while ((it = std::search(it, bytes.end(), from.begin(), from.end())) != bytes.end()) {
            it = std::copy(to.begin(), to.end(), it);
        }
    };
    const auto wide = [](std::string_view s) {
        std::string out;
        for (const char c : s) {
            out.push_back('\0');
            out.push_back(c);
        }
        return out;
    };
    replaceAll(wide("Impact"), wide("Cutpac"));
    replaceAll("Impact", "Cutpac");
    return bytes;
}

TEST(TextDesignRenderTest, ImportedFontReplacesTheFallbackEvenOnAThreadThatAlreadyUsedIt) {
    const std::vector<std::uint8_t> font = renamedImpact();
    if (font.size() < 1000) {
        GTEST_SKIP() << "Impact is not installed";
    }
    auto src = plainText("Custom Font");
    src.style.bold = false;
    src.style.fontFamily = "Impact";
    TextRasterizer raster;
    const FramePtr expected = raster.rasterize(src, 1.0f, kW, kH);
    src.style.fontFamily = "Cutpac";

    std::promise<void> fontReady;
    std::promise<FramePtr> fallback;
    std::future<FramePtr> after =
        std::async(std::launch::async, [&, ready = fontReady.get_future()]() mutable {
            TextRasterizer local;
            fallback.set_value(local.rasterize(src, 1.0f, kW, kH));
            ready.wait();
            return TextRasterizer{}.rasterize(src, 1.0f, kW, kH);
        });
    const FramePtr before = fallback.get_future().get();

    EXPECT_FALSE(FontRegistry::isFamilyAvailable("Cutpac"));
    const auto families = FontRegistry::registerFont(font);
    fontReady.set_value();
    const FramePtr drawn = after.get();
    ASSERT_TRUE(families.hasValue()) << families.error().message;
    ASSERT_FALSE(families->empty());
    EXPECT_EQ(families->front(), "Cutpac");
    EXPECT_TRUE(FontRegistry::isFamilyAvailable("Cutpac"));

    ASSERT_TRUE(before && drawn && expected);
    EXPECT_NE(before->premulRgbaPixels, expected->premulRgbaPixels);
    EXPECT_EQ(drawn->premulRgbaPixels, expected->premulRgbaPixels);

    const std::size_t bytes = FontRegistry::totalBytes();
    EXPECT_TRUE(FontRegistry::registerFont(font).hasValue());
    EXPECT_EQ(FontRegistry::totalBytes(), bytes); // Same file, registered once
}

TEST(TextDesignRenderTest, RejectsFilesThatAreNotFonts) {
    const std::vector<std::uint8_t> text(64, 'x');
    EXPECT_FALSE(FontRegistry::registerFont(text).hasValue());
    std::vector<std::uint8_t> truncated(64, 0);
    truncated[1] = 1; // Valid signature, nothing behind it
    EXPECT_FALSE(FontRegistry::registerFont(truncated).hasValue());
}

} // namespace
} // namespace cutpro::render
