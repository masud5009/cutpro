#include <cutpro/core/model/caption_text.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace cutpro::render {
namespace {

using core::ColorRGBA;
using core::RationalTime;
using FramePtr = std::shared_ptr<const RgbaImageFrame>;

const core::Rational kMs{1000, 1};

struct Region {
    int count = 0;
    int minX = 1 << 20;
    int maxX = -1;
    int minY = 1 << 20;
    int maxY = -1;
    [[nodiscard]] int height() const { return maxY - minY + 1; }
};

template <typename Pick>
Region findPixels(const RgbaImageFrame& f, const Pick& pick) {
    Region out;
    for (std::uint32_t y = 0; y < f.height; ++y) {
        const std::uint8_t* row = f.premulRgbaPixels.data() + static_cast<std::size_t>(y) * f.strideBytes;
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

// "HHH HHH HHH", one second a word: spoken word green, keywords red, translation blue.
core::TextClipSource caption() {
    core::TextClipSource s;
    s.text = "HHH HHH HHH";
    s.style.fontFamily = "Arial";
    s.style.fontSize = 72.0f;
    s.style.bold = true;
    s.style.strokeEnabled = false;
    s.style.wordHighlightEnabled = true;
    s.style.highlightColor = ColorRGBA{0.0f, 1.0f, 0.0f, 1.0f};
    s.style.keyword.color = ColorRGBA{1.0f, 0.0f, 0.0f, 1.0f};
    s.style.keyword.sizeScale = 1.0f;
    s.style.translationLine.color = ColorRGBA{0.0f, 0.0f, 1.0f, 1.0f};
    core::CaptionSegment segment;
    for (int i = 0; i < 3; ++i) {
        segment.words.push_back(core::TimedWord{"HHH", RationalTime{i * 1000, kMs}, RationalTime{1000, kMs}, 1.0f});
    }
    s.captionData = segment;
    return s;
}

FramePtr draw(TextRasterizer& raster, const core::TextClipSource& s, std::int64_t ms) {
    const FramePtr frame = raster.rasterize(s, 1.0f, 1280, 720, RationalTime{ms, kMs});
    EXPECT_NE(frame, nullptr);
    return frame != nullptr ? frame : std::make_shared<const RgbaImageFrame>();
}

TEST(CaptionRenderTest, KeywordsKeepTheirColorAndTheSpokenWordWins) {
    TextRasterizer raster;
    core::TextClipSource s = caption();
    s.captionData->words[2].emphasized = true;

    const FramePtr first = draw(raster, s, 500);
    const Region spoken = findPixels(*first, kIsGreen);
    const Region keyword = findPixels(*first, kIsRed);
    ASSERT_GT(spoken.count, 200);
    ASSERT_GT(keyword.count, 200);
    EXPECT_GT(keyword.minX, spoken.maxX);
    EXPECT_GT(findPixels(*first, kIsWhite).count, 200); // The word between them

    const FramePtr last = draw(raster, s, 2500); // The keyword is being spoken
    EXPECT_EQ(findPixels(*last, kIsRed).count, 0);
    EXPECT_EQ(findPixels(*last, kIsGreen).minX, keyword.minX);

    s.style.keyword.sizeScale = 1.5f;
    EXPECT_GT(findPixels(*draw(raster, s, 500), kIsRed).height(), keyword.height() * 5 / 4);
    s.style.keyword.enabled = false;
    EXPECT_EQ(findPixels(*draw(raster, s, 500), kIsRed).count, 0);
}

TEST(CaptionRenderTest, TranslationSitsBelowInItsOwnStyle) {
    TextRasterizer raster;
    core::TextClipSource s = caption();
    s.captionData->translation = "HHH HHH";

    const FramePtr both = draw(raster, s, 500);
    const Region original = findPixels(*both, kIsWhite);
    const Region translated = findPixels(*both, kIsBlue);
    ASSERT_GT(translated.count, 200);
    EXPECT_GT(translated.minY, original.maxY);
    EXPECT_LT(translated.height(), original.height());
    EXPECT_GT(findPixels(*both, kIsGreen).count, 200);

    // The spoken word is highlighted in the original line only, up to the end of the caption
    EXPECT_LT(findPixels(*draw(raster, s, 2900), kIsGreen).maxY, translated.minY);

    s.captionData->languages = core::CaptionLanguages::Original;
    EXPECT_EQ(findPixels(*draw(raster, s, 500), kIsBlue).count, 0);

    // Alone, the translation takes the main look and gets the highlight
    s.captionData->languages = core::CaptionLanguages::Translation;
    const FramePtr alone = draw(raster, s, 500);
    EXPECT_EQ(findPixels(*alone, kIsBlue).count, 0);
    EXPECT_GT(findPixels(*alone, kIsGreen).count, 200);
    EXPECT_EQ(findPixels(*alone, kIsWhite).height(), original.height());
}

} // namespace
} // namespace cutpro::render
