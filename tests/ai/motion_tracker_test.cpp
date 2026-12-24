#include "../media/synthetic_media_builder.h"

#include <cutpro/ai/tracking/motion_tracker.h>
#include <cutpro/media/decode/video_frame.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <numbers>
#include <stop_token>
#include <system_error>
#include <vector>

namespace cutpro::ai {
namespace {

// Synthesizes a `W x H` `NV12` frame containing a smooth background gradient and a crisp,
// anti-aliased multi-frequency textured target badge transformed by `(cx, cy, scale, angleDeg)`
// using inverse similarity mapping so ground-truth subpixel coordinates are exact!
void renderTexturedTargetIntoLuma(std::uint8_t* planeY,
                                  int strideY,
                                  int width,
                                  int height,
                                  float centerX,
                                  float centerY,
                                  float scale,
                                  float angleDeg,
                                  bool occludeWithFlatGray = false) {
    const float rad = angleDeg * (std::numbers::pi_v<float> / 180.0f);
    const float ca = std::cos(rad);
    const float sa = std::sin(rad);
    const float invS = 1.0f / std::max(0.15f, scale);
    constexpr float kBadgeHalf = 26.0f;

    for (int y = 0; y < height; ++y) {
        std::uint8_t* row = planeY + y * strideY;
        for (int x = 0; x < width; ++x) {
            // Very gentle background illumination gradient (`36..58`)
            float lum = 36.0f + 12.0f * (static_cast<float>(x) / static_cast<float>(width)) +
                        10.0f * (static_cast<float>(y) / static_cast<float>(height));

            const float dx = static_cast<float>(x) - centerX;
            const float dy = static_cast<float>(y) - centerY;
            // Inverse rotate + inverse scale into local badge coordinates `(u, v)`
            const float u = (ca * dx + sa * dy) * invS;
            const float v = (-sa * dx + ca * dy) * invS;

            const float maxAbs = std::max(std::abs(u), std::abs(v));
            if (maxAbs < kBadgeHalf + 1.5f) {
                const float edgeAlpha = std::clamp((kBadgeHalf + 0.75f - maxAbs) / 1.5f, 0.0f, 1.0f);
                // Rich non-periodic multi-frequency corner/Gabor texture (unique 2D lock, zero aperture ambiguity!)
                const float pattern =
                    128.0f +
                    42.0f * std::sin(u * 0.42f) * std::cos(v * 0.42f) +
                    26.0f * std::sin((u * 0.23f + v * 0.31f) + 0.7f) +
                    22.0f * std::cos((u * 0.68f - v * 0.53f) - 0.4f) +
                    ((u > 0.0f && v < 0.0f) ? 22.0f : -12.0f);
                lum = lum * (1.0f - edgeAlpha) + pattern * edgeAlpha;
            }

            if (occludeWithFlatGray) {
                lum = 124.0f; // Full-wipe uniform occluder wiping out texture across search window!
            }

            row[x] = static_cast<std::uint8_t>(std::clamp(std::lround(lum), 16L, 235L));
        }
    }
}

[[nodiscard]] std::shared_ptr<media::VideoFrame> makeSyntheticTrackFrame(int w,
                                                                         int h,
                                                                         int frameIdx,
                                                                         float cx,
                                                                         float cy,
                                                                         float scale = 1.0f,
                                                                         float angleDeg = 0.0f,
                                                                         bool occluded = false) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::NV12;
    vf->width = static_cast<std::uint32_t>(w);
    vf->height = static_cast<std::uint32_t>(h);
    vf->strideY = static_cast<std::uint32_t>(w);
    vf->strideUV = static_cast<std::uint32_t>(w);
    vf->pts = core::RationalTime{frameIdx, core::kRate30};
    vf->duration = core::RationalTime{1, core::kRate30};
    vf->colorSpace = core::ColorSpace::bt709Limited();
    vf->planeY.resize(static_cast<std::size_t>(w) * h, 40U);
    vf->planeUV.assign(static_cast<std::size_t>(w) * (h / 2), 128U);
    renderTexturedTargetIntoLuma(
        vf->planeY.data(), w, w, h, cx, cy, scale, angleDeg, occluded);
    return vf;
}

TEST(MotionTrackerTest,
     CurvedTrajectoryForwardAndBackwardSubpixelAccuracyUnderOnePointFivePxMean) {
    constexpr int kW = 320;
    constexpr int kH = 180;
    constexpr int kFrames = 36;

    std::vector<core::Vec2> gtCenters(kFrames);
    std::vector<std::shared_ptr<media::VideoFrame>> frames(kFrames);
    for (int i = 0; i < kFrames; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(kFrames - 1);
        const float cx = 86.0f + 138.0f * u + 12.0f * std::sin(u * std::numbers::pi_v<float> * 2.0f);
        const float cy = 90.0f + 28.0f * std::sin(u * std::numbers::pi_v<float> * 2.0f);
        gtCenters[static_cast<std::size_t>(i)] = core::Vec2{cx, cy};
        frames[static_cast<std::size_t>(i)] = makeSyntheticTrackFrame(kW, kH, i, cx, cy);
    }

    MotionTrackerConfig posCfg;
    posCfg.mode = core::TrackerBindingMode::Position;

    // Forward tracking (`0 -> 35`)
    PlanarPointMotionTracker fwdTracker;
    const core::RectF initRoi{
        (gtCenters[0].x - 28.0f) / kW,
        (gtCenters[0].y - 28.0f) / kH,
        56.0f / kW,
        56.0f / kH,
    };
    const auto fwdInit = fwdTracker.initialize(*frames[0], initRoi, posCfg);
    ASSERT_TRUE(fwdInit.hasValue()) << fwdInit.error().message;
    const core::Vec2 fwdRefPx = fwdTracker.referenceCenterPx();

    double fwdSumErr = 0.0;
    double fwdMaxErr = 0.0;
    for (int i = 1; i < kFrames; ++i) {
        const auto stepRes = fwdTracker.trackFrame(*frames[static_cast<std::size_t>(i)]);
        ASSERT_TRUE(stepRes.hasValue()) << stepRes.error().message;
        EXPECT_FALSE(stepRes->occluded);
        EXPECT_GT(stepRes->confidence, 0.75f);

        const float dxTracked = stepRes->centerX - fwdRefPx.x;
        const float dyTracked = stepRes->centerY - fwdRefPx.y;
        const float dxGt = gtCenters[static_cast<std::size_t>(i)].x - gtCenters[0].x;
        const float dyGt = gtCenters[static_cast<std::size_t>(i)].y - gtCenters[0].y;
        const double errPx = std::hypot(dxTracked - dxGt, dyTracked - dyGt);
        fwdSumErr += errPx;
        fwdMaxErr = std::max(fwdMaxErr, errPx);
    }
    const double fwdMeanErr = fwdSumErr / static_cast<double>(kFrames - 1);

    // Backward tracking (`35 -> 0`)
    PlanarPointMotionTracker bwdTracker;
    const core::Vec2 lastGt = gtCenters.back();
    const core::RectF bwdRoi{
        (lastGt.x - 28.0f) / kW,
        (lastGt.y - 28.0f) / kH,
        56.0f / kW,
        56.0f / kH,
    };
    const auto bwdInit = bwdTracker.initialize(*frames.back(), bwdRoi, posCfg);
    ASSERT_TRUE(bwdInit.hasValue()) << bwdInit.error().message;
    const core::Vec2 bwdRefPx = bwdTracker.referenceCenterPx();

    double bwdSumErr = 0.0;
    double bwdMaxErr = 0.0;
    for (int i = kFrames - 2; i >= 0; --i) {
        const auto stepRes = bwdTracker.trackFrame(*frames[static_cast<std::size_t>(i)]);
        ASSERT_TRUE(stepRes.hasValue()) << stepRes.error().message;
        EXPECT_FALSE(stepRes->occluded);
        EXPECT_GT(stepRes->confidence, 0.75f);

        const float dxTracked = stepRes->centerX - bwdRefPx.x;
        const float dyTracked = stepRes->centerY - bwdRefPx.y;
        const float dxGt = gtCenters[static_cast<std::size_t>(i)].x - lastGt.x;
        const float dyGt = gtCenters[static_cast<std::size_t>(i)].y - lastGt.y;
        const double errPx = std::hypot(dxTracked - dxGt, dyTracked - dyGt);
        bwdSumErr += errPx;
        bwdMaxErr = std::max(bwdMaxErr, errPx);
    }
    const double bwdMeanErr = bwdSumErr / static_cast<double>(kFrames - 1);

    std::cout << "[MotionTracker] Curved 36f Translation — Forward mean=" << fwdMeanErr
              << " px, max=" << fwdMaxErr << " px | Backward mean=" << bwdMeanErr
              << " px, max=" << bwdMaxErr << " px\n";

    EXPECT_LT(fwdMeanErr, 1.5);
    EXPECT_LT(fwdMaxErr, 3.0);
    EXPECT_LT(bwdMeanErr, 1.5);
    EXPECT_LT(bwdMaxErr, 3.0);
}

TEST(MotionTrackerTest, SimilarityScaleAndRotationTrackingAccuracy) {
    constexpr int kW = 320;
    constexpr int kH = 180;
    constexpr int kFrames = 25;

    MotionTrackerConfig simCfg;
    simCfg.mode = core::TrackerBindingMode::PositionScaleRotation;

    PlanarPointMotionTracker tracker;
    const float c0x = 128.0f;
    const float c0y = 88.0f;
    const auto f0 = makeSyntheticTrackFrame(kW, kH, 0, c0x, c0y, 1.0f, 0.0f);
    const core::RectF roi0{(c0x - 28.0f) / kW, (c0y - 28.0f) / kH, 56.0f / kW, 56.0f / kH};
    ASSERT_TRUE(tracker.initialize(*f0, roi0, simCfg).hasValue());
    const core::Vec2 refPx = tracker.referenceCenterPx();

    double maxPosErr = 0.0;
    double maxScaleErr = 0.0;
    double maxRotErrDeg = 0.0;

    for (int i = 1; i < kFrames; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(kFrames - 1);
        const float gtX = c0x + 48.0f * u;
        const float gtY = c0y + 16.0f * u;
        const float gtScale = 1.0f + 0.28f * u;
        const float gtAngle = 18.0f * u;

        const auto fi = makeSyntheticTrackFrame(kW, kH, i, gtX, gtY, gtScale, gtAngle);
        const auto stepRes = tracker.trackFrame(*fi);
        ASSERT_TRUE(stepRes.hasValue()) << stepRes.error().message;
        EXPECT_FALSE(stepRes->occluded);

        const double posErr =
            std::hypot((stepRes->centerX - refPx.x) - (gtX - c0x),
                       (stepRes->centerY - refPx.y) - (gtY - c0y));
        const double scaleErr = std::abs(static_cast<double>(stepRes->scale) - gtScale);
        const double rotErr = std::abs(static_cast<double>(stepRes->rotationDegrees) - gtAngle);

        maxPosErr = std::max(maxPosErr, posErr);
        maxScaleErr = std::max(maxScaleErr, scaleErr);
        maxRotErrDeg = std::max(maxRotErrDeg, rotErr);
    }

    std::cout << "[MotionTracker] 25f Pos+Scale+Rot (1.00->1.28x, 0->18 deg) — maxPosErr="
              << maxPosErr << " px, maxScaleErr=" << maxScaleErr
              << ", maxRotErr=" << maxRotErrDeg << " deg\n";

    EXPECT_LT(maxPosErr, 2.0);
    EXPECT_LT(maxScaleErr, 0.05);
    EXPECT_LT(maxRotErrDeg, 2.0);
}

TEST(MotionTrackerTest, FullOcclusionDropsConfidenceCleanlyWithoutNanOrRunawayTeleport) {
    constexpr int kW = 320;
    constexpr int kH = 180;
    constexpr int kFrames = 22;

    MotionTrackerConfig posCfg;
    posCfg.mode = core::TrackerBindingMode::Position;

    PlanarPointMotionTracker tracker;
    const auto f0 = makeSyntheticTrackFrame(kW, kH, 0, 110.0f, 90.0f);
    const core::RectF roi0{(110.0f - 28.0f) / kW, (90.0f - 28.0f) / kH, 56.0f / kW, 56.0f / kH};
    ASSERT_TRUE(tracker.initialize(*f0, roi0, posCfg).hasValue());

    int occludedFramesDetected = 0;
    float minConfDuringOcclusion = 1.0f;
    core::Vec2 prevCenter = tracker.referenceCenterPx();

    for (int i = 1; i < kFrames; ++i) {
        const float gtX = 110.0f + 2.5f * static_cast<float>(i);
        const bool isOccludedFrame = (i >= 10 && i <= 15);
        const auto fi = makeSyntheticTrackFrame(kW, kH, i, gtX, 90.0f, 1.0f, 0.0f, isOccludedFrame);

        const auto stepRes = tracker.trackFrame(*fi);
        ASSERT_TRUE(stepRes.hasValue());
        ASSERT_TRUE(std::isfinite(stepRes->centerX));
        ASSERT_TRUE(std::isfinite(stepRes->centerY));
        ASSERT_TRUE(std::isfinite(stepRes->scale));
        ASSERT_TRUE(std::isfinite(stepRes->rotationDegrees));
        ASSERT_TRUE(std::isfinite(stepRes->confidence));

        const double stepJumpPx =
            std::hypot(stepRes->centerX - prevCenter.x, stepRes->centerY - prevCenter.y);

        if (isOccludedFrame) {
            // While occluded, pose is strictly held (`0.0 px` jump — zero runaway teleport!)
            EXPECT_NEAR(stepJumpPx, 0.0, 1e-4);
            minConfDuringOcclusion = std::min(minConfDuringOcclusion, stepRes->confidence);
            if (stepRes->occluded) {
                ++occludedFramesDetected;
            }
        } else if (i > 15) {
            // Once occluder clears, tracker cleanly re-acquires the moving target!
            EXPECT_FALSE(stepRes->occluded);
            const double reacquireErrPx = std::hypot(stepRes->centerX - gtX, stepRes->centerY - 90.0f);
            EXPECT_LT(reacquireErrPx, 1.0);
        }
        prevCenter = core::Vec2{stepRes->centerX, stepRes->centerY};
    }

    std::cout << "[MotionTracker] Occlusion Guard — occludedFrames=" << occludedFramesDetected
              << "/6, minConfidence=" << minConfDuringOcclusion << "\n";

    EXPECT_EQ(occludedFramesDetected, 6);
    EXPECT_LT(minConfDuringOcclusion, 0.25f);
}

TEST(MotionTrackerTest, MotionTrackWorkerSupportsFileDecodeAndResponsiveStopTokenCancellation) {
    const auto tempDir = std::filesystem::temp_directory_path() / "cutpro_motion_tracker_tests";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    media::test::SyntheticVideoConfig cfg;
    cfg.width = 320;
    cfg.height = 180;
    cfg.timeBase = AVRational{1, 25};
    cfg.nominalFps = AVRational{25, 1};
    cfg.customLumaGenerator = [](std::size_t idx, int w, int h, std::uint8_t* planeY, int strideY) {
        const float cx = 90.0f + 4.0f * static_cast<float>(idx);
        renderTexturedTargetIntoLuma(planeY, strideY, w, h, cx, 90.0f, 1.0f, 0.0f, false);
    };

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 24; ++i) {
        specs.push_back({i, 1, 40, 128, 128, false});
    }
    const auto mkvPath = tempDir / "tracked_target.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(mkvPath, cfg, specs));

