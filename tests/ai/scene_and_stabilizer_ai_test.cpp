#include "../media/synthetic_media_builder.h"

#include <cutpro/ai/analysis/scene_detector.h>
#include <cutpro/ai/analysis/video_stabilizer.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/vfx_effects.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <system_error>
#include <vector>

namespace cutpro::ai {
namespace {

void renderRichCameraViewIntoLuma(std::uint8_t* planeY,
                                  int strideY,
                                  int width,
                                  int height,
                                  float camShiftX,
                                  float camShiftY,
                                  float camAngleDeg) {
    const float rad = camAngleDeg * (std::numbers::pi_v<float> / 180.0f);
    const float ca = std::cos(rad);
    const float sa = std::sin(rad);
    const float halfW = 0.5f * static_cast<float>(width);
    const float halfH = 0.5f * static_cast<float>(height);

    for (int y = 0; y < height; ++y) {
        std::uint8_t* row = planeY + y * strideY;
        for (int x = 0; x < width; ++x) {
            const float dx = (static_cast<float>(x) - halfW) - camShiftX;
            const float dy = (static_cast<float>(y) - halfH) - camShiftY;
            const float wx = ca * dx + sa * dy;
            const float wy = -sa * dx + ca * dy;

            float lum = 122.0f +
                        38.0f * std::sin(wx * 0.14f) * std::cos(wy * 0.14f) +
                        24.0f * std::sin((wx * 0.07f - wy * 0.09f) + 0.5f) +
                        18.0f * std::cos((wx * 0.25f + wy * 0.19f) - 0.3f);
            if (std::abs(wx) < 28.0f && std::abs(wy) < 22.0f) {
                lum += 32.0f;
            }
            row[x] = static_cast<std::uint8_t>(std::clamp(std::lround(lum), 18L, 235L));
        }
    }
}

TEST(SceneAndStabilizerAiTest,
     SceneDetectorFindsExactCutTimestampsOnMultiSceneMkvAndIgnoresGradualPan) {
    const auto tempDir = std::filesystem::temp_directory_path() / "cutpro_scene_stabilizer_ai_tests";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    media::test::SyntheticVideoConfig cfg;
    cfg.width = 240;
    cfg.height = 136;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.customLumaGenerator = [](std::size_t idx, int w, int h, std::uint8_t* planeY, int strideY) {
        for (int y = 0; y < h; ++y) {
            std::uint8_t* row = planeY + y * strideY;
            for (int x = 0; x < w; ++x) {
                if (idx < 15U) {
                    // Scene 1 (`0..14`): Dark gradient with smooth camera pan (NO hard cut!)
                    const float pan = static_cast<float>(idx) * 2.0f;
                    const float v = 28.0f + 30.0f * ((static_cast<float>(x) + pan) / w);
                    row[x] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 16L, 90L));
                } else if (idx < 30U) {
                    // Scene 2 (`15..29`): Bright high-contrast macro checkerboard (`cut at frame 15 = 0.50s`)
                    const bool chk = (((x / 20) + (y / 20)) % 2) == 0;
                    row[x] = chk ? 225U : 155U;
                } else {
                    // Scene 3 (`30..44`): Inverted dark-sky / bright-ground split (`cut at frame 30 = 1.00s`)
                    row[x] = (y < h / 2) ? 24U : 220U;
                }
            }
        }
    };

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 45; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }
    const auto mkvPath = tempDir / "three_scenes.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(mkvPath, cfg, specs));

    SceneDetector detector{1};
    SceneDetectOptions opts;
    opts.threshold = 0.28f;
    opts.minSceneDuration = core::RationalTime{8, core::kRate30};

    const auto res = detector.analyzeFile(mkvPath, core::RationalTime{45, core::kRate30}, opts);
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_EQ(res->analyzedFrameCount, 45U);
    ASSERT_EQ(res->cuts.size(), 2U);
    EXPECT_NEAR(res->cuts[0].sourcePts.toSecondsDouble(), 15.0 / 30.0, 1.0 / 30.0 + 1e-4);
    EXPECT_NEAR(res->cuts[1].sourcePts.toSecondsDouble(), 30.0 / 30.0, 1.0 / 30.0 + 1e-4);

    std::filesystem::remove_all(tempDir, ec);
}

