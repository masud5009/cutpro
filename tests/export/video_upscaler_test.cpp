#include "../media/synthetic_media_builder.h"

#include <cutpro/export/pipeline/video_upscaler.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/passes/video_upscaler_gpu.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::export_engine {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::vector<std::uint8_t> makeHighResPattern(std::uint32_t w, std::uint32_t h) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4U);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const bool stripe = (((x / 6U) + (y / 8U)) % 2U) == 0U;
            const bool circle = std::hypot(static_cast<double>(x) - w * 0.5,
                                           static_cast<double>(y) - h * 0.5) < h * 0.28;
            const double grad = 60.0 + 130.0 * (static_cast<double>(x) / w);
            const double v = circle ? (stripe ? 235.0 : 40.0) : (stripe ? grad + 40.0 : grad - 35.0);
            const std::size_t i = (static_cast<std::size_t>(y) * w + x) * 4U;
            rgba[i + 0] = static_cast<std::uint8_t>(std::clamp(v, 0.0, 255.0));
            rgba[i + 1] = static_cast<std::uint8_t>(std::clamp(v * 0.92 + 12.0, 0.0, 255.0));
            rgba[i + 2] = static_cast<std::uint8_t>(std::clamp(220.0 - v * 0.5, 0.0, 255.0));
            rgba[i + 3] = 255;
        }
    }
    return rgba;
}

[[nodiscard]] std::vector<std::uint8_t> downsampleBox2x(const std::vector<std::uint8_t>& src,
                                                        std::uint32_t w, std::uint32_t h) {
    const std::uint32_t dw = w / 2U;
    const std::uint32_t dh = h / 2U;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dw) * dh * 4U);
    for (std::uint32_t y = 0; y < dh; ++y) {
        for (std::uint32_t x = 0; x < dw; ++x) {
            for (std::size_t c = 0; c < 4U; ++c) {
                const int s =
                    src[((y * 2U) * w + (x * 2U)) * 4U + c] +
                    src[((y * 2U) * w + (x * 2U + 1U)) * 4U + c] +
                    src[((y * 2U + 1U) * w + (x * 2U)) * 4U + c] +
                    src[((y * 2U + 1U) * w + (x * 2U + 1U)) * 4U + c];
                out[(y * dw + x) * 4U + c] = static_cast<std::uint8_t>((s + 2) / 4);
            }
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::uint8_t> upscaleBilinear(const std::vector<std::uint8_t>& src,
                                                        std::uint32_t sw, std::uint32_t sh,
                                                        std::uint32_t dw, std::uint32_t dh) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dw) * dh * 4U, 255U);
    for (std::uint32_t y = 0; y < dh; ++y) {
        const float sy = std::clamp((static_cast<float>(y) + 0.5f) * sw / dw - 0.5f, 0.0f, static_cast<float>(sh - 1));
        const auto y0 = static_cast<std::uint32_t>(sy);
        const std::uint32_t y1 = std::min(y0 + 1U, sh - 1U);
        const float fy = sy - static_cast<float>(y0);
        for (std::uint32_t x = 0; x < dw; ++x) {
            const float sx = std::clamp((static_cast<float>(x) + 0.5f) * sw / dw - 0.5f, 0.0f, static_cast<float>(sw - 1));
            const auto x0 = static_cast<std::uint32_t>(sx);
            const std::uint32_t x1 = std::min(x0 + 1U, sw - 1U);
            const float fx = sx - static_cast<float>(x0);
            for (std::size_t c = 0; c < 3U; ++c) {
                const float v00 = src[(y0 * sw + x0) * 4U + c];
                const float v10 = src[(y0 * sw + x1) * 4U + c];
                const float v01 = src[(y1 * sw + x0) * 4U + c];
                const float v11 = src[(y1 * sw + x1) * 4U + c];
                const float top = v00 + (v10 - v00) * fx;
                const float bot = v01 + (v11 - v01) * fx;
                out[(y * dw + x) * 4U + c] = static_cast<std::uint8_t>(std::clamp(top + (bot - top) * fy, 0.0f, 255.0f));
            }
        }
    }
    return out;
}

[[nodiscard]] double meanAbsErr(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    double sum = 0.0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.size(); i += 4U) {
        sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
        sum += std::abs(static_cast<int>(a[i + 1]) - static_cast<int>(b[i + 1]));
        sum += std::abs(static_cast<int>(a[i + 2]) - static_cast<int>(b[i + 2]));
        n += 3;
    }
    return sum / static_cast<double>(n);
}

