#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/media/proxy/media_source_resolver.h>
#include <cutpro/media/proxy/proxy_disk_cache.h>
#include <cutpro/media/proxy/proxy_generator.h>

#include "synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::media {
namespace {

class ProxyWorkflowTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> counter{1};
        const auto suffix = std::to_string(counter.fetch_add(1)) + "_" +
                            std::to_string(
                                std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path() / ("cutpro_step15_proxy_tests_" + suffix);
        sourceDir_ = tempDir_ / u8"sources_メディア";
        cacheDir_ = tempDir_ / u8"proxy_cache_キャッシュ";
        std::filesystem::create_directories(sourceDir_);
        std::filesystem::create_directories(cacheDir_);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    [[nodiscard]] static std::size_t countTempFilesIn(const std::filesystem::path& dir) {
        std::error_code ec;
        std::size_t count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec) {
                break;
            }
            const auto u8name = entry.path().filename().u8string();
            const std::string name(u8name.begin(), u8name.end());
            if (name.find(".tmp.") != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] static std::tuple<int, int, int> sampleNv12NormalizedUV(const VideoFrame& frame,
                                                                          double u,
                                                                          double v) {
        const auto px = static_cast<std::size_t>(
            std::clamp(u * static_cast<double>(frame.width), 0.0, static_cast<double>(frame.width - 1)));
        const auto py = static_cast<std::size_t>(
            std::clamp(v * static_cast<double>(frame.height), 0.0, static_cast<double>(frame.height - 1)));

        const int luma = frame.planeY[py * frame.strideY + px];
        const std::size_t uvRow = py / 2;
        const std::size_t uvCol = (px / 2) * 2;
        const int cb = frame.planeUV[uvRow * frame.strideUV + uvCol];
        const int cr = frame.planeUV[uvRow * frame.strideUV + uvCol + 1];
        return {luma, cb, cr};
    }

    std::filesystem::path tempDir_;
    std::filesystem::path sourceDir_;
    std::filesystem::path cacheDir_;
};

TEST_F(ProxyWorkflowTestFixture, Transcodes1080pWithAudioMetadataShortGopSeekAndNormalizedEquivalence) {
    // Build a 1920x1080 VFR clip with stereo audio, BT.709 color space, 90-deg rotation,
    // and 4 distinct spatial quadrants per frame so both normalized (u,v) coordinates and VFR
    // timestamps are verified end-to-end.
    test::SyntheticVideoConfig cfg;
    cfg.width = 1920;
    cfg.height = 1080;
    cfg.timeBase = AVRational{1, 1000};
    cfg.nominalFps = AVRational{30, 1};
    cfg.primaries = AVCOL_PRI_BT709;
    cfg.transfer = AVCOL_TRC_BT709;
    cfg.matrix = AVCOL_SPC_BT709;
    cfg.range = AVCOL_RANGE_MPEG;
    cfg.rotationDegrees = 90;
    cfg.includeStereoAudio = true;
    cfg.audioSampleRate = 48000;
    cfg.totalAudioSamples = 24000; // 500 ms

    const std::vector<test::SyntheticFrameSpec> vfrFrames = {
        {0, 60, 50, 90, 160, true},     // [0, 60ms)
        {60, 160, 90, 140, 110, true},  // [60, 220ms) - long VFR hold
        {220, 80, 130, 100, 170, true}, // [220, 300ms)
        {300, 200, 70, 170, 95, true},  // [300, 500ms)
    };

    const std::filesystem::path srcPath = sourceDir_ / u8"uhd_source_テスト.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(srcPath, cfg, vfrFrames));

    auto diskCache = std::make_shared<ProxyDiskCache>(cacheDir_, 256ULL * 1024ULL * 1024ULL);
    ProxyGenerator generator(diskCache);

    double lastProgress = 0.0;
    const auto res = generator.generateBlocking(
        core::AssetId{"asset_1080p_vfr"},
        srcPath,
        ProxyJobOptions{},
        [&](std::uint64_t, double p) { lastProgress = p; });
    ASSERT_TRUE(res.hasValue()) << res.error().message;

    const ProxyJobResult& job = res.value();
    EXPECT_FALSE(job.skippedNotNeeded);
    EXPECT_FALSE(job.reusedExistingCache);
    EXPECT_EQ(job.width, 960u);
    EXPECT_EQ(job.height, 540u);
    EXPECT_EQ(job.encodedFrames, 4u);
    EXPECT_DOUBLE_EQ(lastProgress, 1.0);
    EXPECT_TRUE(std::filesystem::exists(job.proxyPath));
    EXPECT_EQ(countTempFilesIn(cacheDir_), 0u);

    const double fps =
        (job.elapsedMs > 0.0) ? (static_cast<double>(job.encodedFrames) * 1000.0 / job.elapsedMs) : 0.0;
    std::cout << "[Proxy Benchmark] 1920x1080 -> " << job.width << "x" << job.height
              << " | videoEncoder=" << job.videoEncoderName
              << " | audioCodec=" << job.audioCodecName
              << " | frames=" << job.encodedFrames
              << " | elapsedMs=" << job.elapsedMs
              << " (" << fps << " fps)\n";

    // Also run a 30-frame 1280x720 clip to report steady-state multi-frame transcode speed
    test::SyntheticVideoConfig speedCfg;
    speedCfg.width = 1280;
    speedCfg.height = 720;
    speedCfg.timeBase = AVRational{1, 30};
    speedCfg.nominalFps = AVRational{30, 1};
    std::vector<test::SyntheticFrameSpec> cfr30;
    for (int i = 0; i < 30; ++i) {
        cfr30.push_back({i, 1, static_cast<std::uint8_t>(40 + (i * 5) % 150), 120, 140, false});
    }
    const std::filesystem::path speedSrc = sourceDir_ / "speed_720p_30f.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(speedSrc, speedCfg, cfr30));
    const auto speedRes = generator.generateBlocking(core::AssetId{"asset_speed"}, speedSrc);
    ASSERT_TRUE(speedRes.hasValue()) << speedRes.error().message;
    const double steadyFps = (speedRes->elapsedMs > 0.0)
                                 ? (static_cast<double>(speedRes->encodedFrames) * 1000.0 / speedRes->elapsedMs)
                                 : 0.0;
    std::cout << "[Proxy Benchmark Steady] 1280x720 (30 frames) -> "
              << speedRes->width << "x" << speedRes->height
              << " | videoEncoder=" << speedRes->videoEncoderName
              << " | elapsedMs=" << speedRes->elapsedMs
              << " (" << steadyFps << " fps)\n";

    // Re-probe the 1080p -> 540p proxy and verify dimensions, duration, ColorSpace, rotation, and audio
    const auto srcProbe = MediaProber::probeFile(srcPath, core::AssetId{"orig"});
    const auto proxyProbe = MediaProber::probeFile(job.proxyPath, core::AssetId{"proxy"});
    ASSERT_TRUE(srcProbe.hasValue());
    ASSERT_TRUE(proxyProbe.hasValue()) << proxyProbe.error().message;

    const core::MediaAsset& srcAsset = srcProbe->asset;
    const core::MediaAsset& proxyAsset = proxyProbe->asset;

    ASSERT_TRUE(proxyAsset.video.has_value());
    EXPECT_EQ(proxyAsset.video->width, 960u);
    EXPECT_EQ(proxyAsset.video->height, 540u);
    EXPECT_EQ(proxyAsset.video->colorSpace, core::ColorSpace::bt709Limited());
    EXPECT_EQ(proxyAsset.video->rotationDegrees, 90);
    ASSERT_TRUE(proxyAsset.audio.has_value());
    EXPECT_EQ(proxyAsset.audio->sampleRate, 48000u);
    EXPECT_EQ(proxyAsset.audio->channels, 2u);
    EXPECT_NEAR(proxyAsset.duration.toSecondsDouble(), srcAsset.duration.toSecondsDouble(), 0.08);

    // Normalized (u, v) visual + VFR timestamp equivalence check across all 4 quadrants!
    auto origDec = VideoDecoder::open(srcPath, VideoDecoderOptions{HwAccelMode::ForceSoftware, true});
    auto proxyDec = VideoDecoder::open(job.proxyPath, VideoDecoderOptions{HwAccelMode::Auto, true});
    ASSERT_TRUE(origDec.hasValue());
    ASSERT_TRUE(proxyDec.hasValue());

    const core::Rational ms{1000, 1};
    const std::int64_t queryTimesMs[] = {250, 25, 400, 140}; // Non-sequential backward & forward seeks!
    const std::pair<double, double> quadrantCenters[] = {
        {0.25, 0.25}, {0.75, 0.25}, {0.25, 0.75}, {0.75, 0.75}};

    for (const std::int64_t tMs : queryTimesMs) {
        const core::RationalTime queryPts{tMs, ms};
        const auto origFrame = origDec.value()->decodeFrameAt(queryPts);
        const auto proxyFrame = proxyDec.value()->decodeFrameAt(queryPts);
        ASSERT_TRUE(origFrame.hasValue()) << "orig decode failed at " << tMs;
        ASSERT_TRUE(proxyFrame.hasValue()) << "proxy decode failed at " << tMs;

        for (const auto& [u, v] : quadrantCenters) {
            const auto [oY, oU, oV] = sampleNv12NormalizedUV(*origFrame.value(), u, v);
            const auto [pY, pU, pV] = sampleNv12NormalizedUV(*proxyFrame.value(), u, v);
            EXPECT_NEAR(pY, oY, 8) << "Luma mismatch at t=" << tMs << "ms uv=(" << u << "," << v << ")";
            EXPECT_NEAR(pU, oU, 8) << "Cb mismatch at t=" << tMs << "ms uv=(" << u << "," << v << ")";
            EXPECT_NEAR(pV, oV, 8) << "Cr mismatch at t=" << tMs << "ms uv=(" << u << "," << v << ")";
        }
    }
}

TEST_F(ProxyWorkflowTestFixture, NeverUpscalesLowResSourcesAndSupportsSkipOption) {
    EXPECT_EQ(ProxyGenerator::computeTargetDimensions(1920, 1080, 540), (std::pair{960u, 540u}));
    EXPECT_EQ(ProxyGenerator::computeTargetDimensions(3840, 2160, 540), (std::pair{960u, 540u}));
    EXPECT_EQ(ProxyGenerator::computeTargetDimensions(1080, 1920, 540), (std::pair{304u, 540u}));
    EXPECT_EQ(ProxyGenerator::computeTargetDimensions(480, 360, 540), (std::pair{480u, 360u}));

    test::SyntheticVideoConfig smallCfg;
    smallCfg.width = 480;
    smallCfg.height = 360;
    smallCfg.timeBase = AVRational{1, 30};
    smallCfg.nominalFps = AVRational{30, 1};
    const std::vector<test::SyntheticFrameSpec> frames = {{0, 1, 90, 128, 128}, {1, 1, 140, 128, 128}};
    const std::filesystem::path smallPath = sourceDir_ / "small_360p.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(smallPath, smallCfg, frames));

    auto diskCache = std::make_shared<ProxyDiskCache>(cacheDir_);
    ProxyGenerator generator(diskCache);

    // 1. When skipIfAtOrBelowTargetHeight == true, skips cleanly without generating file
    ProxyJobOptions skipOpts;
    skipOpts.skipIfAtOrBelowTargetHeight = true;
    const auto skipped = generator.generateBlocking(core::AssetId{"small_skip"}, smallPath, skipOpts);
    ASSERT_TRUE(skipped.hasValue());
    EXPECT_TRUE(skipped->skippedNotNeeded);
    EXPECT_TRUE(skipped->proxyPath.empty());
    EXPECT_EQ(skipped->width, 480u);
    EXPECT_EQ(skipped->height, 360u);

    // 2. When forced to transcode (e.g. for short-GOP scrubbing), keeps 480x360 without upscaling!
    ProxyJobOptions keepOpts;
    keepOpts.skipIfAtOrBelowTargetHeight = false;
    const auto generated = generator.generateBlocking(core::AssetId{"small_keep"}, smallPath, keepOpts);
    ASSERT_TRUE(generated.hasValue()) << generated.error().message;
    EXPECT_FALSE(generated->skippedNotNeeded);
    EXPECT_EQ(generated->width, 480u);
    EXPECT_EQ(generated->height, 360u);
}

TEST_F(ProxyWorkflowTestFixture, CancellationAndPlaybackThrottlingLeaveZeroOrphanedTempFiles) {
    test::SyntheticVideoConfig cfg;
    cfg.width = 1280;
    cfg.height = 720;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};

