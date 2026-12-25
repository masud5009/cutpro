#include <cutpro/ai/removal/object_removal_cache.h>
#include <cutpro/ai/removal/video_object_remover.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/media/decode/video_decoder.h>

#include "../media/synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::ai {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::uint8_t structuredBgLuma(double wx, double wy, double gain = 1.0) noexcept {
    const double wave =
        112.0 + 34.0 * std::sin(wx * 0.085) + 26.0 * std::cos(wy * 0.095) +
        14.0 * std::sin((wx + wy) * 0.045);
    const int checker = ((static_cast<int>( std::floor(wx / 22.0) ) +
                          static_cast<int>( std::floor(wy / 22.0) )) & 1) != 0
                            ? 12
                            : -12;
    return static_cast<std::uint8_t>(std::clamp((wave + checker) * gain, 20.0, 232.0));
}

[[nodiscard]] std::uint8_t unwantedObjectLuma(double dx, double dy) noexcept {
    const double ring = 212.0 - 18.0 * std::cos(dx * 0.45) * std::sin(dy * 0.45);
    return static_cast<std::uint8_t>(std::clamp(ring, 185.0, 234.0));
}

[[nodiscard]] std::vector<std::shared_ptr<const media::VideoFrame>> decodeAllFrames(
    const fs::path& mediaPath, int maxFrames = 64) {
    media::VideoDecoderOptions opts;
    opts.hwMode = media::HwAccelMode::ForceSoftware;
    opts.allowSoftwareFallback = true;
    auto decRes = media::VideoDecoder::open(mediaPath, opts);
    if (!decRes) {
        return {};
    }
    auto batch = decRes.value()->decodeRange(
        core::RationalTime{0, core::kRate30},
        core::RationalTime{maxFrames + 10, core::kRate30},
        static_cast<std::size_t>(maxFrames));
    return batch ? std::move(batch.value()) : std::vector<std::shared_ptr<const media::VideoFrame>>{};
}

[[nodiscard]] double meanAbsLumaDiffInBox(const media::VideoFrame& a,
                                          const media::VideoFrame& b,
                                          int x0,
                                          int y0,
                                          int x1,
                                          int y1) {
    const int cx0 = std::max(0, x0);
    const int cy0 = std::max(0, y0);
    const int cx1 = std::min({static_cast<int>(a.width), static_cast<int>(b.width), x1});
    const int cy1 = std::min({static_cast<int>(a.height), static_cast<int>(b.height), y1});
    if (cx1 <= cx0 || cy1 <= cy0) {
        return 0.0;
    }
    double sum = 0.0;
    std::size_t count = 0;
    for (int y = cy0; y < cy1; ++y) {
        const std::uint8_t* ra = a.planeY.data() + static_cast<std::size_t>(y) * a.strideY;
        const std::uint8_t* rb = b.planeY.data() + static_cast<std::size_t>(y) * b.strideY;
        for (int x = cx0; x < cx1; ++x) {
            sum += std::abs(static_cast<int>(ra[x]) - static_cast<int>(rb[x]));
            ++count;
        }
    }
    return count > 0 ? (sum / static_cast<double>(count)) : 0.0;
}

class VideoObjectRemoverTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        tempDir_ = fs::temp_directory_path() / ("cutpro_obj_rem_ai_" + std::to_string(stamp));
        fs::create_directories(tempDir_ / "cache");
        cache_ = std::make_shared<ObjectRemovalCache>(
            tempDir_ / "cache", 32ULL * 1024ULL * 1024ULL, 128ULL * 1024ULL * 1024ULL);
    }

    void TearDown() override {
        cache_.reset();
        std::error_code ec;
        fs::remove_all(tempDir_, ec);
    }

    fs::path tempDir_;
    EphemeralModelManager modelManager_;
    std::shared_ptr<ObjectRemovalCache> cache_;
};

