#include "decode/frame_shrink.h"
#include "decode/hw_surface_count.h"
#include "synthetic_media_builder.h"

#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_decoder.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <thread>
#include <vector>

namespace cutpro::media {
namespace {

TEST(FrameShrinkTest, AveragesEveryBlockOfTwoByTwo) {
    std::mt19937 random(5);
    for (const std::uint32_t components : {1U, 2U}) {
        for (const std::uint32_t columns : {1U, 8U, 16U, 37U}) {
            const std::uint32_t rows = 5;
            const std::size_t width = static_cast<std::size_t>(columns) * components;
            const std::size_t stride = width * 2 + 3;
            std::vector<std::uint8_t> in(stride * rows * 2);
            for (auto& v : in) v = static_cast<std::uint8_t>(random());
            std::vector<std::uint8_t> out(width * rows);
            halvePlane8(in.data(), static_cast<std::ptrdiff_t>(stride), out.data(), static_cast<std::ptrdiff_t>(width),
                        columns, rows, components);
            for (std::uint32_t y = 0; y < rows; ++y) {
                for (std::size_t x = 0; x < width; ++x) {
                    const std::size_t at = 2 * y * stride + (x / components) * 2 * components + x % components;
                    const int sum = in[at] + in[at + components] + in[at + stride] + in[at + stride + components];
                    ASSERT_EQ(out[y * width + x], (sum + 2) / 4) << components << " " << columns << " " << x << "," << y;
                }
            }
        }
    }
    const std::vector<std::uint16_t> wide{100, 200, 300, 400, 65535, 65535, 65535, 65535};
    std::vector<std::uint16_t> half(2);
    halvePlane16(reinterpret_cast<const std::uint8_t*>(wide.data()), 8, reinterpret_cast<std::uint8_t*>(half.data()), 4, 2, 1, 1);
    EXPECT_EQ(half[0], (100 + 200 + 65535 * 2 + 2) / 4);
    EXPECT_EQ(half[1], (300 + 400 + 65535 * 2 + 2) / 4);
}

TEST(HwSurfaceCountTest, FollowsTheLevelOfTheVideo) {
    EXPECT_EQ(h264SurfacesNeeded(51, 4, 3840, 2160, 2), 5 + 5 + 2 + 2);
    EXPECT_EQ(h264SurfacesNeeded(51, 8, 3840, 2160, 2), 8 + 5 + 2 + 2); // More than its level allows
    EXPECT_EQ(h264SurfacesNeeded(40, 4, 1920, 1088, 0), 4 + 4 + 2);
    EXPECT_EQ(h264SurfacesNeeded(52, 1, 640, 360, 0), 16 + 16 + 2);     // Then FFmpeg's own choice is smaller
    EXPECT_EQ(h264SurfacesNeeded(62, 4, 7680, 4320, 0), 0);
    EXPECT_EQ(h264SurfacesNeeded(-99, 4, 1920, 1080, 0), 0);
}

class SmallFramesTest : public ::testing::Test {
protected:
    void SetUp() override {
        folder_ = std::filesystem::temp_directory_path() /
                  ("cutpro_small_frames_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(folder_);
        test::SyntheticVideoConfig cfg;
        cfg.width = 640;
        cfg.height = 360;
        cfg.timeBase = AVRational{1, 30};
        cfg.customLumaGenerator = [](std::size_t frame, int w, int h, std::uint8_t* plane, int stride) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    plane[y * stride + x] = static_cast<std::uint8_t>(40 + x * 120 / w + y * 40 / h + static_cast<int>(frame));
                }
            }
        };
        std::vector<test::SyntheticFrameSpec> frames;
        for (int i = 0; i < 12; ++i) frames.push_back({i, 1});
        ASSERT_TRUE(test::writeSyntheticFfv1Mkv(folder_ / "ramp.mkv", cfg, frames));
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(folder_, ec);
    }
    std::filesystem::path folder_;
};

TEST_F(SmallFramesTest, TheSamePictureAtTheSameTimeWithFewerPixels) {
    for (const int shrink : {2, 4}) {
        auto full = VideoDecoder::open(folder_ / "ramp.mkv");
        VideoDecoderOptions options;
        options.shrink = shrink;
        auto small = VideoDecoder::open(folder_ / "ramp.mkv", options);
        ASSERT_TRUE(full.hasValue() && small.hasValue());
        for (const int frame : {0, 1, 7, 3}) {
            const core::RationalTime at{frame, core::kRate30};
            const auto a = full.value()->decodeFrameAt(at);
            const auto b = small.value()->decodeFrameAt(at);
            ASSERT_TRUE(a.hasValue() && b.hasValue());
            EXPECT_EQ(b.value()->width, 640U / static_cast<unsigned>(shrink));
            EXPECT_EQ(b.value()->height, 360U / static_cast<unsigned>(shrink));
            EXPECT_EQ(a.value()->pts, b.value()->pts);
            EXPECT_LE(b.value()->byteSize() * static_cast<std::size_t>(shrink * shrink), a.value()->byteSize());
            const auto n = static_cast<std::size_t>(shrink);
            for (std::size_t y = 5; y < 80; y += 20) {
                for (std::size_t x = 5; x < 150; x += 40) {
                    const int whole = a.value()->planeY[(y * n + n / 2) * a.value()->strideY + x * n + n / 2];
                    const int part = b.value()->planeY[y * b.value()->strideY + x];
                    EXPECT_LE(std::abs(whole - part), 2);
                }
            }
        }
    }
}

TEST_F(SmallFramesTest, ThePoolKeepsOneDecoderForAFileAndClosesThoseNobodyUses) {
    DecoderPool pool(4);
    const core::RationalTime at{2, core::kRate30};
    VideoDecoderOptions half;
    half.shrink = 2;
    ASSERT_TRUE(pool.decodeFrame(folder_ / "ramp.mkv", at).hasValue());
    const auto small = pool.decodeFrame(folder_ / "ramp.mkv", at, half);
    ASSERT_TRUE(small.hasValue());
    EXPECT_EQ(small.value()->width, 320U);
    EXPECT_EQ(pool.idleDecoderCount(), 1U);
    EXPECT_EQ(pool.reuseHitCount(), 0U);

    pool.closeUnusedFor(std::chrono::seconds(30));
    EXPECT_EQ(pool.idleDecoderCount(), 1U);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pool.closeUnusedFor(std::chrono::milliseconds(10));
    EXPECT_EQ(pool.idleDecoderCount(), 0U);
}

TEST_F(SmallFramesTest, DecodersOpenAndCloseOnTwoThreads) {
    const auto work = [&] {
        for (int i = 0; i < 6; ++i) {
            auto decoder = VideoDecoder::open(folder_ / "ramp.mkv");
            ASSERT_TRUE(decoder.hasValue());
            ASSERT_TRUE(decoder.value()->decodeFrameAt(core::RationalTime{i, core::kRate30}).hasValue());
        }
    };
    std::thread a(work);
    std::thread b(work);
    a.join();
    b.join();
}

} // namespace
} // namespace cutpro::media