    std::vector<test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 40; ++i) {
        frames.push_back({i, 1, static_cast<std::uint8_t>(50 + (i % 120)), 128, 128});
    }
    const std::filesystem::path clipA = sourceDir_ / "cancel_clip.mkv";
    const std::filesystem::path clipB = sourceDir_ / "throttle_clip.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(clipA, cfg, frames));
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(clipB, cfg, frames));

    auto diskCache = std::make_shared<ProxyDiskCache>(cacheDir_);
    ProxyGenerator generator(diskCache);

    // 1. Mid-transcode cancellation via stop_source triggered inside progress callback
    std::stop_source cancelSrc;
    int progressCallbacks = 0;
    const auto cancelled = generator.generateBlocking(
        core::AssetId{"cancel_midway"},
        clipA,
        ProxyJobOptions{},
        [&](std::uint64_t, double) {
            if (++progressCallbacks == 2) {
                cancelSrc.request_stop();
            }
        },
        cancelSrc.get_token());

    EXPECT_FALSE(cancelled.hasValue());
    EXPECT_EQ(countTempFilesIn(cacheDir_), 0u);
    EXPECT_EQ(diskCache->entryCount(), 0u);

    // 2. Playback-aware throttling: pause background worker while playback is active, then resume
    generator.setPlaybackActive(true);
    EXPECT_TRUE(generator.isPlaybackActive());

    std::atomic<bool> completedFlag{false};
    std::promise<core::Result<ProxyJobResult>> donePromise;
    auto doneFuture = donePromise.get_future();

    (void)generator.enqueueJob(
        core::AssetId{"throttled_job"},
        clipB,
        ProxyJobOptions{},
        {},
        [&](std::uint64_t, core::Result<ProxyJobResult> r) {
            completedFlag.store(true, std::memory_order_release);
            donePromise.set_value(std::move(r));
        });

    // Wait up to 2s for worker to hit playback pause barrier
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!generator.isWorkerPausedForPlayback() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_TRUE(generator.isWorkerPausedForPlayback());
    EXPECT_GE(generator.playbackPauseCount(), 1u);
    EXPECT_FALSE(completedFlag.load(std::memory_order_acquire));

    // Resume after playback stops -> job finishes cleanly!
    generator.setPlaybackActive(false);
    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    const auto throttledRes = doneFuture.get();
    ASSERT_TRUE(throttledRes.hasValue()) << throttledRes.error().message;
    EXPECT_TRUE(std::filesystem::exists(throttledRes->proxyPath));
    EXPECT_EQ(countTempFilesIn(cacheDir_), 0u);
}