TEST_F(VideoObjectRemoverTest, RemovesSyntheticMovingObjectAndRestoresKnownBackground) {
    constexpr int kW = 320;
    constexpr int kH = 180;
    constexpr int kFrames = 24;
    const auto objCenterX = [](std::size_t f) { return 64.0 + 7.5 * static_cast<double>(f); };
    constexpr double kObjCenterY = 92.0;
    constexpr double kHalfSide = 15.0;

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < kFrames; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }

    const fs::path cleanPath = tempDir_ / "clean_bg.mkv";
    const fs::path dirtyPath = tempDir_ / "with_moving_obj.mkv";

    media::test::SyntheticVideoConfig cleanCfg;
    cleanCfg.width = kW;
    cleanCfg.height = kH;
    cleanCfg.timeBase = AVRational{1, 30};
    cleanCfg.nominalFps = AVRational{30, 1};
    cleanCfg.customLumaGenerator = [](std::size_t, int w, int h, std::uint8_t* yPlane, int stride) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                yPlane[y * stride + x] = structuredBgLuma(x, y);
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(cleanPath, cleanCfg, specs));

    media::test::SyntheticVideoConfig dirtyCfg = cleanCfg;
    dirtyCfg.customLumaGenerator = [&](std::size_t f, int w, int h, std::uint8_t* yPlane, int stride) {
        const double cx = objCenterX(f);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const double dx = x - cx;
                const double dy = y - kObjCenterY;
                yPlane[y * stride + x] = (std::abs(dx) <= kHalfSide && std::abs(dy) <= kHalfSide)
                                             ? unwantedObjectLuma(dx, dy)
                                             : structuredBgLuma(x, y);
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(dirtyPath, dirtyCfg, specs));

    const auto origSigBefore = core::captureMediaFileSignature(dirtyPath);
    ASSERT_GT(origSigBefore.first, 0U);

    // Mark the object ONLY on frame 0; the tracker follows it across all 24 frames!
    core::ObjectRemovalSettings settings;
    settings.enabled = true;
    settings.edgeBlend = 0.30f;
    core::ObjectMarkKeyframe mk0;
    mk0.sourcePts = core::RationalTime{0, core::kRate30};
    mk0.box = core::RectF{
        static_cast<float>((objCenterX(0) - kHalfSide - 4.0) / kW),
        static_cast<float>((kObjCenterY - kHalfSide - 4.0) / kH),
        static_cast<float>((2.0 * kHalfSide + 8.0) / kW),
        static_cast<float>((2.0 * kHalfSide + 8.0) / kH),
    };
    settings.marks.push_back(mk0);

    VideoObjectRemover remover(modelManager_, cache_);
    ObjectRemovalJobRequest req;
    req.sourceMediaPath = dirtyPath;
    req.sourceRange = core::TimeRange{
        core::RationalTime{0, core::kRate30},
        core::RationalTime{kFrames, core::kRate30}};
    req.settings = settings;
    req.maxWorkingHeight = 0;
    req.pieceFrameCount = 8;

    const auto runRes = remover.run(req);
    ASSERT_TRUE(runRes.hasValue()) << runRes.error().message;
    EXPECT_EQ(runRes->totalFrames, static_cast<std::size_t>(kFrames));
    EXPECT_FALSE(runRes->usedLamaModel);

    // Original video file on disk must NEVER be modified!
    EXPECT_EQ(core::captureMediaFileSignature(dirtyPath), origSigBefore);

    settings.track = runRes->resolvedTrack;
    const auto cleanFrames = decodeAllFrames(cleanPath, kFrames);
    const auto dirtyFrames = decodeAllFrames(dirtyPath, kFrames);
    ASSERT_EQ(cleanFrames.size(), static_cast<std::size_t>(kFrames));
    ASSERT_EQ(dirtyFrames.size(), static_cast<std::size_t>(kFrames));

    double totalBeforeMae = 0.0;
    double totalAfterMae = 0.0;
    for (int i = 0; i < kFrames; ++i) {
        const auto healed = cache_->applyCachedRemovalToFrame(
            settings, dirtyPath, dirtyFrames[static_cast<std::size_t>(i)], /*allowPreviewDraft=*/false);
        ASSERT_NE(healed, nullptr);

        const int x0 = static_cast<int>(std::lround(objCenterX(static_cast<std::size_t>(i)) - kHalfSide));
        const int y0 = static_cast<int>(std::lround(kObjCenterY - kHalfSide));
        const int x1 = static_cast<int>(std::lround(objCenterX(static_cast<std::size_t>(i)) + kHalfSide));
        const int y1 = static_cast<int>(std::lround(kObjCenterY + kHalfSide));

        totalBeforeMae += meanAbsLumaDiffInBox(*cleanFrames[static_cast<std::size_t>(i)],
                                               *dirtyFrames[static_cast<std::size_t>(i)],
                                               x0, y0, x1, y1);
        totalAfterMae += meanAbsLumaDiffInBox(*cleanFrames[static_cast<std::size_t>(i)],
                                              *healed,
                                              x0, y0, x1, y1);
    }

    const double meanBefore = totalBeforeMae / kFrames;
    const double meanAfter = totalAfterMae / kFrames;
    EXPECT_GT(meanBefore, 55.0);
    EXPECT_LT(meanAfter, 3.5) << "Expected hidden background to be accurately restored (before="
                              << meanBefore << ", after=" << meanAfter << ")";

    // Determinism check: a second run into a fresh cache produces identical pixels!
    auto cache2 = std::make_shared<ObjectRemovalCache>(
        tempDir_ / "cache_det", 32ULL * 1024ULL * 1024ULL, 128ULL * 1024ULL * 1024ULL);
    VideoObjectRemover remover2(modelManager_, cache2);
    const auto runRes2 = remover2.run(req);
    ASSERT_TRUE(runRes2.hasValue());
    core::ObjectRemovalSettings settings2 = settings;
    settings2.track = runRes2->resolvedTrack;
    for (int i = 0; i < kFrames; ++i) {
        const auto h1 = cache_->applyCachedRemovalToFrame(
            settings, dirtyPath, dirtyFrames[static_cast<std::size_t>(i)], false);
        const auto h2 = cache2->applyCachedRemovalToFrame(
            settings2, dirtyPath, dirtyFrames[static_cast<std::size_t>(i)], false);
        ASSERT_NE(h1, nullptr);
        ASSERT_NE(h2, nullptr);
        EXPECT_EQ(h1->planeY, h2->planeY);
        EXPECT_EQ(h1->planeUV, h2->planeUV);
    }
}