    MotionTrackJobRequest req;
    req.mediaPath = mkvPath;
    req.sourceClip.id = core::ClipId{"c_trk"};
    req.sourceClip.duration = core::RationalTime{24, core::kRate25};
    req.sourceClip.sourceIn = core::RationalTime{0, core::kRate25};
    req.sequenceFrameRate = core::kRate25;
    req.startClipLocalTime = core::RationalTime{0, core::kRate25};
    req.initialRoiNorm = core::RectF{
        (90.0f - 28.0f) / 320.0f, (90.0f - 28.0f) / 180.0f, 56.0f / 320.0f, 56.0f / 180.0f};
    req.trackerConfig.mode = core::TrackerBindingMode::Position;
    req.direction = TrackDirection::Forward;

    MotionTrackWorker worker{1};
    const auto fullRes = worker.run(req);
    ASSERT_TRUE(fullRes.hasValue()) << fullRes.error().message;
    ASSERT_EQ(fullRes->samples.size(), 24U);
    // Final frame `23` shifted by `+92 px` (`92 / 320 = +0.2875` normalized)!
    EXPECT_NEAR(fullRes->samples.back().translationNorm.x * 320.0f, 92.0f, 1.5f);

    // Responsive `std::stop_token` cancellation check
    std::stop_source cancelSrc;
    const auto cancelRes = worker.run(
        req,
        [&](const MotionTrackProgress& p) {
            if (p.completedFrames >= 3U) {
                cancelSrc.request_stop();
            }
        },
        cancelSrc.get_token());
    ASSERT_FALSE(cancelRes.hasValue());
    EXPECT_EQ(cancelRes.error().code, core::ErrorCode::Cancelled);

    std::filesystem::remove_all(tempDir, ec);
}

} // namespace
} // namespace cutpro::ai
