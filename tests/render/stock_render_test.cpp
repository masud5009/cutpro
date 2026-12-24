#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/stock/stock_renderer.h>

#include <gtest/gtest.h>

#include <cmath>
#include <set>
#include <string>

namespace cutpro::render {
namespace {

class StockRenderTest : public ::testing::Test {
protected:
    static void SetUpTestSuite() {
        context_ = RhiContext::createOffscreen().value().release();
        pool_ = new TexturePool(context_->rhi(), 32ULL * 1024ULL * 1024ULL);
        renderer_ = new StockRenderer(*context_, *pool_);
    }
    static void TearDownTestSuite() {
        delete renderer_;
        delete pool_;
        delete context_;
    }
    [[nodiscard]] static ReadbackRgbaFrame draw(const core::StockItem& item, double phase, std::uint32_t w = 160, std::uint32_t h = 90) {
        auto r = renderer_->render(item, w, h, phase);
        EXPECT_TRUE(r.hasValue()) << item.id << ": " << (r.hasValue() ? "" : r.error().message);
        return r.hasValue() ? std::move(r.value()) : ReadbackRgbaFrame{};
    }
    // Mean difference of two frames per channel, 0 .. 255
    [[nodiscard]] static double difference(const ReadbackRgbaFrame& a, const ReadbackRgbaFrame& b) {
        double sum = 0.0;
        for (std::size_t i = 0; i < a.pixels.size(); ++i) {
            sum += std::abs(static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i]));
        }
        return sum / static_cast<double>(std::max<std::size_t>(1, a.pixels.size()));
    }

    static inline RhiContext* context_ = nullptr;
    static inline TexturePool* pool_ = nullptr;
    static inline StockRenderer* renderer_ = nullptr;
};

TEST_F(StockRenderTest, EverySceneShowsAPicture) {
    std::set<std::string> looks;
    for (const core::StockItem& item : core::stockLibrary()) {
        const ReadbackRgbaFrame f = draw(item, item.still);
        ASSERT_EQ(f.width, 160u);
        double mean = 0.0;
        double square = 0.0;
        for (std::size_t i = 0; i < f.pixels.size(); i += 4) {
            const double y = 0.2126 * f.pixels[i] + 0.7152 * f.pixels[i + 1] + 0.0722 * f.pixels[i + 2];
            mean += y;
            square += y * y;
            ASSERT_EQ(f.pixels[i + 3], 255) << item.id;
        }
        const double n = static_cast<double>(f.pixels.size()) / 4.0;
        mean /= n;
        const double spread = std::sqrt(std::max(0.0, square / n - mean * mean));
        EXPECT_GT(spread, 1.0) << item.id << " is one flat color";
        if (!item.overlay) {
            EXPECT_GT(mean, 8.0) << item.id << " is almost black";
            EXPECT_LT(mean, 250.0) << item.id;
        } else {
            EXPECT_LT(mean, 90.0) << item.id << " would wash out the video below";
        }
        looks.insert(std::string(f.pixels.begin(), f.pixels.end()));
    }
    EXPECT_EQ(looks.size(), core::stockLibrary().size());
}

TEST_F(StockRenderTest, VideosMoveAndLoopWithoutAJump) {
    for (const core::StockItem& item : core::stockLibrary()) {
        if (item.kind != core::StockKind::Video || item.id == "ovl_film_dust") { // New specks on every frame
            continue;
        }
        const double step = 1.0 / (item.seconds * core::kStockFramesPerSecond);
        const ReadbackRgbaFrame first = draw(item, 0.0);
        EXPECT_GT(difference(first, draw(item, 0.37)), 0.05) << item.id << " stands still";
        // From the last frame back to the first is no larger a step than between any two others
        const double seam = difference(draw(item, 1.0 - step), first);
        double usual = std::max(difference(first, draw(item, step)), difference(draw(item, 0.5), draw(item, 0.5 + step)));
        double allowed = 2.5 * usual + 0.6;
        if (seam >= allowed) { // Scenes with flashes: one may fall on the seam, but it is like the other ones
            ReadbackRgbaFrame before = first;
            for (double at = step; at < 1.0 - 0.5 * step; at += step) {
                ReadbackRgbaFrame now = draw(item, at);
                usual = std::max(usual, difference(before, now));
                before = std::move(now);
            }
            allowed = 1.1 * usual;
        }
        EXPECT_LT(seam, allowed) << item.id << " jumps at the end of the loop";
    }
}

TEST_F(StockRenderTest, SameInputGivesTheSameFrameInEveryShape) {
    const core::StockItem& item = *core::findStockItem("vid_ocean_sunset");
    EXPECT_EQ(draw(item, 0.25).pixels, draw(item, 0.25).pixels);
    EXPECT_EQ(draw(item, 0.25).pixels, draw(item, 3.25).pixels);
    const ReadbackRgbaFrame tall = draw(item, 0.25, 90, 160);
    EXPECT_EQ(tall.width, 90u);
    EXPECT_EQ(tall.height, 160u);
    // The sky is on top: the sun side is brighter than the deep water at the bottom
    EXPECT_GT(tall.pixelAt(45, 66)[0], tall.pixelAt(5, 158)[0]);
    EXPECT_FALSE(renderer_->render(item, 0, 90, 0.0).hasValue());
    EXPECT_FALSE(renderer_->render(item, 90, 90, std::nan("")).hasValue());
}

} // namespace
} // namespace cutpro::render