TEST_F(VideoObjectRemoverTest, MovingCameraWithBrightnessDriftAndLowFlicker) {
    constexpr int kW = 320;
    constexpr int kH = 180;
    constexpr int kFrames = 22;

    // Camera pans right + down with gradual exposure change, while an unwanted object moves fast
    // enough relative to the world (`10.5 px/frame`) that earlier/later frames genuinely uncover the
    // hidden background behind it.
    const auto camX = [](std::size_t f) { return 3.0 * static_cast<double>(f); };
    const auto camY = [](std::size_t f) { return 1.0 * static_cast<double>(f); };
    const auto camGain = [](std::size_t f) { return 0.90 + 0.009 * static_cast<double>(f); };
    const auto objScreenX = [](std::size_t f) { return 245.0 - 7.5 * static_cast<double>(f); };
    constexpr double kObjScreenY = 88.0;
    constexpr double kHalf = 11.0;

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < kFrames; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }

    const fs::path cleanCamPath = tempDir_ / "clean_cam.mkv";
    const fs::path dirtyCamPath = tempDir_ / "dirty_cam.mkv";

    media::test::SyntheticVideoConfig cleanCfg;
    cleanCfg.width = kW;
    cleanCfg.height = kH;
    cleanCfg.timeBase = AVRational{1, 30};
    cleanCfg.nominalFps = AVRational{30, 1};
    cleanCfg.customLumaGenerator = [&](std::size_t f, int w, int h, std::uint8_t* yPlane, int stride) {
        const double ox = camX(f);
        const double oy = camY(f);
        const double g = camGain(f);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                yPlane[y * stride + x] = structuredBgLuma(x + ox, y + oy, g);
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(cleanCamPath, cleanCfg, specs));

    media::test::SyntheticVideoConfig dirtyCfg = cleanCfg;
    dirtyCfg.customLumaGenerator = [&](std::size_t f, int w, int h, std::uint8_t* yPlane, int stride) {
        const double ox = camX(f);
        const double oy = camY(f);
        const double g = camGain(f);
        const double sx = objScreenX(f);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const double dx = x - sx;
                const double dy = y - kObjScreenY;
                yPlane[y * stride + x] = (std::abs(dx) <= kHalf && std::abs(dy) <= kHalf)
                                             ? unwantedObjectLuma(dx, dy)
                                             : structuredBgLuma(x + ox, y + oy, g);
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(dirtyCamPath, dirtyCfg, specs));

    core::ObjectRemovalSettings settings;
    settings.enabled = true;
    settings.edgeBlend = 0.35f;
    core::ObjectMarkKeyframe mk0;
    mk0.sourcePts = core::RationalTime{0, core::kRate30};
    mk0.box = core::RectF{
        static_cast<float>((objScreenX(0) - kHalf - 4.0) / kW),
        static_cast<float>((kObjScreenY - kHalf - 4.0) / kH),
        static_cast<float>((2.0 * kHalf + 8.0) / kW),
        static_cast<float>((2.0 * kHalf + 8.0) / kH),
    };
    settings.marks.push_back(mk0);

    VideoObjectRemover remover(modelManager_, cache_);
    ObjectRemovalJobRequest req;
    req.sourceMediaPath = dirtyCamPath;
    req.sourceRange = core::TimeRange{
        core::RationalTime{0, core::kRate30},
        core::RationalTime{kFrames, core::kRate30}};
    req.settings = settings;
    req.pieceFrameCount = 8;

    const auto runRes = remover.run(req);
    ASSERT_TRUE(runRes.hasValue()) << runRes.error().message;
    settings.track = runRes->resolvedTrack;

    const auto cleanFrames = decodeAllFrames(cleanCamPath, kFrames);
    const auto dirtyFrames = decodeAllFrames(dirtyCamPath, kFrames);
    ASSERT_EQ(cleanFrames.size(), static_cast<std::size_t>(kFrames));

    std::vector<std::shared_ptr<const media::VideoFrame>> healedFrames;
    double beforeSum = 0.0;
    double afterSum = 0.0;
    for (int i = 0; i < kFrames; ++i) {
        auto h = cache_->applyCachedRemovalToFrame(
            settings, dirtyCamPath, dirtyFrames[static_cast<std::size_t>(i)], false);
        ASSERT_NE(h, nullptr);
        const int x0 = static_cast<int>(std::lround(objScreenX(static_cast<std::size_t>(i)) - kHalf));
        const int y0 = static_cast<int>(std::lround(kObjScreenY - kHalf));
        const int x1 = static_cast<int>(std::lround(objScreenX(static_cast<std::size_t>(i)) + kHalf));
        const int y1 = static_cast<int>(std::lround(kObjScreenY + kHalf));
        beforeSum += meanAbsLumaDiffInBox(*cleanFrames[static_cast<std::size_t>(i)],
                                          *dirtyFrames[static_cast<std::size_t>(i)],
                                          x0, y0, x1, y1);
        afterSum += meanAbsLumaDiffInBox(*cleanFrames[static_cast<std::size_t>(i)], *h, x0, y0, x1, y1);
        healedFrames.push_back(std::move(h));
    }

    EXPECT_GT(beforeSum / kFrames, 50.0);
    EXPECT_LT(afterSum / kFrames, 6.0);

    // Measure temporal flicker in compensated world coordinates inside the healed patches:
    // consecutive frames warped by true camera step `(3, 1)` + exposure ratio should match tightly!
    double flickerSum = 0.0;
    int flickerPairs = 0;
    for (int i = 1; i < kFrames; ++i) {
        const auto& prev = *healedFrames[static_cast<std::size_t>(i - 1)];
        const auto& curr = *healedFrames[static_cast<std::size_t>(i)];
        const double expectedRatio = camGain(static_cast<std::size_t>(i)) /
                                     camGain(static_cast<std::size_t>(i - 1));
        const int x0 = static_cast<int>(std::lround(objScreenX(static_cast<std::size_t>(i)) - kHalf));
        const int y0 = static_cast<int>(std::lround(kObjScreenY - kHalf));
        const int x1 = static_cast<int>(std::lround(objScreenX(static_cast<std::size_t>(i)) + kHalf));
        const int y1 = static_cast<int>(std::lround(kObjScreenY + kHalf));

        double pairDiff = 0.0;
        int pairPx = 0;
        for (int y = std::max(0, y0); y < std::min(kH - 1, y1); ++y) {
            for (int x = std::max(0, x0); x < std::min(kW - 3, x1); ++x) {
                const double prevWarped =
                    prev.planeY[static_cast<std::size_t>(y + 1) * prev.strideY + (x + 3)] * expectedRatio;
                const double currVal = curr.planeY[static_cast<std::size_t>(y) * curr.strideY + x];
                pairDiff += std::abs(currVal - prevWarped);
                ++pairPx;
            }
        }
        if (pairPx > 0) {
            flickerSum += pairDiff / pairPx;
            ++flickerPairs;
        }
    }
    ASSERT_GT(flickerPairs, 0);
    EXPECT_LT(flickerSum / flickerPairs, 3.0) << "Temporal flicker between frames exceeded limit";
}