[[nodiscard]] bool writeSyntheticVideoWithOptionalAudio(const fs::path& path,
                                                        int w,
                                                        int h,
                                                        const std::vector<std::int64_t>& ptsMs,
                                                        bool withAudio) {
    media::test::SyntheticVideoConfig cfg;
    cfg.width = w;
    cfg.height = h;
    cfg.timeBase = AVRational{1, 1000};
    cfg.nominalFps = AVRational{30, 1};
    cfg.includeStereoAudio = withAudio;
    cfg.audioSampleRate = 48000;
    cfg.customLumaGenerator = [](std::size_t f, int ww, int hh, std::uint8_t* yPlane, int stride) {
        for (int y = 0; y < hh; ++y) {
            for (int x = 0; x < ww; ++x) {
                const bool edge = ((x / 16 + static_cast<int>(f)) % 2) == 0;
                yPlane[y * stride + x] = static_cast<std::uint8_t>(edge ? 190 : 70);
            }
        }
    };
    std::vector<media::test::SyntheticFrameSpec> specs;
    for (std::size_t i = 0; i < ptsMs.size(); ++i) {
        const std::int64_t dur = (i + 1 < ptsMs.size()) ? (ptsMs[i + 1] - ptsMs[i]) : 33;
        specs.push_back({ptsMs[i], dur, 128, 128, 128, false});
    }
    return media::test::writeSyntheticFfv1Mkv(path, cfg, specs);
}

TEST(VideoUpscalerTest, TargetSizeCapsAt4KAndStaysEven) {
    const auto p720x2 = computeUpscaleTargetSize(1280, 720, 2);
    EXPECT_EQ(p720x2.width, 2560U);
    EXPECT_EQ(p720x2.height, 1440U);
    EXPECT_FALSE(p720x2.cappedAt4K);

    const auto p1080x2 = computeUpscaleTargetSize(1920, 1080, 2);
    EXPECT_EQ(p1080x2.width, 3840U);
    EXPECT_EQ(p1080x2.height, 2160U);
    EXPECT_FALSE(p1080x2.cappedAt4K);

    const auto p1080x4 = computeUpscaleTargetSize(1920, 1080, 4);
    EXPECT_EQ(p1080x4.width, 3840U);
    EXPECT_EQ(p1080x4.height, 2160U);
    EXPECT_TRUE(p1080x4.cappedAt4K);

    const auto portrait = computeUpscaleTargetSize(720, 1280, 4);
    EXPECT_EQ(portrait.width, 2160U);
    EXPECT_EQ(portrait.height, 3840U);
    EXPECT_TRUE(portrait.cappedAt4K);
}

TEST(VideoUpscalerTest, GpuTiledUpscalerHasNoSeamsAndBeatsBilinear) {
    constexpr std::uint32_t kHighW = 512;
    constexpr std::uint32_t kHighH = 512;
    const auto high = makeHighResPattern(kHighW, kHighH);
    const auto low = downsampleBox2x(high, kHighW, kHighH);

    // 1. No seams across forced 128 px tile boundaries (compare tiled vs single-tile)
    render::VideoUpscalerGpu gpu;
    std::vector<std::uint8_t> singleTile;
    std::vector<std::uint8_t> multiTile;
    render::GpuUpscaleOptions optSingle;
    optSingle.sharpness = 0.55f;
    optSingle.noiseControl = 0.25f;
    optSingle.preferredTileSize = 512;
    ASSERT_TRUE(gpu.upscaleRgba(low.data(), 256, 256, kHighW, kHighH, optSingle, singleTile).hasValue());

    render::GpuUpscaleOptions optMulti = optSingle;
    optMulti.preferredTileSize = 128;
    int usedTile = 0;
    ASSERT_TRUE(gpu.upscaleRgba(low.data(), 256, 256, kHighW, kHighH, optMulti, multiTile, &usedTile).hasValue());
    EXPECT_EQ(usedTile, 128);
    EXPECT_NEAR(meanAbsErr(singleTile, multiTile), 0.0, 0.05) << "Tile boundaries must produce zero seams";

    // 2. Better similarity to known high-res original than simple bilinear scaling
    const auto bil = upscaleBilinear(low, 256, 256, kHighW, kHighH);
    const double errUpscaler = meanAbsErr(high, multiTile);
    const double errBilinear = meanAbsErr(high, bil);
    EXPECT_LT(errUpscaler, errBilinear)
        << "Edge-aware GPU upscaler MAE (" << errUpscaler << ") should beat bilinear (" << errBilinear << ")";
}

