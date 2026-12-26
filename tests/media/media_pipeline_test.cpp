#include <cutpro/core/model/clip.h>
#include <cutpro/media/cache/frame_cache.h>
#include <cutpro/media/cache/thumbnail_cache.h>
#include <cutpro/media/cache/waveform_peak_builder.h>
#include <cutpro/media/decode/decoder_pool.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/media/proxy/proxy_disk_cache.h>

#include "synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <stop_token>
#include <thread>
#include <vector>

namespace {

using namespace cutpro;
using namespace cutpro::media;

class MediaPipelineTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        tempDir_ = std::filesystem::temp_directory_path() / u8"cutpro_step14_media_tests_テスト";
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

TEST_F(MediaPipelineTestFixture, ProbesCfrVfrColorSpaceRotationAudioAndUtf8Path) {
    // 1. CFR 30fps Audio+Video clip (BT.2020 PQ Full, 90-degree rotation)
    test::SyntheticVideoConfig cfrCfg;
    cfrCfg.width = 320;
    cfrCfg.height = 180;
    cfrCfg.timeBase = AVRational{1, 30};
    cfrCfg.nominalFps = AVRational{30, 1};
    cfrCfg.primaries = AVCOL_PRI_BT2020;
    cfrCfg.transfer = AVCOL_TRC_SMPTE2084;
    cfrCfg.matrix = AVCOL_SPC_BT2020_NCL;
    cfrCfg.range = AVCOL_RANGE_JPEG;
    cfrCfg.rotationDegrees = 90;
    cfrCfg.includeStereoAudio = true;
    cfrCfg.audioSampleRate = 48000;
    cfrCfg.totalAudioSamples = 24000; // 0.5s

    std::vector<test::SyntheticFrameSpec> cfrFrames;
    for (int i = 0; i < 15; ++i) {
        cfrFrames.push_back(test::SyntheticFrameSpec{i, 1, static_cast<std::uint8_t>(40 + i * 5), 110, 140});
    }

    const std::filesystem::path cfrPath = tempDir_ / u8"cfr_hdr_av_日本語.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(cfrPath, cfrCfg, cfrFrames));

    const auto cfrProbe = MediaProber::probeFile(cfrPath, core::AssetId{"cfr_asset"});
    ASSERT_TRUE(cfrProbe.hasValue()) << cfrProbe.error().message;
    const core::MediaAsset& cfrAsset = cfrProbe->asset;
    EXPECT_EQ(cfrAsset.id, core::AssetId{"cfr_asset"});
    EXPECT_EQ(cfrAsset.kind, core::MediaKind::VideoAudio);
    ASSERT_TRUE(cfrAsset.video.has_value());
    EXPECT_EQ(cfrAsset.video->width, 320u);
    EXPECT_EQ(cfrAsset.video->height, 180u);
    EXPECT_FALSE(cfrAsset.video->isVfr);
    EXPECT_EQ(cfrAsset.video->colorSpace.primaries, core::ColorPrimaries::BT2020);
    EXPECT_EQ(cfrAsset.video->colorSpace.transfer, core::TransferCharacteristics::PQ);
    EXPECT_EQ(cfrAsset.video->colorSpace.range, core::ColorRange::Full);
    EXPECT_TRUE(cfrAsset.video->rotationDegrees == 90 || cfrAsset.video->rotationDegrees == 270);
    ASSERT_TRUE(cfrAsset.audio.has_value());
    EXPECT_EQ(cfrAsset.audio->sampleRate, 48000u);
    EXPECT_EQ(cfrAsset.audio->channels, 2u);
    EXPECT_NEAR(cfrAsset.duration.toSecondsDouble(), 0.5, 0.05);

    // 2. True VFR clip (PTS deltas alternate 33ms, 120ms, 40ms, 210ms, 33ms, ...)
    test::SyntheticVideoConfig vfrCfg;
    vfrCfg.width = 160;
    vfrCfg.height = 120;
    vfrCfg.timeBase = AVRational{1, 1000};
    vfrCfg.nominalFps = AVRational{30, 1};
    vfrCfg.primaries = AVCOL_PRI_SMPTE170M;
    vfrCfg.matrix = AVCOL_SPC_SMPTE170M;

    const std::vector<std::int64_t> vfrDeltas = {33, 120, 40, 210, 33, 160, 50, 190};
    std::vector<test::SyntheticFrameSpec> vfrFrames;
    std::int64_t runningPts = 0;
    for (std::size_t i = 0; i < vfrDeltas.size(); ++i) {
        vfrFrames.push_back(test::SyntheticFrameSpec{
            runningPts,
            vfrDeltas[i],
            static_cast<std::uint8_t>(25 + i * 24),
            static_cast<std::uint8_t>(80 + i * 10),
            static_cast<std::uint8_t>(200 - i * 12),
        });
        runningPts += vfrDeltas[i];
    }

    const std::filesystem::path vfrPath = tempDir_ / u8"phone_vfr_বাংলা.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(vfrPath, vfrCfg, vfrFrames));

    const auto vfrProbe = MediaProber::probeFile(vfrPath);
    ASSERT_TRUE(vfrProbe.hasValue()) << vfrProbe.error().message;
    ASSERT_TRUE(vfrProbe->asset.video.has_value());
    EXPECT_TRUE(vfrProbe->asset.video->isVfr);
    EXPECT_EQ(vfrProbe->asset.video->colorSpace.primaries, core::ColorPrimaries::BT601);
}

TEST_F(MediaPipelineTestFixture, FrameAccuratePtsSeekOnCfrAndVfrPlusStopTokenCancellation) {
    // VFR timeline (in ms):
    // Frame 0: [0,   40)   Y=30,  U=90,  V=200
    // Frame 1: [40,  200)  Y=70,  U=110, V=180  <-- long 160ms VFR hold!
    // Frame 2: [200, 240)  Y=110, U=130, V=160
    // Frame 3: [240, 520)  Y=150, U=150, V=140  <-- long 280ms VFR hold!
    // Frame 4: [520, 560)  Y=190, U=170, V=120
    // Frame 5: [560, 600)  Y=220, U=190, V=100
    test::SyntheticVideoConfig vfrCfg;
    vfrCfg.width = 128;
    vfrCfg.height = 96;
    vfrCfg.timeBase = AVRational{1, 1000};
    vfrCfg.nominalFps = AVRational{25, 1};

    const std::vector<test::SyntheticFrameSpec> specs = {
        {0, 40, 30, 90, 200},
        {40, 160, 70, 110, 180},
        {200, 40, 110, 130, 160},
        {240, 280, 150, 150, 140},
        {520, 40, 190, 170, 120},
        {560, 40, 220, 190, 100},
    };

    const std::filesystem::path vfrPath = tempDir_ / "vfr_seek_accuracy.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(vfrPath, vfrCfg, specs));

    auto decRes = VideoDecoder::open(vfrPath);
    ASSERT_TRUE(decRes.hasValue()) << decRes.error().message;
    VideoDecoder& decoder = *decRes.value();

    const core::Rational msRate{1000, 1};

    auto expectFrameAtMs = [&](std::int64_t queryMs, std::size_t expectedIndex) {
        const auto fRes = decoder.decodeFrameAt(core::RationalTime{queryMs, msRate});
        ASSERT_TRUE(fRes.hasValue()) << fRes.error().message;
        const VideoFrame& f = *fRes.value();
        EXPECT_EQ(f.format, VideoPixelFormat::NV12);
        EXPECT_EQ(f.byteSize(), static_cast<std::size_t>(128 * 96 * 3 / 2));
        EXPECT_EQ(f.pts, core::RationalTime(specs[expectedIndex].ptsTicks, msRate));
        // Center pixel luma & interleaved UV check
        const std::uint8_t sampleY = f.planeY[(48 * f.strideY) + 64];
        const std::uint8_t sampleU = f.planeUV[(24 * f.strideUV) + 64];
        const std::uint8_t sampleV = f.planeUV[(24 * f.strideUV) + 65];
        EXPECT_NEAR(sampleY, specs[expectedIndex].y, 2) << "Mismatch at queryMs=" << queryMs;
        EXPECT_NEAR(sampleU, specs[expectedIndex].u, 2) << "Mismatch at queryMs=" << queryMs;
        EXPECT_NEAR(sampleV, specs[expectedIndex].v, 2) << "Mismatch at queryMs=" << queryMs;
    };

    // 1. Sequential forward decode across VFR intervals should NOT re-seek!
    expectFrameAtMs(15, 0);
    const std::uint64_t initialSeeks = decoder.seekCount();
    // Note: at 160ms, naive `frameIndex = 0.160 * 25 = 4` would falsely return Frame 4,
    // whereas true PTS lookup returns Frame 1 ([40ms, 200ms))!
    expectFrameAtMs(160, 1);
    expectFrameAtMs(210, 2);
    expectFrameAtMs(450, 3);
    expectFrameAtMs(530, 4);
    EXPECT_EQ(decoder.seekCount(), initialSeeks); // Zero extra seeks during sequential forward play!

    // 2. Random backward and forward scrubbing
    expectFrameAtMs(95, 1);
    expectFrameAtMs(580, 5);
    expectFrameAtMs(0, 0);
    expectFrameAtMs(350, 3);

    // 3. Cancelled stop_token returns clean InvalidState error immediately
    std::stop_source cancelSrc;
    cancelSrc.request_stop();
    const auto cancelled = decoder.decodeFrameAt(core::RationalTime{200, msRate}, cancelSrc.get_token());
    ASSERT_FALSE(cancelled.hasValue());
    EXPECT_EQ(cancelled.error().code, core::ErrorCode::InvalidState);
}

TEST_F(MediaPipelineTestFixture, HardwareAccelProbingAndOpenPlusRuntimeSoftwareFallback) {
    const std::filesystem::path h264Path = tempDir_ / "hw_test_h264.mp4";
    ASSERT_TRUE(test::writeSyntheticH264Mp4(h264Path, 320, 240, 24));

    const HwAccelMode modesToProbe[] = {
        HwAccelMode::ForceD3D11VA,
        HwAccelMode::ForceQSV,
        HwAccelMode::ForceAMF,
        HwAccelMode::ForceSoftware,
    };
    const char* modeNames[] = {"ForceD3D11VA", "ForceQSV", "ForceAMF", "ForceSoftware"};

    for (std::size_t i = 0; i < 4; ++i) {
        VideoDecoderOptions strictOpts;
        strictOpts.hwMode = modesToProbe[i];
        strictOpts.allowSoftwareFallback = false;

        auto dec = VideoDecoder::open(h264Path, strictOpts);
        if (dec.hasValue()) {
            auto fr = dec.value()->decodeFrameAt(core::RationalTime{0, core::kRate30});
            std::cout << "[HW Probe Strict] " << modeNames[i] << " -> OPENED ("
                      << toString(dec.value()->activeBackend()) << "), first frame decode: "
                      << (fr.hasValue() ? "SUCCESS" : "FAILED")
                      << (fr.hasValue() && fr.value()->usedHardwareDecode ? " [HW Surface]" : " [SW Surface]")
                      << "\n";
        } else {
            std::cout << "[HW Probe Strict] " << modeNames[i]
                      << " -> UNAVAILABLE (" << dec.error().message << ")\n";
        }
    }

    // 1. Auto mode must succeed and produce valid NV12 frame
    auto autoDec = VideoDecoder::open(h264Path, VideoDecoderOptions{HwAccelMode::Auto, true});
    ASSERT_TRUE(autoDec.hasValue()) << autoDec.error().message;
    auto autoFrame = autoDec.value()->decodeFrameAt(core::RationalTime{5, core::kRate30});
    ASSERT_TRUE(autoFrame.hasValue()) << autoFrame.error().message;
    EXPECT_EQ(autoFrame.value()->format, VideoPixelFormat::NV12);
    std::cout << "[HW Probe Auto] Selected backend: "
              << toString(autoFrame.value()->backend) << "\n";

    // 2. Open-time fallback: ForceQSV with allowSoftwareFallback = true on non-Intel/any host
    VideoDecoderOptions qsvWithFallback;
    qsvWithFallback.hwMode = HwAccelMode::ForceQSV;
    qsvWithFallback.allowSoftwareFallback = true;
    auto qsvDec = VideoDecoder::open(h264Path, qsvWithFallback);
    ASSERT_TRUE(qsvDec.hasValue()) << qsvDec.error().message;
    auto qsvFrame = qsvDec.value()->decodeFrameAt(core::RationalTime{3, core::kRate30});
    ASSERT_TRUE(qsvFrame.hasValue()) << qsvFrame.error().message;
    EXPECT_EQ(qsvFrame.value()->format, VideoPixelFormat::NV12);

    // 3. Runtime HW frame-transfer failure -> automatic software fallback & frame recovery
    VideoDecoderOptions runtimeFaultOpts;
    runtimeFaultOpts.hwMode = HwAccelMode::Auto;
    runtimeFaultOpts.allowSoftwareFallback = true;
    runtimeFaultOpts.simulateRuntimeHwTransferFailure = true;
    auto faultDec = VideoDecoder::open(h264Path, runtimeFaultOpts);
    ASSERT_TRUE(faultDec.hasValue());
    const bool startedAsHw = (faultDec.value()->activeBackend() != ActiveDecodeBackend::Software);
    auto recoveredFrame = faultDec.value()->decodeFrameAt(core::RationalTime{4, core::kRate30});
    ASSERT_TRUE(recoveredFrame.hasValue()) << recoveredFrame.error().message;
    EXPECT_EQ(recoveredFrame.value()->backend, ActiveDecodeBackend::Software);
    if (startedAsHw) {
        EXPECT_GE(faultDec.value()->fallbackCount(), 1u);
    }
}

TEST_F(MediaPipelineTestFixture, DecoderPoolEvictsLruHandlesAndReusesSequentialDecoders) {
    test::SyntheticVideoConfig cfg;
    cfg.width = 96;
    cfg.height = 64;
    cfg.timeBase = AVRational{1, 30};
    std::vector<test::SyntheticFrameSpec> frames = {{0, 1, 50, 128, 128}, {1, 1, 100, 128, 128}, {2, 1, 150, 128, 128}};

    std::vector<std::filesystem::path> files;
    for (int i = 0; i < 4; ++i) {
        const auto p = tempDir_ / ("pool_clip_" + std::to_string(i) + ".mkv");
        ASSERT_TRUE(test::writeSyntheticFfv1Mkv(p, cfg, frames));
        files.push_back(p);
    }

    DecoderPool pool(/*maxOpenDecoders=*/2);
    for (int i = 0; i < 4; ++i) {
        const auto res = pool.decodeFrame(files[static_cast<std::size_t>(i)], core::RationalTime{0, core::kRate30});
        ASSERT_TRUE(res.hasValue()) << res.error().message;
        EXPECT_LE(pool.totalOpenDecoderCount(), 2u);
    }
    EXPECT_EQ(pool.idleDecoderCount(), 2u);
    EXPECT_GE(pool.evictionCount(), 2u);

    // Decoding the next frame of the most recent file hits the pooled decoder!
    const auto reuseRes = pool.decodeFrame(files[3], core::RationalTime{1, core::kRate30});
    ASSERT_TRUE(reuseRes.hasValue());
    EXPECT_GE(pool.reuseHitCount(), 1u);
}

TEST_F(MediaPipelineTestFixture, DecoderPoolClearDiscardsInFlightDecodersInsteadOfRepooling) {
    test::SyntheticVideoConfig cfg;
    cfg.width = 160;
    cfg.height = 120;
    cfg.timeBase = AVRational{1, 30};
    std::vector<test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 60; ++i) {
        frames.push_back({i, 1, static_cast<uint8_t>(40 + (i % 180)), 128, 128});
    }
    const auto clipPath = tempDir_ / "pool_clear_inflight.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(clipPath, cfg, frames));