TEST_F(VideoObjectRemoverTest, NeverVisibleAreaFilledWithInpaintingAndSteadyAcrossFrames) {
    constexpr int kW = 240;
    constexpr int kH = 144;
    constexpr int kFrames = 12;

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < kFrames; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }

    const fs::path staticClean = tempDir_ / "static_clean.mkv";
    const fs::path staticDirty = tempDir_ / "static_dirty.mkv";

    media::test::SyntheticVideoConfig cleanCfg;
    cleanCfg.width = kW;
    cleanCfg.height = kH;
    cleanCfg.timeBase = AVRational{1, 30};
    cleanCfg.nominalFps = AVRational{30, 1};
    cleanCfg.customLumaGenerator = [](std::size_t, int w, int h, std::uint8_t* yPlane, int stride) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                yPlane[y * stride + x] =
                    static_cast<std::uint8_t>(96.0 + 18.0 * std::sin(x * 0.06) + 12.0 * std::cos(y * 0.07));
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(staticClean, cleanCfg, specs));

    // Unwanted object stays in the exact same spot on every frame (never visible in any frame!)
    media::test::SyntheticVideoConfig dirtyCfg = cleanCfg;
    dirtyCfg.customLumaGenerator = [](std::size_t, int w, int h, std::uint8_t* yPlane, int stride) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (x >= 108 && x <= 132 && y >= 60 && y <= 84) {
                    yPlane[y * stride + x] = 228;
                } else {
                    yPlane[y * stride + x] =
                        static_cast<std::uint8_t>(96.0 + 18.0 * std::sin(x * 0.06) + 12.0 * std::cos(y * 0.07));
                }
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(staticDirty, dirtyCfg, specs));

    core::ObjectRemovalSettings settings;
    settings.enabled = true;
    core::ObjectMarkKeyframe mk;
    mk.sourcePts = core::RationalTime{0, core::kRate30};
    mk.box = core::RectF{104.0f / kW, 56.0f / kH, 32.0f / kW, 32.0f / kH};
    settings.marks.push_back(mk);

    VideoObjectRemover remover(modelManager_, cache_);
    ObjectRemovalJobRequest req;
    req.sourceMediaPath = staticDirty;
    req.sourceRange = core::TimeRange{
        core::RationalTime{0, core::kRate30},
        core::RationalTime{kFrames, core::kRate30}};
    req.settings = settings;
    req.pieceFrameCount = 6;

    const auto res = remover.run(req);
    ASSERT_TRUE(res.hasValue()) << res.error().message;
    settings.track = res->resolvedTrack;

    const auto cleanFrames = decodeAllFrames(staticClean, kFrames);
    const auto dirtyFrames = decodeAllFrames(staticDirty, kFrames);

    std::vector<std::shared_ptr<const media::VideoFrame>> healed;
    for (int i = 0; i < kFrames; ++i) {
        auto h = cache_->applyCachedRemovalToFrame(
            settings, staticDirty, dirtyFrames[static_cast<std::size_t>(i)], false);
        ASSERT_NE(h, nullptr);
        const double before = meanAbsLumaDiffInBox(
            *cleanFrames[static_cast<std::size_t>(i)], *dirtyFrames[static_cast<std::size_t>(i)], 108, 60, 133, 85);
        const double after = meanAbsLumaDiffInBox(
            *cleanFrames[static_cast<std::size_t>(i)], *h, 108, 60, 133, 85);
        EXPECT_GT(before, 110.0);
        // Existing first-party PatchMatch fills the unseen 2D sine gradient within ~14 luma (~89% reduction).
        EXPECT_LT(after, 16.0);
        EXPECT_LT(after, before * 0.15);
        healed.push_back(std::move(h));
    }

    // Frame-to-frame flicker on a stationary scene must be near zero (< 0.8 out of 255)!
    double staticFlickerSum = 0.0;
    for (int i = 1; i < kFrames; ++i) {
        staticFlickerSum += meanAbsLumaDiffInBox(
            *healed[static_cast<std::size_t>(i - 1)],
            *healed[static_cast<std::size_t>(i)],
            104, 56, 136, 88);
    }
    EXPECT_LT(staticFlickerSum / (kFrames - 1), 0.8);
}

