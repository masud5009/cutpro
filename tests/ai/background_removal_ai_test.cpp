#include "tiny_onnx_builder.h"
#include "../media/synthetic_media_builder.h"

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/ai/runtime/onnx_session_factory.h>
#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/ai/segmentation/matting_backend.h>
#include <cutpro/ai/segmentation/video_background_remover.h>
#include <cutpro/media/decode/video_frame.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace cutpro::ai {
namespace {

std::shared_ptr<media::VideoFrame> makeCenterBoxNv12Frame(std::uint32_t w,
                                                          std::uint32_t h,
                                                          core::RationalTime pts,
                                                          core::RationalTime dur) {
    auto vf = std::make_shared<media::VideoFrame>();
    vf->format = media::VideoPixelFormat::NV12;
    vf->width = w;
    vf->height = h;
    vf->strideY = w;
    vf->strideUV = w;
    vf->pts = pts;
    vf->duration = dur;
    vf->colorSpace = core::ColorSpace::bt709Limited();
    vf->planeY.assign(static_cast<std::size_t>(w) * h, 16U); // Limited black -> RGB 0.0
    vf->planeUV.assign(static_cast<std::size_t>(w) * (h / 2U), 128U);

    const std::uint32_t x0 = w / 4U;
    const std::uint32_t x1 = (w * 3U) / 4U;
    const std::uint32_t y0 = h / 4U;
    const std::uint32_t y1 = (h * 3U) / 4U;
    for (std::uint32_t y = y0; y < y1; ++y) {
        for (std::uint32_t x = x0; x < x1; ++x) {
            vf->planeY[static_cast<std::size_t>(y) * w + x] = 235U; // Limited white -> RGB 1.0
        }
    }
    return vf;
}

class BackgroundRemovalAiTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        tempDir_ = std::filesystem::temp_directory_path() / "cutpro_bg_ai_tests";
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
        std::filesystem::create_directories(tempDir_, ec);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    std::filesystem::path tempDir_;
};

