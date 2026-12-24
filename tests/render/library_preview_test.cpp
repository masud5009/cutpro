#include <cutpro/core/model/color_preset.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/core/model/video_template_catalog.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/stock/library_preview.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace cutpro::render {
namespace {

class LibraryPreviewTest : public ::testing::Test {
protected:
    void SetUp() override {
        ensureGuiPlatformInitialized();
        auto made = LibraryPreviewRenderer::create();
        ASSERT_TRUE(made.hasValue());
        renderer_ = std::move(made.value());
    }
    std::unique_ptr<LibraryPreviewRenderer> renderer_;
};

[[nodiscard]] std::array<double, 3> average(const ReadbackRgbaFrame& f) {
    std::array<double, 3> sum{};
    for (std::uint32_t y = 0; y < f.height; ++y) {
        for (std::uint32_t x = 0; x < f.width; ++x) {
            for (std::size_t c = 0; c < 3; ++c) {
                sum[c] += f.pixels[static_cast<std::size_t>(y) * f.strideBytes + x * 4U + c];
            }
        }
    }
    for (double& s : sum) s /= static_cast<double>(f.width) * f.height;
    return sum;
}

TEST_F(LibraryPreviewTest, EveryFilterEffectAndTransitionHasADifferentPicture) {
    std::set<std::vector<std::uint8_t>> pictures;
    const auto add = [&](const std::string& id, const LibraryPreviewRenderer::Frame& frame) {
        ASSERT_TRUE(frame.hasValue()) << id;
        EXPECT_TRUE(pictures.insert(frame->pixels).second) << id;
    };
    for (const auto& f : core::FilterPresetCatalog::builtInPresets()) add(f.id, renderer_->filter(f.id, 256, 144));
    pictures.clear();
    add("ungraded", renderer_->colorGrade({}, 256, 144));
    for (const auto& p : core::ColorPresetCatalog::builtInPresets()) add(p.id, renderer_->colorGrade(p.grade, 256, 144));
    pictures.clear();
    for (const auto& f : core::VideoFxCatalog::builtInEffects()) add(f.id, renderer_->effect(f.id, 256, 144, 0.4));
    for (const auto& t : core::TransitionCatalog::builtInTransitions()) {
        // Before and after the cut there is only one of the two scenes
        const auto start = renderer_->transition(t.id, 256, 144, 0.0);
        const auto middle = renderer_->transition(t.id, 256, 144, 0.42);
        const auto end = renderer_->transition(t.id, 256, 144, 1.0);
        ASSERT_TRUE(start.hasValue() && middle.hasValue() && end.hasValue()) << t.id;
        EXPECT_NE(start->pixels, middle->pixels) << t.id;
        EXPECT_NE(start->pixels, end->pixels) << t.id;
        EXPECT_NE(middle->pixels, end->pixels) << t.id;
    }
    EXPECT_FALSE(renderer_->filter("nothing", 256, 144).hasValue());
    EXPECT_FALSE(renderer_->effect("nothing", 256, 144, 0.0).hasValue());
    EXPECT_FALSE(renderer_->transition("nothing", 256, 144, 0.0).hasValue());
}

TEST_F(LibraryPreviewTest, SepiaIsBrownAndMonoIsGray) {
    const auto mono = average(renderer_->filter("classic_mono", 256, 144).value());
    EXPECT_NEAR(mono[0], mono[2], 2.0);
    const auto sepia = average(renderer_->filter("sepia", 256, 144).value());
    EXPECT_GT(sepia[0], sepia[1] + 5.0);
    EXPECT_GT(sepia[1], sepia[2] + 10.0);
}

TEST_F(LibraryPreviewTest, TemplatesUseRealItemsAndTheirTitlesFit) {
    TextRasterizer rasterizer{8ULL * 1024ULL * 1024ULL};
    std::set<std::string> stickers;
    for (const auto& s : StickerCache::builtInStickers()) stickers.insert(s.stickerId);
    for (const core::VideoTemplateInfo& info : core::videoTemplates()) {
        SCOPED_TRACE(std::string(info.id));
        const auto package = core::buildVideoTemplate(info.id);
        ASSERT_TRUE(package.hasValue());
        for (const core::Track& track : package->templateProject.sequences.begin()->second.tracks) {
            for (const core::Clip& clip : track.clips) {
                if (const auto* sticker = std::get_if<core::StickerClipSource>(&clip.source)) {
                    EXPECT_TRUE(stickers.contains(sticker->stickerId)) << sticker->stickerId;
                }
                const auto* text = std::get_if<core::TextClipSource>(&clip.source);
                if (text == nullptr) {
                    continue;
                }
                const core::Vec2 size = rasterizer.measureNormalizedSize(*text, info.width, info.height);
                const core::Vec2 at = clip.transform.position.evaluate(core::RationalTime{0, core::kRate30});
                EXPECT_LE(std::abs(at.x) + size.x * 0.5f, 0.5f) << text->text;
                EXPECT_LE(std::abs(at.y) + size.y * 0.5f, 0.5f) << text->text;
            }
        }
        const auto frame = renderer_->videoTemplate(package.value(), 160, info.stillSeconds / package->manifest.totalDuration.toSecondsDouble());
        ASSERT_TRUE(frame.hasValue());
        const auto color = average(frame.value());
        EXPECT_GT(color[0] + color[1] + color[2], 30.0); // Not an empty picture
    }
}

} // namespace
} // namespace cutpro::render