TEST(SceneAndStabilizerAiTest,
     VideoStabilizerTracks4DofSyntheticCameraShakeOnMkvAndSmoothsTrajectory) {
    const auto tempDir = std::filesystem::temp_directory_path() / "cutpro_stabilizer_ai_tests";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    constexpr int kW = 320;
    constexpr int kH = 180;
    constexpr int kFrames = 28;

    auto gtShakeAt = [](std::size_t idx) -> std::tuple<float, float, float> {
        const float sign = (idx % 2U == 0U) ? 1.0f : -1.0f;
        const float env = (idx == 0U) ? 0.0f : 1.0f;
        return {7.5f * sign * env, -5.0f * sign * env, 1.4f * sign * env};
    };

    media::test::SyntheticVideoConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.timeBase = AVRational{1, 25};
    cfg.nominalFps = AVRational{25, 1};
    cfg.customLumaGenerator = [&](std::size_t idx, int w, int h, std::uint8_t* planeY, int strideY) {
        const auto [sx, sy, sdeg] = gtShakeAt(idx);
        renderRichCameraViewIntoLuma(planeY, strideY, w, h, sx, sy, sdeg);
    };

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < kFrames; ++i) {
        specs.push_back({i, 1, 120, 128, 128, false});
    }
    const auto mkvPath = tempDir / "shaky_camera.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(mkvPath, cfg, specs));

    VideoStabilizer stabilizer{1};
    StabilizeAnalyzeRequest req;
    req.mediaPath = mkvPath;
    req.sourceSpan = core::TimeRange{core::RationalTime{0, core::kRate25},
                                     core::RationalTime{kFrames, core::kRate25}};
    req.smoothness = 0.70f;
    req.maxAutoCrop = 0.20f;

    const auto stabRes = stabilizer.analyzeFile(req);
    ASSERT_TRUE(stabRes.hasValue()) << stabRes.error().message;
    ASSERT_EQ(stabRes->samples.size(), static_cast<std::size_t>(kFrames));
    EXPECT_TRUE(stabRes->enabled);

    // Evaluate stabilization over a `Clip` and verify camera shake RMS drops by > 70%!
    core::Clip clip;
    clip.id = core::ClipId{"c_shaky"};
    clip.sourceIn = core::RationalTime{0, core::kRate25};
    clip.duration = core::RationalTime{kFrames, core::kRate25};
    clip.stabilization = stabRes.value();

    double rawShakeSq = 0.0;
    double stabilizedShakeSq = 0.0;
    for (int i = 1; i < kFrames; ++i) {
        const auto [sx, sy, sdeg] = gtShakeAt(static_cast<std::size_t>(i));
        (void)sdeg;
        const float gtNormX = sx / static_cast<float>(kW);
        const float gtNormY = sy / static_cast<float>(kH);
        rawShakeSq += static_cast<double>(gtNormX * gtNormX + gtNormY * gtNormY);

        const auto eval = core::VfxEffectCatalog::evaluateClipStabilization(
            clip, core::RationalTime{i, core::kRate25}, 16.0f / 9.0f);
        ASSERT_TRUE(eval.active);
        const float remX = gtNormX + eval.translationOffsetNorm.x;
        const float remY = gtNormY + eval.translationOffsetNorm.y;
        stabilizedShakeSq += static_cast<double>(remX * remX + remY * remY);
    }

    const double rawRms = std::sqrt(rawShakeSq / (kFrames - 1));
    const double stabRms = std::sqrt(stabilizedShakeSq / (kFrames - 1));
    EXPECT_LT(stabRms, rawRms * 0.30);

    std::filesystem::remove_all(tempDir, ec);
}

} // namespace
} // namespace cutpro::ai