TEST(VideoUpscalerTest, EndToEndAudioSyncVfrMissingModelDiskSpaceFallbackAndCancel) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("cutpro_upscale_test_" + std::to_string(stamp));
    fs::create_directories(root);

    // Variable frame rate timestamps (gaps alternate 33 ms / 83 ms / 50 ms)
    const std::vector<std::int64_t> vfrPts = {0, 33, 116, 149, 199, 232, 315, 348, 398, 431, 514, 547};
    const fs::path srcPath = root / "vfr_with_audio.mkv";
    ASSERT_TRUE(writeSyntheticVideoWithOptionalAudio(srcPath, 320, 180, vfrPts, /*withAudio=*/true));

    // 1. Missing Real-ESRGAN model fails cleanly
    {
        UpscaleRequest req;
        req.inputPath = srcPath;
        req.outputPath = root / "missing_model.mp4";
        req.quality = UpscaleQuality::High;
        req.modelPath = root / "does_not_exist_esrgan.onnx";
        const auto res = upscaleVideoFile(req);
        ASSERT_FALSE(res.hasValue());
        EXPECT_NE(res.error().message.find("esrgan"), std::string::npos);
    }

    // 2. Too little disk space fails cleanly without leaving files
    {
        UpscaleRequest req;
        req.inputPath = srcPath;
        req.outputPath = root / "no_space.mp4";
        req.queryAvailableBytes = [](const fs::path&) -> std::uint64_t { return 1024ULL; };
        const auto res = upscaleVideoFile(req);
        ASSERT_FALSE(res.hasValue());
        EXPECT_FALSE(fs::exists(req.outputPath));
    }

    // 3. Standard 2x upscale preserves audio, duration, size, and VFR timestamps
    const fs::path outPath = root / "upscaled_2x.mp4";
    {
        UpscaleRequest req;
        req.inputPath = srcPath;
        req.outputPath = outPath;
        req.scaleFactor = 2;
        const auto res = upscaleVideoFile(req);
        ASSERT_TRUE(res.hasValue()) << res.error().message;
        EXPECT_EQ(res->dstWidth, 640U);
        EXPECT_EQ(res->dstHeight, 360U);
        EXPECT_EQ(res->encodedVideoFrames, vfrPts.size());
        EXPECT_TRUE(res->modelUnloaded);
        EXPECT_TRUE(fs::exists(outPath));

        const auto probed = media::MediaProber::probeFile(outPath, core::AssetId{"up"});
        ASSERT_TRUE(probed.hasValue()) << probed.error().message;
        ASSERT_TRUE(probed->asset.video.has_value());
        EXPECT_EQ(probed->asset.video->width, 640U);
        EXPECT_EQ(probed->asset.video->height, 360U);
        ASSERT_TRUE(probed->asset.audio.has_value());
        EXPECT_NEAR(probed->asset.duration.toSecondsDouble(), 0.58, 0.25);

        // Verify VFR timestamps were preserved (max gap > 1.5 * min gap)
        AVFormatContext* rawIn = nullptr;
        ASSERT_GE(avformat_open_input(&rawIn, outPath.u8string().c_str() ? reinterpret_cast<const char*>(outPath.u8string().c_str()) : "", nullptr, nullptr), 0);
        ASSERT_GE(avformat_find_stream_info(rawIn, nullptr), 0);
        const int vIdx = av_find_best_stream(rawIn, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        std::vector<double> outTimes;
        AVPacket* pkt = av_packet_alloc();
        while (av_read_frame(rawIn, pkt) >= 0) {
            if (pkt->stream_index == vIdx && pkt->pts != AV_NOPTS_VALUE) {
                outTimes.push_back(static_cast<double>(pkt->pts) * av_q2d(rawIn->streams[vIdx]->time_base));
            }
            av_packet_unref(pkt);
        }
        av_packet_free(&pkt);
        avformat_close_input(&rawIn);
        std::sort(outTimes.begin(), outTimes.end());
        double minGap = 1e9;
        double maxGap = 0.0;
        for (std::size_t i = 1; i < outTimes.size(); ++i) {
            const double g = outTimes[i] - outTimes[i - 1];
            if (g > 0.005) {
                minGap = std::min(minGap, g);
                maxGap = std::max(maxGap, g);
            }
        }
        EXPECT_GT(maxGap, minGap * 1.5) << "Variable frame rate gaps should be preserved";
    }

    // 4. GPU failure falls back cleanly to CPU standard upscaler
    {
        UpscaleRequest req;
        req.inputPath = srcPath;
        req.outputPath = root / "cpu_fallback.mp4";
        req.scaleFactor = 2;
        req.simulateGpuFailureForTest = true;
        const auto res = upscaleVideoFile(req);
        ASSERT_TRUE(res.hasValue()) << res.error().message;
        EXPECT_NE(res->usedBackend.find("CPU"), std::string::npos);
        EXPECT_EQ(res->dstWidth, 640U);
    }

    // 5. Cancel cleans up ONLY its own unfinished temp file
    {
        const fs::path keepFile = root / "existing_keep.tmp";
        {
            std::ofstream f(keepFile);
            f << "keep";
        }
        std::stop_source ss;
        ss.request_stop();
        UpscaleRequest req;
        req.inputPath = srcPath;
        req.outputPath = root / "cancelled.mp4";
        const auto res = upscaleVideoFile(req, {}, ss.get_token());
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, core::ErrorCode::Cancelled);
        EXPECT_FALSE(fs::exists(req.outputPath));
        EXPECT_TRUE(fs::exists(keepFile));
        for (const auto& entry : fs::directory_iterator(root)) {
            EXPECT_EQ(entry.path().filename().string().find("cutpro-tmp"), std::string::npos);
        }
    }

    // 6. Preview measures real speed and reports ETA
    {
        UpscaleRequest req;
        req.inputPath = srcPath;
        req.outputPath = root / "preview.mp4";
        req.previewOnly = true;
        req.previewSeconds = 1.0;
        const auto res = upscaleVideoFile(req);
        ASSERT_TRUE(res.hasValue()) << res.error().message;
        EXPECT_GT(res->measuredFps, 0.0);
        EXPECT_GT(res->estimatedFullSeconds, 0.0);
    }

    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace
} // namespace cutpro::export_engine