    DecoderPool pool(/*maxOpenDecoders=*/4);
    bool observedInFlightClear = false;
    for (int attempt = 0; attempt < 20 && !observedInFlightClear; ++attempt) {
        std::stop_source stopSource;
        std::atomic<bool> done{false};
        std::thread worker([&]() {
            (void)pool.decodeRange(clipPath,
                                   core::RationalTime{0, core::kRate30},
                                   core::RationalTime{59, core::kRate30},
                                   60,
                                   {},
                                   stopSource.get_token());
            done.store(true, std::memory_order_release);
        });

        while (!done.load(std::memory_order_acquire)) {
            if (pool.activeLeaseCount() > 0) {
                pool.clear();
                observedInFlightClear = true;
                stopSource.request_stop();
                break;
            }
            std::this_thread::yield();
        }
        worker.join();
    }

    EXPECT_TRUE(observedInFlightClear);
    pool.clear();
    EXPECT_EQ(pool.activeLeaseCount(), 0u);
    EXPECT_EQ(pool.idleDecoderCount(), 0u);
    std::error_code ec;
    EXPECT_TRUE(std::filesystem::remove(clipPath, ec)) << ec.message();
}

TEST_F(MediaPipelineTestFixture, FrameCacheEnforcesStrictByteCapLruVfrLookupAndConcurrency) {
    auto makeSyntheticNv12 = [](std::int64_t ptsMs, std::int64_t durMs, std::uint32_t w, std::uint32_t h) {
        auto f = std::make_shared<VideoFrame>();
        f->format = VideoPixelFormat::NV12;
        f->width = w;
        f->height = h;
        f->strideY = w;
        f->strideUV = w;
        f->planeY.assign(static_cast<std::size_t>(w) * h, 100);
        f->planeUV.assign(static_cast<std::size_t>(w) * (h / 2), 128);
        f->pts = core::RationalTime{ptsMs, core::Rational{1000, 1}};
        f->duration = core::RationalTime{durMs, core::Rational{1000, 1}};
        return f;
    };

    // Each 100x100 NV12 frame = 10,000 + 5,000 = 15,000 bytes. Cap at 35,000 bytes (fits at most 2 frames!).
    FrameCache cache(/*maxBytes=*/35000);
    const core::AssetId assetId{"asset_vfr_cache"};
    const core::Rational ms{1000, 1};

    ASSERT_TRUE(cache.putFrame(assetId, makeSyntheticNv12(0, 40, 100, 100)));
    ASSERT_TRUE(cache.putFrame(assetId, makeSyntheticNv12(40, 160, 100, 100))); // VFR [40, 200)
    EXPECT_EQ(cache.frameCount(), 2u);
    EXPECT_EQ(cache.usedBytes(), 30000u);

    // Touch frame at pts=0 (via VFR range query at 25ms) so pts=0 becomes MRU and pts=40 becomes LRU!
    ASSERT_NE(cache.getFrameAt(assetId, core::RationalTime{25, ms}), nullptr);
    ASSERT_NE(cache.getFrameAt(assetId, core::RationalTime{150, ms}), nullptr); // Now pts=40 is MRU, pts=0 is LRU!

    // Insert 3rd frame at pts=200 -> must evict pts=0 (LRU) and stay <= 35,000 bytes
    ASSERT_TRUE(cache.putFrame(assetId, makeSyntheticNv12(200, 50, 100, 100)));
    EXPECT_LE(cache.usedBytes(), cache.maxBytes());
    EXPECT_EQ(cache.frameCount(), 2u);
    EXPECT_EQ(cache.getFrameAt(assetId, core::RationalTime{10, ms}), nullptr);  // pts=0 was evicted!
    EXPECT_NE(cache.getFrameAt(assetId, core::RationalTime{175, ms}), nullptr); // pts=40 [40,200) still resident!

    // Oversized single frame (200x200 NV12 = 60,000 bytes > 35,000 maxBytes) is rejected without evicting resident frames!
    EXPECT_FALSE(cache.putFrame(assetId, makeSyntheticNv12(300, 40, 200, 200)));
    EXPECT_EQ(cache.rejectedOversizedCount(), 1u);
    EXPECT_EQ(cache.frameCount(), 2u);
    EXPECT_LE(cache.usedBytes(), cache.maxBytes());

    // Multi-threaded concurrent put/get stress check
    std::atomic<bool> capViolated{false};
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&, t]() {
            for (int i = 0; i < 60; ++i) {
                (void)cache.putFrame(assetId, makeSyntheticNv12((t * 1000) + i * 30, 30, 100, 100));
                (void)cache.getFrameAt(assetId, core::RationalTime{(t * 1000) + i * 30 + 10, ms});
                if (cache.usedBytes() > cache.maxBytes()) {
                    capViolated.store(true, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& w : workers) {
        w.join();
    }
    EXPECT_FALSE(capViolated.load());
    EXPECT_LE(cache.usedBytes(), cache.maxBytes());
}

TEST_F(MediaPipelineTestFixture, ThumbnailExtractionAndWaveformPeakFileRoundTrip) {
    test::SyntheticVideoConfig cfg;
    cfg.width = 320;
    cfg.height = 180;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.includeStereoAudio = true;
    cfg.audioSampleRate = 48000;
    cfg.totalAudioSamples = 4096;

    const std::vector<test::SyntheticFrameSpec> frames = {
        {0, 1, 200, 128, 128},
        {1, 1, 60, 128, 128},
    };
    const std::filesystem::path clipPath = tempDir_ / "thumb_and_wave.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(clipPath, cfg, frames));

    // 1. Background async ThumbnailCache extraction + stop_token / request cancellation
    std::stop_source preCancelled;
    preCancelled.request_stop();
    const auto cancelledDirect = ThumbnailCache::extractThumbnail(
        clipPath, core::RationalTime{0, core::kRate30}, 80, 45, preCancelled.get_token());
    EXPECT_FALSE(cancelledDirect.hasValue());

    ThumbnailCache thumbCache(/*maxBytes=*/1024 * 1024);
    for (int warm = 0; warm < 3; ++warm) {
        (void)thumbCache.requestAsync(
            core::AssetId{"asset_busy_" + std::to_string(warm)},
            clipPath,
            core::RationalTime{0, core::kRate30},
            80,
            45,
            {});
    }
    std::atomic<int> cancelledCallbackCalls{0};
    const auto cancelId = thumbCache.requestAsync(
        core::AssetId{"asset_cancel"},
        clipPath,
        core::RationalTime{1, core::kRate30},
        80,
        45,
        [&](std::uint64_t, core::Result<std::shared_ptr<const ThumbnailImage>>) {
            cancelledCallbackCalls.fetch_add(1);
        });
    thumbCache.cancelRequest(cancelId);

    std::promise<core::Result<std::shared_ptr<const ThumbnailImage>>> prom;
    auto fut = prom.get_future();

    (void)thumbCache.requestAsync(
        core::AssetId{"asset_tw"},
        clipPath,
        core::RationalTime{0, core::kRate30},
        80,
        45,
        [&](std::uint64_t, core::Result<std::shared_ptr<const ThumbnailImage>> res) {
            prom.set_value(std::move(res));
        });

    ASSERT_EQ(fut.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const auto thumbRes = fut.get();
    ASSERT_TRUE(thumbRes.hasValue()) << thumbRes.error().message;
    EXPECT_EQ(thumbRes.value()->width, 80u);
    EXPECT_EQ(thumbRes.value()->height, 45u);
    EXPECT_EQ(thumbRes.value()->byteSize(), 80u * 45u * 4u);
    EXPECT_GT(thumbCache.usedBytes(), 0u);
    EXPECT_EQ(cancelledCallbackCalls.load(), 0);

    // 2. WaveformPeakBuilder accuracy & .pkf binary cache round-trip
    // Remember: synthetic audio has 0.5 sine + +0.90 / -0.85 impulse at samples 1200..1201 on Ch0 (bucket 2 for 512 spb),
    // and 0.25 sine on Ch1!
    const auto peaksRes = WaveformPeakBuilder::buildFromMediaFile(clipPath, /*samplesPerBucket=*/512);
    ASSERT_TRUE(peaksRes.hasValue()) << peaksRes.error().message;
    const WaveformPeaks& peaks = peaksRes.value();

    EXPECT_EQ(peaks.sampleRate, 48000u);
    EXPECT_EQ(peaks.channels, 2u);
    ASSERT_GE(peaks.bucketCount(), 8u);

    // Bucket 0 on Ch0: ~0.5 sine
    EXPECT_NEAR(peaks.channelPeaks[0][0].maxSample, 0.5f, 0.03f);
    EXPECT_NEAR(peaks.channelPeaks[0][0].minSample, -0.5f, 0.03f);
    // Bucket 2 (samples 1024..1535) on Ch0: captures +0.90 / -0.85 impulse!
    EXPECT_NEAR(peaks.channelPeaks[0][2].maxSample, 0.90f, 0.02f);
    EXPECT_NEAR(peaks.channelPeaks[0][2].minSample, -0.85f, 0.02f);
    // Bucket 0 on Ch1: ~0.25 sine
    EXPECT_NEAR(peaks.channelPeaks[1][0].maxSample, 0.25f, 0.03f);

    // Save & reload .pkf cache file
    const std::filesystem::path pkfPath = tempDir_ / u8"peaks_キャッシュ.pkf";
    ASSERT_TRUE(WaveformPeakBuilder::savePeakFile(peaks, pkfPath));

    const auto reloaded = WaveformPeakBuilder::loadPeakFile(pkfPath);
    ASSERT_TRUE(reloaded.hasValue()) << reloaded.error().message;
    EXPECT_EQ(reloaded.value(), peaks);
}

TEST_F(MediaPipelineTestFixture, ReverseGopWindowDecodeAndFreezeFrameHoldAccuracy) {
    // 1. Build a 20-frame clip where frame `i` (`0..19`) has unique luma `Y = 30 + i * 9`
    test::SyntheticVideoConfig cfg;
    cfg.width = 160;
    cfg.height = 120;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};

    std::vector<test::SyntheticFrameSpec> specs;
    for (int i = 0; i < 20; ++i) {
        specs.push_back(test::SyntheticFrameSpec{
            i, 1, static_cast<std::uint8_t>(30 + i * 9), 128, 128});
    }
    const auto mkvPath = tempDir_ / "indexed_20f.mkv";
    ASSERT_TRUE(test::writeSyntheticFfv1Mkv(mkvPath, cfg, specs));

    // Also build a 24-frame inter-frame H.264 MP4 (`gop_size = 12`) to verify real multi-frame GOP batching!
    const auto h264Path = tempDir_ / "gop12_24f.mp4";
    ASSERT_TRUE(test::writeSyntheticH264Mp4(h264Path, 320, 240, 24));

    // Verify `ProxyProfile::reverseScrub540p()` short-GOP profile metadata
    const auto revProf = ProxyProfile::reverseScrub540p();
    EXPECT_EQ(revProf.gopSize, 4u);
    EXPECT_EQ(revProf.maxBFrames, 0u);

    // 2. Step backwards `19 -> 18 -> ... -> 0` on `indexed_20f.mkv` using bounded `FrameCache`
    //    (`maxBytes = 2 MB`, holds > 60 `160x120` NV12 frames) and verify exact reverse luma sequence!
    FrameCache cache(2ULL * 1024ULL * 1024ULL);
    DecoderPool pool(4);
    VideoDecoderOptions decOpts;
    decOpts.hwMode = HwAccelMode::Auto;

    core::Clip revClip;
    revClip.id = core::ClipId{"c_rev"};
    revClip.source = core::MediaClipSource{core::AssetId{"asset_idx"}};
    revClip.timelineStart = core::RationalTime{0, core::kRate30};
    revClip.duration = core::RationalTime{20, core::kRate30};
    revClip.sourceIn = core::RationalTime{0, core::kRate30};
    revClip.timeRemap.mode = core::TimeRemapMode::Constant;
    revClip.timeRemap.rate = 1.0;
    revClip.timeRemap.reverse = true;

    for (int tlFrame = 0; tlFrame < 20; ++tlFrame) {
        // At timeline frame `tlFrame`, `mapToSourceTime` for `reverse = true` yields `(20 - tlFrame)`
        // (clamp max sample query inside `[0..19]` frame window: `tlFrame + 0.5` frame center -> `19 - tlFrame`!)
        const core::RationalTime sampleCenter{tlFrame * 2 + 1, core::Rational{60, 1}};
        const core::RationalTime srcPts = revClip.mapToSourceTime(sampleCenter);
        const int expectedSrcIndex = 19 - tlFrame;

        const auto fRes = pool.decodeCachedFrame(cache,
                                                 core::AssetId{"asset_idx"},
                                                 mkvPath,
                                                 "original",
                                                 srcPts,
                                                 /*reversePlaybackHint=*/true,
                                                 decOpts,
                                                 {},
                                                 core::RationalTime{10, core::kRate30},
                                                 12);
        ASSERT_TRUE(fRes.hasValue()) << fRes.error().message;
        const int expectedY = 30 + expectedSrcIndex * 9;
        EXPECT_NEAR(static_cast<int>(fRes.value()->planeY[0]), expectedY, 2)
            << "tlFrame=" << tlFrame << " expectedSrcIndex=" << expectedSrcIndex;
        EXPECT_LE(cache.usedBytes(), cache.maxBytes());
    }
    // 20 reverse frames with a 10-frame GOP window only missed twice (`tlFrame=0` and `tlFrame=10`) -> 18/20 cache hits!
    EXPECT_GE(cache.hitCount(), 17u);

    // Verify 24-frame H.264 `gop_size = 12` reverse walk hits `FrameCache` across inter-frame GOPs too
    FrameCache h264Cache(8ULL * 1024ULL * 1024ULL);
    for (int f = 23; f >= 0; --f) {
        const auto res = pool.decodeCachedFrame(h264Cache,
                                                core::AssetId{"asset_h264"},
                                                h264Path,
                                                "original",
                                                core::RationalTime{f, core::kRate30},
                                                /*reversePlaybackHint=*/true,
                                                decOpts);
        ASSERT_TRUE(res.hasValue()) << res.error().message;
        EXPECT_LE(h264Cache.usedBytes(), h264Cache.maxBytes());
    }
    EXPECT_GE(h264Cache.hitCount(), 22u);

    // 3. Freeze-frame hold: `TimeRemapMode::FreezeFrame` at frame 7 (`Y = 30 + 63 = 93`) returns
    //    identical frame across the entire 3.0s (`90`-frame) hold!
    core::Clip freezeClip;
    freezeClip.id = core::ClipId{"c_freeze"};
    freezeClip.duration = core::RationalTime{90, core::kRate30};
    freezeClip.sourceIn = core::RationalTime{7, core::kRate30};
    freezeClip.timeRemap.mode = core::TimeRemapMode::FreezeFrame;
    freezeClip.timeRemap.freezeFrame = true;
    freezeClip.timeRemap.rate = 0.0;
    freezeClip.timeRemap.frozenSourceTime = core::RationalTime{7, core::kRate30};

    const VideoFrame* firstFrozenPtr = nullptr;
    for (int holdF : {0, 15, 45, 75, 89}) {
        const core::RationalTime srcPts =
            freezeClip.mapToSourceTime(core::RationalTime{holdF, core::kRate30});
        const auto fRes = pool.decodeCachedFrame(cache,
                                                 core::AssetId{"asset_idx"},
                                                 mkvPath,
                                                 "original",
                                                 srcPts,
                                                 /*reversePlaybackHint=*/false,
                                                 decOpts);
        ASSERT_TRUE(fRes.hasValue());
        if (firstFrozenPtr == nullptr) {
            firstFrozenPtr = fRes.value().get();
        } else {
            EXPECT_EQ(fRes.value().get(), firstFrozenPtr);
        }
        EXPECT_NEAR(static_cast<int>(fRes.value()->planeY[0]), 30 + 7 * 9, 2);
    }
}

} // namespace