TEST_F(ProxyWorkflowTestFixture, DiskCacheStartupCleanupQuotaLruPinningAndStaleInvalidation) {
    // Plant an orphaned .tmp file before constructing ProxyDiskCache
    const std::filesystem::path orphanTmp = cacheDir_ / "px_orphan1234.mp4.tmp.7";
    {
        std::ofstream out(orphanTmp, std::ios::binary);
        out << "interrupted_temp_payload";
    }
    ASSERT_TRUE(std::filesystem::exists(orphanTmp));

    auto diskCache = std::make_shared<ProxyDiskCache>(cacheDir_, 100ULL * 1024ULL * 1024ULL);
    EXPECT_FALSE(std::filesystem::exists(orphanTmp));
    EXPECT_EQ(countTempFilesIn(cacheDir_), 0u);

    // Create 3 synthetic clips and transcode proxies
    test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    const std::vector<test::SyntheticFrameSpec> frames = {
        {0, 1, 60, 128, 128}, {1, 1, 100, 128, 128}, {2, 1, 160, 128, 128}, {3, 1, 200, 128, 128}};

    std::filesystem::path srcs[3];
    for (int i = 0; i < 3; ++i) {
        srcs[i] = sourceDir_ / ("quota_src_" + std::to_string(i) + ".mkv");
        ASSERT_TRUE(test::writeSyntheticFfv1Mkv(srcs[i], cfg, frames));
    }

    ProxyGenerator generator(diskCache);
    const auto p0 = generator.generateBlocking(core::AssetId{"q0"}, srcs[0]);
    const auto p1 = generator.generateBlocking(core::AssetId{"q1"}, srcs[1]);
    ASSERT_TRUE(p0.hasValue());
    ASSERT_TRUE(p1.hasValue());

    const std::uint64_t twoFilesBytes = diskCache->usedDiskBytes();
    ASSERT_GT(twoFilesBytes, 0u);

    // Pin p0 (oldest!), then set quota so only ~2 files fit and generate p2:
    // p0 MUST be protected because it is pinned, so p1 (unpinned LRU) is evicted!
    ASSERT_TRUE(diskCache->pin(p0->cacheKey));
    EXPECT_EQ(diskCache->pinnedEntryCount(), 1u);

    // Tighten quota so p0 + p2 fit, forcing p1 out
    diskCache->setMaxDiskBytes(twoFilesBytes + 256);
    const auto p2 = generator.generateBlocking(core::AssetId{"q2"}, srcs[2]);
    ASSERT_TRUE(p2.hasValue()) << p2.error().message;

    EXPECT_LE(diskCache->usedDiskBytes(), diskCache->maxDiskBytes());
    EXPECT_GE(diskCache->evictionCount(), 1u);
    EXPECT_TRUE(std::filesystem::exists(p0->proxyPath));  // Pinned -> protected!
    EXPECT_FALSE(std::filesystem::exists(p1->proxyPath)); // Unpinned LRU -> evicted!
    EXPECT_TRUE(std::filesystem::exists(p2->proxyPath));

    // Unpin p0 and shrink quota to fit only 1 file -> p0 is now evicted cleanly!
    const auto p2Bytes = std::filesystem::file_size(p2->proxyPath);
    ASSERT_TRUE(diskCache->unpin(p0->cacheKey));
    diskCache->setMaxDiskBytes(p2Bytes + 64);
    EXPECT_LE(diskCache->usedDiskBytes(), diskCache->maxDiskBytes());
    EXPECT_FALSE(std::filesystem::exists(p0->proxyPath));
    EXPECT_TRUE(std::filesystem::exists(p2->proxyPath));

    // Stale proxy invalidation when source file changes on disk (size / mtime modified)
    ASSERT_TRUE(diskCache->lookupValidProxy(srcs[2]).has_value());
    {
        std::ofstream appendStream(srcs[2], std::ios::binary | std::ios::app);
        appendStream << "modified_trailing_bytes";
    }
    EXPECT_FALSE(diskCache->lookupValidProxy(srcs[2]).has_value());
    EXPECT_GE(diskCache->staleInvalidationCount(), 1u);
    EXPECT_FALSE(std::filesystem::exists(p2->proxyPath)); // Stale file automatically purged!
}