TEST_F(BackgroundRemovalAiTestFixture,
       RealOnnxRuntimeDirectMlAndCpuFallbackPlusLicenseGuardAndZeroIdleRam) {
    const std::string ortVer = OnnxSessionFactory::onnxRuntimeVersionString();
    const auto providers = OnnxSessionFactory::availableExecutionProviders();
    ASSERT_FALSE(ortVer.empty());
    ASSERT_FALSE(providers.empty());

    std::string provJoined;
    for (std::size_t i = 0; i < providers.size(); ++i) {
        if (i > 0) provJoined += ", ";
        provJoined += providers[i];
    }

    // 1. Permissive License Guard: explicitly reject GPL `RVM` and non-commercial `RMBG-1.4`
    EXPECT_FALSE(
        OnnxSessionFactory::validatePermissiveModelFileName("C:/models/rvm_mobilenetv3_fp32.onnx")
            .hasValue());
    EXPECT_FALSE(
        OnnxSessionFactory::validatePermissiveModelFileName("C:/models/rmbg-1.4.onnx").hasValue());
    EXPECT_TRUE(OnnxSessionFactory::validatePermissiveModelFileName(
                    "C:/models/modnet_photographic_portrait_matting.onnx")
                    .hasValue());

    // 2. Write tiny ~140-byte programmatic `1x1 Conv` `.onnx` model
    const auto onnxPath = tempDir_ / "tiny_modnet_apache2.onnx";
    ASSERT_TRUE(test::writeTinyLumaConvOnnxModel(onnxPath));

    EphemeralModelManager modelMgr(tempDir_);
    EXPECT_FALSE(modelMgr.isLoaded());
    EXPECT_EQ(modelMgr.loadedBytes(), 0u);

    // 3. Verify `ExecutionProviderPreference::Auto` (DirectML GPU on AMD Radeon),
    //    `SimulateDmlFailureForTest` (DML -> CPU fallback), and `ForceCpu`!
    OnnxMattingBackend backend;
    auto runSingleFrame = [&](const std::filesystem::path& targetModelPath,
                              ExecutionProviderPreference pref,
                              std::shared_ptr<const AlphaMatteFrame>& outMatte,
                              bool& observedLoadedDuringInference) {
        bool sent = false;
        return backend.processStream(
            targetModelPath,
            pref,
            modelMgr,
            [&](std::stop_token) -> core::Result<std::shared_ptr<const media::VideoFrame>> {
                observedLoadedDuringInference = modelMgr.isLoaded() && modelMgr.loadedBytes() > 0;
                if (sent) {
                    return std::shared_ptr<const media::VideoFrame>{};
                }
                sent = true;
                return makeCenterBoxNv12Frame(
                    64, 64, core::RationalTime{0, core::kRate30}, core::RationalTime{1, core::kRate30});
            },
            [&](std::shared_ptr<const AlphaMatteFrame> mf, std::size_t) {
                outMatte = std::move(mf);
                return true;
            },
            540);
    };

    std::shared_ptr<const AlphaMatteFrame> autoMatte;
    bool loadedDuringAuto = false;
    const auto autoRes =
        runSingleFrame(onnxPath, ExecutionProviderPreference::Auto, autoMatte, loadedDuringAuto);
    ASSERT_TRUE(autoRes.hasValue()) << autoRes.error().message;
    EXPECT_TRUE(loadedDuringAuto);
    EXPECT_FALSE(modelMgr.isLoaded());
    EXPECT_EQ(modelMgr.loadedBytes(), 0u);

    std::cout << "[OnnxRuntime Info] Version=" << ortVer << " | Providers=[" << provJoined
              << "] | AutoSelectedProvider=" << autoRes->activeProvider
              << " (fellBackToCpu=" << (autoRes->fellBackToCpu ? "true" : "false") << ")\n";

    std::shared_ptr<const AlphaMatteFrame> fallbackMatte;
    bool loadedDuringFallback = false;
    const auto fbRes = runSingleFrame(onnxPath,
                                      ExecutionProviderPreference::SimulateDmlFailureForTest,
                                      fallbackMatte,
                                      loadedDuringFallback);
    ASSERT_TRUE(fbRes.hasValue()) << fbRes.error().message;
    EXPECT_TRUE(loadedDuringFallback);
    EXPECT_EQ(fbRes->activeProvider, "CPU");
    EXPECT_TRUE(fbRes->fellBackToCpu);
    EXPECT_FALSE(modelMgr.isLoaded());

    std::shared_ptr<const AlphaMatteFrame> cpuMatte;
    bool loadedDuringCpu = false;
    const auto cpuRes =
        runSingleFrame(onnxPath, ExecutionProviderPreference::ForceCpu, cpuMatte, loadedDuringCpu);
    ASSERT_TRUE(cpuRes.hasValue()) << cpuRes.error().message;
    EXPECT_EQ(cpuRes->activeProvider, "CPU");
    EXPECT_FALSE(cpuRes->fellBackToCpu);
    EXPECT_FALSE(modelMgr.isLoaded());

    // Center pixel `(32, 32)` = white foreground (`~255`), corner `(4, 4)` = black background (`0`)
    ASSERT_NE(autoMatte, nullptr);
    ASSERT_NE(fallbackMatte, nullptr);
    ASSERT_NE(cpuMatte, nullptr);
    EXPECT_GE(autoMatte->r8Pixels[32 * 64 + 32], 250);
    EXPECT_LE(autoMatte->r8Pixels[4 * 64 + 4], 3);
    EXPECT_NEAR(autoMatte->r8Pixels[32 * 64 + 32], cpuMatte->r8Pixels[32 * 64 + 32], 2);
    EXPECT_NEAR(fallbackMatte->r8Pixels[32 * 64 + 32], cpuMatte->r8Pixels[32 * 64 + 32], 2);

    // 4. Error path (corrupt `.onnx` file) & mid-stream cancellation both leave `0 MB` loaded!
    const auto corruptOnnx = tempDir_ / "corrupt_apache2.onnx";
    {
        std::ofstream bad(corruptOnnx, std::ios::binary);
        bad << "not_a_valid_protobuf";
    }
    std::shared_ptr<const AlphaMatteFrame> unusedMatte;
    bool loadedErr = false;
    EXPECT_FALSE(
        runSingleFrame(corruptOnnx, ExecutionProviderPreference::ForceCpu, unusedMatte, loadedErr)
            .hasValue());
    // Also test acquireSession directly on corrupt file:
    EXPECT_FALSE(
        OnnxSessionFactory::acquireSession(corruptOnnx, ExecutionProviderPreference::ForceCpu, modelMgr)
            .hasValue());
    EXPECT_FALSE(modelMgr.isLoaded());
    EXPECT_EQ(modelMgr.loadedBytes(), 0u);
    EXPECT_EQ(modelMgr.totalLoadsCompleted(), modelMgr.totalUnloadsCompleted());
}