TEST_F(VideoObjectRemoverTest, CancelAndContinueResumesWithoutRedoingFinishedPieces) {
    constexpr int kW = 240;
    constexpr int kH = 144;
    constexpr int kFrames = 24;

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < kFrames; ++i) {
        specs.push_back({i, 1, 128, 128, 128, false});
    }
    const fs::path mediaPath = tempDir_ / "cancel_resume.mkv";
    media::test::SyntheticVideoConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.customLumaGenerator = [](std::size_t f, int w, int h, std::uint8_t* yPlane, int stride) {
        const double cx = 45.0 + 6.0 * static_cast<double>(f);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                yPlane[y * stride + x] =
                    (std::abs(x - cx) <= 12.0 && std::abs(y - 72.0) <= 12.0)
                        ? std::uint8_t{225}
                        : structuredBgLuma(x, y);
            }
        }
    };
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(mediaPath, cfg, specs));

    core::ObjectRemovalSettings settings;
    settings.enabled = true;
    core::ObjectMarkKeyframe mk;
    mk.sourcePts = core::RationalTime{0, core::kRate30};
    mk.box = core::RectF{30.0f / kW, 56.0f / kH, 30.0f / kW, 32.0f / kH};
    settings.marks.push_back(mk);

    const core::TimeRange span{
        core::RationalTime{0, core::kRate30},
        core::RationalTime{kFrames, core::kRate30}};

    VideoObjectRemover remover(modelManager_, cache_);
    const auto trackRes = remover.trackMarks(mediaPath, span, settings);
    ASSERT_TRUE(trackRes.hasValue());
    settings.track = trackRes.value();

    ObjectRemovalJobRequest req;
    req.sourceMediaPath = mediaPath;
    req.sourceRange = span;
    req.settings = settings;
    req.pieceFrameCount = 6; // 4 pieces of 6 frames

    std::stop_source cancelAfterFirstPiece;
    const auto firstRun = remover.run(
        req,
        [&](const ObjectRemovalProgress& p) {
            if (p.completedFrames >= 6) {
                cancelAfterFirstPiece.request_stop();
            }
        },
        cancelAfterFirstPiece.get_token());
    EXPECT_FALSE(firstRun.hasValue());
    EXPECT_EQ(firstRun.error().code, core::ErrorCode::Cancelled);

    const auto [srcSize, srcTicks] = core::captureMediaFileSignature(mediaPath);
    const std::string key =
        ObjectRemovalCache::computeCacheKey(mediaPath, srcSize, srcTicks, settings, 0);
    const auto partialCov = cache_->inspectCoverage(key, srcSize, srcTicks, span);
    EXPECT_TRUE(partialCov.exists);
    EXPECT_GE(partialCov.framesInRange, 6U);
    EXPECT_LT(partialCov.framesInRange, static_cast<std::size_t>(kFrames));
    EXPECT_FALSE(partialCov.coversRange);

    // Continue: resumes from saved `.cpor` checkpoint without redoing Piece 1!
    const auto resumedRun = remover.run(req);
    ASSERT_TRUE(resumedRun.hasValue()) << resumedRun.error().message;
    EXPECT_EQ(resumedRun->totalFrames, static_cast<std::size_t>(kFrames));
    EXPECT_EQ(resumedRun->resumedFromCacheFrames, partialCov.framesInRange);
    EXPECT_EQ(resumedRun->newlyProcessedFrames,
              static_cast<std::size_t>(kFrames) - partialCov.framesInRange);

    const auto fullCov = cache_->inspectCoverage(key, srcSize, srcTicks, span);
    EXPECT_TRUE(fullCov.coversRange);
}

