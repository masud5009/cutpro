#include <cutpro/core/model/stock_catalog.h>
#include <cutpro/export/pipeline/still_image_io.h>
#include <cutpro/export/pipeline/stock_media_writer.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/rhi/rhi_context.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace cutpro::export_engine {
namespace {

class StockMediaTest : public ::testing::Test {
protected:
    void SetUp() override {
        render::ensureGuiPlatformInitialized(); // Finds the picture formats, as the app does
        folder_ = std::filesystem::temp_directory_path() /
                  (std::string("cutpro_stock_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(folder_);
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(folder_, ec);
    }
    [[nodiscard]] int fileCount() const {
        return std::filesystem::exists(folder_)
                   ? static_cast<int>(std::distance(std::filesystem::directory_iterator(folder_), std::filesystem::directory_iterator{}))
                   : 0;
    }
    std::filesystem::path folder_;
};

TEST_F(StockMediaTest, VideoIsAPlayableLoopThatShowsTheScene) {
    const core::StockItem& item = *core::findStockItem("vid_ocean_sunset");
    const auto path = stockFilePath(folder_, item, core::StockShape::Landscape);
    EXPECT_EQ(path.filename().string(), "vid_ocean_sunset_landscape.mp4");
    std::vector<double> steps;
    const auto written = writeStockFile(item, {320, 180}, path, [&](double p) { steps.push_back(p); });
    ASSERT_TRUE(written.hasValue()) << written.error().message;
    EXPECT_EQ(fileCount(), 1); // No temporary file is left
    EXPECT_TRUE(std::is_sorted(steps.begin(), steps.end()));
    ASSERT_FALSE(steps.empty());
    EXPECT_LE(steps.back(), 1.0);

    const auto probed = media::MediaProber::probeFile(path);
    ASSERT_TRUE(probed.hasValue()) << probed.error().message;
    ASSERT_TRUE(probed->asset.video.has_value());
    EXPECT_EQ(probed->asset.video->width, 320u);
    EXPECT_EQ(probed->asset.video->height, 180u);
    EXPECT_FALSE(probed->asset.audio.has_value());
    EXPECT_NEAR(probed->asset.duration.toSecondsDouble(), item.seconds, 0.05);

    auto decoder = media::VideoDecoder::open(path, {});
    ASSERT_TRUE(decoder.hasValue()) << decoder.error().message;
    const auto frame = (*decoder)->decodeFrameAt(core::RationalTime{45, core::kRate30});
    ASSERT_TRUE(frame.hasValue()) << frame.error().message;
    const media::VideoFrame& f = **frame;
    const auto luma = [&](std::uint32_t x, std::uint32_t y) { return static_cast<int>(f.planeY[y * f.strideY + x]); };
    EXPECT_GT(luma(160, 71), 200);              // The sun
    EXPECT_LT(luma(20, 172), 90);               // Deep water at the lower edge
}

TEST_F(StockMediaTest, PictureIsSavedInTheAskedShape) {
    const core::StockItem& item = *core::findStockItem("img_oak_wood");
    const auto path = stockFilePath(folder_, item, core::StockShape::Portrait);
    EXPECT_EQ(path.filename().string(), "img_oak_wood_portrait.jpg");
    const auto written = writeStockFile(item, core::stockSize(core::StockShape::Portrait), path);
    ASSERT_TRUE(written.hasValue()) << written.error().message;
    const auto picture = readStillImage(path);
    ASSERT_TRUE(picture.hasValue());
    EXPECT_EQ(picture->width, 1080u);
    EXPECT_EQ(picture->height, 1920u);
}

TEST_F(StockMediaTest, StoppingAndBadInputLeaveNoFile) {
    const core::StockItem& item = *core::findStockItem("vid_soft_gradient");
    const auto path = stockFilePath(folder_, item, core::StockShape::Square);
    std::stop_source stop;
    const auto result = writeStockFile(item, {160, 160}, path, [&](double p) { if (p > 0.1) stop.request_stop(); }, stop.get_token());
    EXPECT_FALSE(result.hasValue());
    EXPECT_EQ(fileCount(), 0);
    EXPECT_FALSE(writeStockFile(item, {161, 160}, path).hasValue());
    EXPECT_FALSE(writeStockFile(item, {160, 160}, {}).hasValue());
}

} // namespace
} // namespace cutpro::export_engine