TEST_F(BackgroundRemovalAiTestFixture,
       CpmtZlibCompressionVfrPtsLookupBoundedMemoryLruPlaybackThrottleAndCancelCleanup) {
    const auto cacheDir = tempDir_ / "matte_cache";
    // Tight 25 KB RAM cap: a single 128x128 R8 frame is 16,384 bytes -> max 1 frame fits in RAM!
    auto cache = std::make_shared<AlphaMatteCache>(cacheDir, 25000U, 60000ULL);

    // 1. Build 12 VFR `128x128` R8 center-silhouette frames (`196,608` raw bytes total)
    const std::int64_t vfrPtsMs[12] = {0, 40, 73, 120, 155, 210, 260, 300, 350, 410, 465, 520};
    const std::int64_t vfrDurMs[12] = {40, 33, 47, 35, 55, 50, 40, 50, 60, 55, 55, 40};
    const core::Rational msRate{1000, 1};

    std::vector<std::shared_ptr<const AlphaMatteFrame>> vfrFrames;
    for (int i = 0; i < 12; ++i) {
        auto f = std::make_shared<AlphaMatteFrame>();
        f->width = 128;
        f->height = 128;
        f->strideBytes = 128;
        f->pts = core::RationalTime{vfrPtsMs[i], msRate};
        f->duration = core::RationalTime{vfrDurMs[i], msRate};
        f->r8Pixels.assign(128U * 128U, 0U);
        const std::uint8_t fgVal = static_cast<std::uint8_t>(180 + i * 5);
        for (std::uint32_t y = 24; y < 104; ++y) {
            for (std::uint32_t x = 32; x < 96; ++x) {
                f->r8Pixels[y * 128U + x] = fgVal;
            }
        }
        vfrFrames.push_back(std::move(f));
    }

    const auto cpmtPath = cache->cacheFilePathForKey("vfr_key_1");
    const auto saveRes = cache->saveMatteFile(
        cpmtPath,
        "vfr_key_1",
        "modnet-apache2",
        12345ULL,
        67890LL,
        core::TimeRange{core::RationalTime{0, msRate}, core::RationalTime{560, msRate}},
        vfrFrames);
    ASSERT_TRUE(saveRes.hasValue()) << saveRes.error().message;

    const double ratioPct = 100.0 * static_cast<double>(saveRes->fileDiskBytes) /
                            static_cast<double>(saveRes->totalUncompressedBytes);
    std::cout << "[CPMT Compression] Raw R8=" << saveRes->totalUncompressedBytes
              << " B -> Compressed .cpmt=" << saveRes->fileDiskBytes << " B (" << ratioPct
              << "% of raw)\n";
    EXPECT_LT(saveRes->fileDiskBytes * 4ULL, saveRes->totalUncompressedBytes); // < 25% of raw R8!

    // 2. VFR PTS lookup + strict `usedMemoryBytes() <= maxMemoryBytes()` LRU enforcement
    const auto fAt50ms =
        cache->lookupFrame("vfr_key_1", cpmtPath, core::RationalTime{50, msRate}); // inside [40, 73) -> idx 1
    ASSERT_NE(fAt50ms, nullptr);
    EXPECT_EQ(fAt50ms->r8Pixels[64 * 128 + 64], static_cast<std::uint8_t>(180 + 1 * 5));
    EXPECT_LE(cache->usedMemoryBytes(), cache->maxMemoryBytes());

    const auto fAt225ms =
        cache->lookupFrame("vfr_key_1", cpmtPath, core::RationalTime{225, msRate}); // inside [210, 260) -> idx 5
    ASSERT_NE(fAt225ms, nullptr);
    EXPECT_EQ(fAt225ms->r8Pixels[64 * 128 + 64], static_cast<std::uint8_t>(180 + 5 * 5));
    EXPECT_LE(cache->usedMemoryBytes(), cache->maxMemoryBytes());
    EXPECT_EQ(cache->cachedFrameCount(), 1u);
    EXPECT_GE(cache->memoryEvictionCount(), 1u);

    // 3. End-to-end `VideoBackgroundRemover` with real ONNX Runtime + playback pause + cancel cleanup
    const auto onnxPath = tempDir_ / "remover_apache2.onnx";
    ASSERT_TRUE(test::writeTinyLumaConvOnnxModel(onnxPath));

    media::test::SyntheticVideoConfig vcfg;
    vcfg.width = 160;
    vcfg.height = 120;
    vcfg.timeBase = AVRational{1, 30};
    vcfg.nominalFps = AVRational{30, 1};
    std::vector<media::test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 18; ++i) {
        specs.push_back({i, 1, 210, 128, 128, true});
    }
    const auto videoPath = tempDir_ / "subject_clip.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(videoPath, vcfg, specs));

    EphemeralModelManager mgr(tempDir_);
    auto removerCache = std::make_shared<AlphaMatteCache>(tempDir_ / "remover_cache");
    VideoBackgroundRemover remover(mgr, removerCache);

    // Pause throttling check (`setPlaybackActive(true)` -> observes `pausedForPlayback` -> resume!)
    remover.setPlaybackActive(true);
    std::atomic<bool> sawPaused{false};
    std::atomic<bool> doneFlag{false};
    core::Result<MatteJobResult> asyncOut = core::Err(core::ErrorCode::InternalError, "uninit");

    MatteJobRequest req;
    req.sourceMediaPath = videoPath;
    req.sourceRange = core::TimeRange{core::RationalTime{0, core::kRate30},
                                      core::RationalTime{18, core::kRate30}};
    req.modelId = "modnet-apache2";
    req.modelPath = onnxPath;
    req.providerPreference = ExecutionProviderPreference::Auto;

    ASSERT_TRUE(remover.startAsync(
        req,
        [&](const MatteJobProgress& p) {
            if (p.pausedForPlayback) {
                sawPaused.store(true, std::memory_order_release);
            }
        },
        [&](core::Result<MatteJobResult> r) {
            asyncOut = std::move(r);
            doneFlag.store(true, std::memory_order_release);
        }));

    const auto pauseDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!sawPaused.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < pauseDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(sawPaused.load());

    // Resume playback -> job finishes cleanly and unloads ONNX session immediately!
    remover.setPlaybackActive(false);
    remover.waitForIdle();
    ASSERT_TRUE(doneFlag.load());
    ASSERT_TRUE(asyncOut.hasValue()) << asyncOut.error().message;
    EXPECT_EQ(asyncOut->frameCount, 18u);
    EXPECT_FALSE(mgr.isLoaded());
    EXPECT_EQ(mgr.loadedBytes(), 0u);

    // Second run with identical parameters hits `.cpmt` disk cache instantaneously!
    const auto cachedRun = remover.run(req);
    ASSERT_TRUE(cachedRun.hasValue());
    EXPECT_TRUE(cachedRun->reusedExistingDiskCache);

    // 4. Cancellation mid-run leaves ZERO `.tmp.*` files and `0 MB` loaded AI RAM!
    struct SlowBlockingBackend final : public IMattingBackend {
        std::atomic<bool> started{false};
        core::Result<MattingSessionStats> processStream(
            const std::filesystem::path&,
            ExecutionProviderPreference,
            EphemeralModelManager& m,
            const NextFramePullFn& pull,
            const MatteProducedFn&,
            std::uint32_t,
            std::stop_token st) override {
            struct DummySession { int x = 1; };
            auto lease = m.acquireCustomModel<DummySession>(
                16ULL * 1024ULL * 1024ULL,
                []() -> core::Result<DummySession*> { return new DummySession{}; },
                [](DummySession* p) noexcept { delete p; });
            (void)pull(st);
            started.store(true, std::memory_order_release);
            while (!st.stop_requested()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return core::Err(core::ErrorCode::Cancelled, "Cancelled");
        }
    };

    auto slowBackend = std::make_shared<SlowBlockingBackend>();
    const auto cancelCacheDir = tempDir_ / "cancel_cache";
    auto cancelCache = std::make_shared<AlphaMatteCache>(cancelCacheDir);
    VideoBackgroundRemover cancelRemover(mgr, cancelCache, slowBackend);

    MatteJobRequest cancelReq = req;
    cancelReq.modelId = "u2netp-apache2";
    ASSERT_TRUE(cancelRemover.startAsync(cancelReq, {}, [](core::Result<MatteJobResult>) {}));
    while (!slowBackend->started.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    cancelRemover.cancelAsync();
    cancelRemover.waitForIdle();
    EXPECT_FALSE(mgr.isLoaded());
    EXPECT_EQ(mgr.loadedBytes(), 0u);

    for (const auto& entry : std::filesystem::directory_iterator(cancelCacheDir)) {
        EXPECT_EQ(entry.path().filename().string().find(".tmp."), std::string::npos);
    }
}

} // namespace
} // namespace cutpro::ai