TEST_F(VideoObjectRemoverTest, CacheKeySensitivityAndDiskLimitEvictionWithRebuild) {
    constexpr int kW = 192;
    constexpr int kH = 112;
    constexpr int kFrames = 10;

    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < kFrames; ++i) {
        specs.push_back({i, 1, 128, 128, 128, true});
    }
    const fs::path fileA = tempDir_ / "a.mkv";
    const fs::path fileB = tempDir_ / "b.mkv";
    media::test::SyntheticVideoConfig cfg;
    cfg.width = kW;
    cfg.height = kH;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(fileA, cfg, specs));
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(fileB, cfg, specs));

    core::ObjectRemovalSettings base;
    base.enabled = true;
    base.edgeBlend = 0.35f;
    core::ObjectMarkKeyframe mk;
    mk.sourcePts = core::RationalTime{0, core::kRate30};
    mk.box = core::RectF{0.25f, 0.25f, 0.20f, 0.25f};
    base.marks.push_back(mk);

    const std::string kBase = ObjectRemovalCache::computeCacheKey(fileA, 1000, 500, base, 0);
    EXPECT_EQ(kBase, ObjectRemovalCache::computeCacheKey(fileA, 1000, 500, base, 0));
    // Source file path
    EXPECT_NE(kBase, ObjectRemovalCache::computeCacheKey(fileB, 1000, 500, base, 0));
    // Timestamp / size
    EXPECT_NE(kBase, ObjectRemovalCache::computeCacheKey(fileA, 1001, 500, base, 0));
    EXPECT_NE(kBase, ObjectRemovalCache::computeCacheKey(fileA, 1000, 501, base, 0));
    // Settings (`edgeBlend`, `useLamaModel`, `maxWorkingHeight`)
    core::ObjectRemovalSettings diffBlend = base;
    diffBlend.edgeBlend = 0.70f;
    EXPECT_NE(kBase, ObjectRemovalCache::computeCacheKey(fileA, 1000, 500, diffBlend, 0));
    EXPECT_NE(kBase, ObjectRemovalCache::computeCacheKey(fileA, 1000, 500, base, 720));
    // Marks
    core::ObjectRemovalSettings diffMark = base;
    diffMark.marks[0].box = core::RectF{0.30f, 0.25f, 0.20f, 0.25f};
    EXPECT_NE(kBase, ObjectRemovalCache::computeCacheKey(fileA, 1000, 500, diffMark, 0));

    // Small disk cache limit evicts older `.cpor` files and allows clean rebuild on demand
    auto smallCache = std::make_shared<ObjectRemovalCache>(
        tempDir_ / "tiny_cache", 2ULL * 1024ULL * 1024ULL, 18ULL * 1024ULL);
    VideoObjectRemover remover(modelManager_, smallCache);

    const core::TimeRange span{
        core::RationalTime{0, core::kRate30},
        core::RationalTime{kFrames, core::kRate30}};
    const auto [sigSize, sigTicks] = core::captureMediaFileSignature(fileA);

    std::vector<core::ObjectRemovalSettings> variants;
    std::vector<std::string> keys;
    for (int v = 0; v < 5; ++v) {
        core::ObjectRemovalSettings s = base;
        s.edgeBlend = 0.15f * static_cast<float>(v + 1);
        s.marks[0].box = core::RectF{0.15f + 0.06f * static_cast<float>(v), 0.20f, 0.28f, 0.32f};
        ObjectRemovalJobRequest req;
        req.sourceMediaPath = fileA;
        req.sourceRange = span;
        req.settings = s;
        const auto r = remover.run(req);
        ASSERT_TRUE(r.hasValue());
        s.track = r->resolvedTrack;
        variants.push_back(s);
        keys.push_back(r->cacheKey);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    EXPECT_GT(smallCache->diskEvictionCount(), 0U);
    EXPECT_LE(smallCache->usedDiskBytes(), smallCache->maxDiskBytes());

    // First key was evicted; rebuilding it works cleanly!
    EXPECT_FALSE(smallCache->inspectCoverage(keys.front(), sigSize, sigTicks, span).coversRange);
    ObjectRemovalJobRequest rebuildReq;
    rebuildReq.sourceMediaPath = fileA;
    rebuildReq.sourceRange = span;
    rebuildReq.settings = variants.front();
    const auto rebuilt = remover.run(rebuildReq);
    ASSERT_TRUE(rebuilt.hasValue());
    EXPECT_TRUE(smallCache->inspectCoverage(rebuilt->cacheKey, sigSize, sigTicks, span).coversRange);
}

} // namespace
} // namespace cutpro::ai