TEST_F(ProxyWorkflowTestFixture, MediaSourceResolverEnforcesPreviewVsExportAndStaleFallback) {
    test::SyntheticVideoConfig cfg;
    cfg.width = 1280;
    cfg.height = 720;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    const std::vector<test::SyntheticFrameSpec> frames = {{0, 1, 90, 128, 128}, {1, 1, 150, 128, 128}};
    const std::filesystem::path srcPath = sourceDir_ / "resolver_720p.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(srcPath, cfg, frames));

    auto diskCache = std::make_shared<ProxyDiskCache>(cacheDir_);
    ProxyGenerator generator(diskCache);
    const auto proxyJob = generator.generateBlocking(core::AssetId{"res_asset"}, srcPath);
    ASSERT_TRUE(proxyJob.hasValue()) << proxyJob.error().message;

    auto probedRes = MediaProber::probeFile(srcPath, core::AssetId{"res_asset"});
    ASSERT_TRUE(probedRes.hasValue());
    core::MediaAsset asset = std::move(probedRes->asset);
    asset.proxy.proxyPath = proxyJob->proxyPath;
    asset.proxy.status = core::ProxyStatus::Ready;
    asset.proxy.width = proxyJob->width;   // 960
    asset.proxy.height = proxyJob->height; // 540

    MediaSourceResolver resolver(diskCache);

    // 1. Preview + proxiesEnabled == true + Ready -> resolves to 960x540 proxy (scale 0.75)
    const ResolvedMediaSource previewProxy = resolver.resolve(asset, ResolveMode::Preview, true);
    EXPECT_TRUE(previewProxy.isProxy);
    EXPECT_EQ(previewProxy.streamVariantTag, "proxy");
    EXPECT_EQ(previewProxy.path, proxyJob->proxyPath);
    EXPECT_EQ(previewProxy.width, 960u);
    EXPECT_EQ(previewProxy.height, 540u);
    EXPECT_DOUBLE_EQ(previewProxy.normalizedScaleX, 0.75);
    EXPECT_DOUBLE_EQ(previewProxy.normalizedScaleY, 0.75);

    // 2. Export mode ALWAYS resolves to original 1280x720 media even when proxiesEnabled == true!
    const ResolvedMediaSource exportOrig = resolver.resolve(asset, ResolveMode::Export, true);
    EXPECT_FALSE(exportOrig.isProxy);
    EXPECT_EQ(exportOrig.streamVariantTag, "original");
    EXPECT_EQ(exportOrig.path, srcPath);
    EXPECT_EQ(exportOrig.width, 1280u);
    EXPECT_EQ(exportOrig.height, 720u);
    EXPECT_DOUBLE_EQ(exportOrig.normalizedScaleX, 1.0);
    EXPECT_DOUBLE_EQ(exportOrig.normalizedScaleY, 1.0);

    // 3. Preview + proxiesEnabled == false -> resolves to original
    const ResolvedMediaSource previewDisabled = resolver.resolve(asset, ResolveMode::Preview, false);
    EXPECT_FALSE(previewDisabled.isProxy);
    EXPECT_EQ(previewDisabled.path, srcPath);

    // 4. Preview when proxy status is Generating -> resolves to original
    core::MediaAsset generatingAsset = asset;
    generatingAsset.proxy.status = core::ProxyStatus::Generating;
    EXPECT_FALSE(resolver.resolve(generatingAsset, ResolveMode::Preview, true).isProxy);

    // 5. Preview when source file is modified on disk (stale proxy!) -> falls back to original
    {
        std::ofstream appendStream(srcPath, std::ios::binary | std::ios::app);
        appendStream << "source_changed";
    }
    const ResolvedMediaSource staleFallback = resolver.resolve(asset, ResolveMode::Preview, true);
    EXPECT_FALSE(staleFallback.isProxy);
    EXPECT_EQ(staleFallback.streamVariantTag, "original");
    EXPECT_EQ(staleFallback.path, srcPath);
}

} // namespace
} // namespace cutpro::media
