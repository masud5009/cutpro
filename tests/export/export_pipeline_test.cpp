#include <cutpro/audio/mixer/audio_clip_decoder.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/presets/export_preset_registry.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/media/proxy/media_source_resolver.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include "../media/synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <string>
#include <vector>

namespace cutpro::export_engine {
namespace {

struct Yuv8 {
    std::uint8_t y = 16;
    std::uint8_t u = 128;
    std::uint8_t v = 128;
};

[[nodiscard]] Yuv8 rgbToBt709Limited(std::uint8_t r8, std::uint8_t g8, std::uint8_t b8) noexcept {
    const double r = static_cast<double>(r8) / 255.0;
    const double g = static_cast<double>(g8) / 255.0;
    const double b = static_cast<double>(b8) / 255.0;
    constexpr double kr = 0.2126;
    constexpr double kb = 0.0722;
    constexpr double kg = 1.0 - kr - kb;

    const double y = kr * r + kg * g + kb * b;
    const double cb = (b - y) / (2.0 * (1.0 - kb));
    const double cr = (r - y) / (2.0 * (1.0 - kr));
    auto clampB = [](double v) noexcept -> std::uint8_t {
        return static_cast<std::uint8_t>(std::clamp(std::llround(v), 0LL, 255LL));
    };
    return Yuv8{
        clampB(16.0 + y * 219.0),
        clampB(128.0 + cb * 224.0),
        clampB(128.0 + cr * 224.0),
    };
}

[[nodiscard]] double computeStereoSliceRms(const std::vector<float>& interleaved,
                                           std::size_t startFrame,
                                           std::size_t countFrames) {
    const std::size_t totalFrames = interleaved.size() / 2U;
    if (startFrame >= totalFrames || countFrames == 0) {
        return 0.0;
    }
    const std::size_t endFrame = std::min(totalFrames, startFrame + countFrames);
    double sumSq = 0.0;
    for (std::size_t i = startFrame; i < endFrame; ++i) {
        const double l = interleaved[i * 2U + 0];
        const double r = interleaved[i * 2U + 1];
        sumSq += 0.5 * (l * l + r * r);
    }
    return std::sqrt(sumSq / static_cast<double>(endFrame - startFrame));
}

class ExportPipelineTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> sCounter{1};
        const auto suffix = std::to_string(sCounter.fetch_add(1)) + "_" +
                            std::to_string(
                                std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ =
            std::filesystem::temp_directory_path() / ("cutpro_step18_export_tests_" + suffix);
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    [[nodiscard]] static std::size_t countTempFilesRecursive(const std::filesystem::path& root) {
        std::error_code ec;
        std::size_t count = 0;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
            if (ec) {
                break;
            }
            const auto u8 = entry.path().filename().u8string();
            const std::string fname(u8.begin(), u8.end());
            if (fname.find(".tmp.") != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    [[nodiscard]] static render::ReadbackRgbaFrame decodeVideoFrameToRgba(
        const std::filesystem::path& videoPath,
        const core::RationalTime& pts) {
        auto dec = media::VideoDecoder::open(
            videoPath, media::VideoDecoderOptions{media::HwAccelMode::Auto, true});
        EXPECT_TRUE(dec.hasValue());
        auto vf = dec.value()->decodeFrameAt(pts);
        EXPECT_TRUE(vf.hasValue());

        auto rhiCtx = render::RhiContext::createOffscreen();
        render::TexturePool pool(rhiCtx.value()->rhi(), 32ULL * 1024ULL * 1024ULL);
        render::Compositor comp(*rhiCtx.value(), pool);

        render::RenderFrameDescriptor d;
        d.targetWidth = vf.value()->width;
        d.targetHeight = vf.value()->height;
        render::LayerRenderItem layer;
        layer.videoFrame = vf.value();
        d.layers.push_back(layer);
        return comp.renderToRgba8(d).value();
    }

    std::filesystem::path tempDir_;
};

TEST(ExportPresetRegistryTest, ExposesBuiltInPresetsAndCustomizesOutputPaths) {
    ExportPresetRegistry registry;
    EXPECT_GE(registry.presets().size(), 6u);

    const auto p1080 = registry.findPreset("mp4_1080p");
    ASSERT_TRUE(p1080.has_value());
    EXPECT_EQ(p1080->settings.width, 1920u);
    EXPECT_EQ(p1080->settings.height, 1080u);
    EXPECT_TRUE(p1080->settings.hasVideo());
    EXPECT_TRUE(p1080->settings.hasAudio());
    EXPECT_TRUE(p1080->settings.fastStart);

    const auto p4k = registry.findPreset("mp4_4k");
    ASSERT_TRUE(p4k.has_value());
    EXPECT_EQ(p4k->settings.width, 3840u);
    EXPECT_EQ(p4k->settings.height, 2160u);

    const auto pVert = registry.findPreset("social_vertical_9x16");
    ASSERT_TRUE(pVert.has_value());
    EXPECT_EQ(pVert->settings.width, 1080u);
    EXPECT_EQ(pVert->settings.height, 1920u);

    const auto pDraft = registry.findPreset("draft_720p");
    ASSERT_TRUE(pDraft.has_value());
    EXPECT_EQ(pDraft->settings.width, 1280u);
    EXPECT_EQ(pDraft->settings.height, 720u);

    const auto pM4a = registry.makeSettingsFromPreset("audio_m4a", "out.m4a");
    ASSERT_TRUE(pM4a.has_value());
    EXPECT_FALSE(pM4a->hasVideo());
    EXPECT_TRUE(pM4a->hasAudio());
    EXPECT_EQ(pM4a->outputPath, std::filesystem::path("out.m4a"));

    const auto pWav = registry.makeSettingsFromPreset("audio_wav", "out.wav");
    ASSERT_TRUE(pWav.has_value());
    EXPECT_FALSE(pWav->hasVideo());
    EXPECT_EQ(pWav->audioCodec, AudioCodecPreference::PcmS16Le);

    EXPECT_FALSE(registry.findPreset("nonexistent_preset").has_value());
}

TEST_F(ExportPipelineTestFixture, EndToEndMultiTrackMp4ExportWithCutsTransformsKeyframesAndAudioFades) {
    // 1. Build synthetic source clip A (640x360, 25 frames + 1s stereo audio):
    //    Frames 0..3 (0..133ms) are dark gray; Frames 4..24 (133ms+) are bright Green
    //    (so `sourceIn = 5/30` [166.7ms] proves trim offset skips the leading gray frames!).
    media::test::SyntheticVideoConfig cfgA;
    cfgA.width = 640;
    cfgA.height = 360;
    cfgA.timeBase = AVRational{1, 30};
    cfgA.nominalFps = AVRational{30, 1};
    cfgA.includeStereoAudio = true;
    cfgA.audioSampleRate = 48000;
    cfgA.totalAudioSamples = 48000;

    const Yuv8 grayYuv = rgbToBt709Limited(35, 35, 35);
    const Yuv8 greenYuv = rgbToBt709Limited(25, 215, 45);
    const Yuv8 redYuv = rgbToBt709Limited(225, 30, 25);

    std::vector<media::test::SyntheticFrameSpec> framesA;
    for (int i = 0; i < 25; ++i) {
        const Yuv8 c = (i < 4) ? grayYuv : greenYuv;
        framesA.push_back({i, 1, c.y, c.u, c.v, false});
    }
    const std::filesystem::path srcGreenPath = tempDir_ / "src_green_with_audio.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(srcGreenPath, cfgA, framesA));

    // 2. Build synthetic foreground overlay clip B (640x360, 30 frames, bright Red)
    media::test::SyntheticVideoConfig cfgB = cfgA;
    cfgB.includeStereoAudio = false;
    std::vector<media::test::SyntheticFrameSpec> framesB;
    for (int i = 0; i < 30; ++i) {
        framesB.push_back({i, 1, redYuv.y, redYuv.u, redYuv.v, false});
    }
    const std::filesystem::path srcRedPath = tempDir_ / "src_red_overlay.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(srcRedPath, cfgB, framesB));

    // 3. Assemble multi-track Project & Sequence (640x360, 30 fps, 1.0s = 30 frames)
    core::Project project;
    auto probeA = media::MediaProber::probeFile(srcGreenPath, core::AssetId{"asset_green"});
    auto probeB = media::MediaProber::probeFile(srcRedPath, core::AssetId{"asset_red"});
    ASSERT_TRUE(probeA.hasValue());
    ASSERT_TRUE(probeB.hasValue());
    project.assets.emplace(probeA->asset.id, probeA->asset);
    project.assets.emplace(probeB->asset.id, probeB->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_export_e2e"};
    seq.frameRate = core::kRate30;
    seq.width = 640;
    seq.height = 360;
    seq.sampleRate = 48000;

    // V1: [0..15) Green clip with `sourceIn = 5/30`, followed by cut at frame 15 to [15..30) Solid Blue!
    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;

    core::Clip c1;
    c1.id = core::ClipId{"v1_green"};
    c1.source = core::MediaClipSource{core::AssetId{"asset_green"}};
    c1.timelineStart = core::RationalTime{0, core::kRate30};
    c1.duration = core::RationalTime{15, core::kRate30};
    c1.sourceIn = core::RationalTime{5, core::kRate30};
    c1.audioSettings.muted = true; // Dedicated audio track A1 handles audio
    v1.clips.push_back(c1);

    core::Clip c2;
    c2.id = core::ClipId{"v1_blue"};
    c2.source = core::SolidColorSource{core::ColorRGBA{20.0f / 255.0f, 50.0f / 255.0f, 225.0f / 255.0f, 1.0f}};
    c2.timelineStart = core::RationalTime{15, core::kRate30};
    c2.duration = core::RationalTime{15, core::kRate30};
    v1.clips.push_back(c2);

    // V2: Red overlay half-width (scale 0.5x1.0), keyframing opacity 0.0 -> 1.0 and pos.x -0.25 -> +0.25
    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;

    core::Clip fg;
    fg.id = core::ClipId{"v2_red_anim"};
    fg.source = core::MediaClipSource{core::AssetId{"asset_red"}};
    fg.timelineStart = core::RationalTime{0, core::kRate30};
    fg.duration = core::RationalTime{30, core::kRate30};
    fg.transform.scale.setStaticValue(core::Vec2{0.5f, 1.0f});
    fg.opacity.upsertKeyframe(
        core::Keyframe<float>{core::RationalTime{0, core::kRate30}, 0.0f, core::InterpolationMode::Linear});
    fg.opacity.upsertKeyframe(
        core::Keyframe<float>{core::RationalTime{29, core::kRate30}, 1.0f, core::InterpolationMode::Linear});
    fg.transform.position.upsertKeyframe(core::Keyframe<core::Vec2>{
        core::RationalTime{0, core::kRate30}, core::Vec2{-0.25f, 0.0f}, core::InterpolationMode::Linear});
    fg.transform.position.upsertKeyframe(core::Keyframe<core::Vec2>{
        core::RationalTime{29, core::kRate30}, core::Vec2{+0.25f, 0.0f}, core::InterpolationMode::Linear});
    v2.clips.push_back(fg);

    // A1: Stereo audio [0..30 frames = 1.0s] with 0.25s fade-in, 0.25s fade-out, and +2 dB gain
    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;
    core::Clip audClip;
    audClip.id = core::ClipId{"a1_tone"};
    audClip.source = core::MediaClipSource{core::AssetId{"asset_green"}};
    audClip.timelineStart = core::RationalTime{0, core::kRate30};
    audClip.duration = core::RationalTime{30, core::kRate30};
    audClip.audioSettings.gainDb.setStaticValue(2.0f);
    audClip.audioSettings.fadeInDuration = core::RationalTime{1, core::Rational{4, 1}};
    audClip.audioSettings.fadeOutDuration = core::RationalTime{1, core::Rational{4, 1}};
    a1.clips.push_back(audClip);

    seq.tracks.push_back(std::move(v1));
    seq.tracks.push_back(std::move(v2));
    seq.tracks.push_back(std::move(a1));
    project.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(project, seq.id, 1);
    ASSERT_TRUE(snap.hasValue()) << snap.error().message;

    ExportSettings settings;
    settings.outputPath = tempDir_ / "e2e_multitrack.mp4";
    settings.width = 640;
    settings.height = 360;
    settings.frameRate = core::kRate30;
    settings.videoBitrateBps = 4'000'000ULL;
    settings.audioBitrateBps = 192'000ULL;
    settings.sampleRate = 48000;
    settings.gopSize = 15;
    settings.fastStart = true;

    double maxProgressSeen = 0.0;
    const auto expRes = ExportSession::run(
        *snap.value(),
        settings,
        [&](const ExportProgress& p) { maxProgressSeen = std::max(maxProgressSeen, p.progress01); });
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_DOUBLE_EQ(maxProgressSeen, 1.0);
    EXPECT_TRUE(expRes->bypassedProxies);
    EXPECT_EQ(expRes->encodedVideoFrames, 30u);
    EXPECT_EQ(expRes->encodedAudioSamples, 48000u);
    EXPECT_EQ(countTempFilesRecursive(tempDir_), 0u);

    const double fps =
        (expRes->elapsedMs > 0.0)
            ? (static_cast<double>(expRes->encodedVideoFrames) * 1000.0 / expRes->elapsedMs)
            : 0.0;
    std::cout << "[Export Benchmark] 640x360 30f MP4 (GPU RHI + Audio Mix) | videoEncoder="
              << expRes->videoEncoderName << " | audioEncoder=" << expRes->audioEncoderName
              << " | elapsedMs=" << expRes->elapsedMs << " (" << fps << " fps)\n";

    // Re-probe exported MP4
    const auto exportedProbe = media::MediaProber::probeFile(settings.outputPath);
    ASSERT_TRUE(exportedProbe.hasValue()) << exportedProbe.error().message;
    ASSERT_TRUE(exportedProbe->asset.video.has_value());
    ASSERT_TRUE(exportedProbe->asset.audio.has_value());
    EXPECT_EQ(exportedProbe->asset.video->width, 640u);
    EXPECT_EQ(exportedProbe->asset.video->height, 360u);
    EXPECT_EQ(exportedProbe->asset.video->colorSpace, core::ColorSpace::bt709Limited());
    EXPECT_EQ(exportedProbe->asset.audio->sampleRate, 48000u);
    EXPECT_EQ(exportedProbe->asset.audio->channels, 2u);
    EXPECT_NEAR(exportedProbe->asset.duration.toSecondsDouble(), 1.0, 0.08);

    // Decode & verify start (frame 0: Green from `sourceIn=5`, NOT gray!), midpoint (frame 14: Red+Green blend),
    // and end (frame 28: Blue on left, Red on right)!
    const auto f0 = decodeVideoFrameToRgba(settings.outputPath, core::RationalTime{0, core::kRate30});
    EXPECT_GT(f0.pixelAt(320, 180)[1], 175); // Green!
    EXPECT_LT(f0.pixelAt(320, 180)[0], 70);

    const auto f14 = decodeVideoFrameToRgba(settings.outputPath, core::RationalTime{14, core::kRate30});
    // Center x=320 has ~50% Red + ~50% Green -> both R and G noticeably elevated (> 80)
    EXPECT_GT(f14.pixelAt(320, 180)[0], 80);
    EXPECT_GT(f14.pixelAt(320, 180)[1], 80);

    const auto f29 = decodeVideoFrameToRgba(settings.outputPath, core::RationalTime{29, core::kRate30});
    // Left side (x=120): V1 Blue! Right side (x=500): V2 opaque Red!
    EXPECT_GT(f29.pixelAt(120, 180)[2], 180);
    EXPECT_LT(f29.pixelAt(120, 180)[0], 65);
    EXPECT_GT(f29.pixelAt(500, 180)[0], 180);
    EXPECT_LT(f29.pixelAt(500, 180)[2], 65);

    // Decode exported AAC audio and verify fade-in < plateau > fade-out envelope!
    auto aDec = audio::AudioClipDecoder::open(settings.outputPath, 48000);
    ASSERT_TRUE(aDec.hasValue()) << aDec.error().message;
    std::vector<float> pcm(48000 * 2U, 0.0f);
    ASSERT_TRUE(aDec.value()->readStereoFrames(0, 48000, pcm.data()));

    const double rmsFadeStart = computeStereoSliceRms(pcm, 0, 2500);
    const double rmsMidPlateau = computeStereoSliceRms(pcm, 18000, 12000);
    const double rmsFadeEnd = computeStereoSliceRms(pcm, 45500, 2500);
    EXPECT_GT(rmsMidPlateau, 0.15);
    EXPECT_LT(rmsFadeStart, rmsMidPlateau * 0.55);
    EXPECT_LT(rmsFadeEnd, rmsMidPlateau * 0.55);
}

TEST_F(ExportPipelineTestFixture, StrictlyBypassesReadyProxyFilesDuringExport) {
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};

    const Yuv8 greenYuv = rgbToBt709Limited(20, 220, 40);
    const Yuv8 redYuv = rgbToBt709Limited(230, 20, 20);

    const std::filesystem::path origGreenPath = tempDir_ / "orig_fullres_green.mkv";
    const std::filesystem::path proxyRedPath = tempDir_ / "proxy_540p_red.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(
        origGreenPath, cfg, {{0, 1, greenYuv.y, greenYuv.u, greenYuv.v}, {1, 1, greenYuv.y, greenYuv.u, greenYuv.v}}));

    // Ensure proxy mtime >= orig mtime so Preview considers it 100% valid & Ready!
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(
        proxyRedPath, cfg, {{0, 1, redYuv.y, redYuv.u, redYuv.v}, {1, 1, redYuv.y, redYuv.u, redYuv.v}}));

    auto probed = media::MediaProber::probeFile(origGreenPath, core::AssetId{"asset_proxy_check"});
    ASSERT_TRUE(probed.hasValue());
    core::MediaAsset asset = std::move(probed->asset);
    asset.proxy.proxyPath = proxyRedPath;
    asset.proxy.status = core::ProxyStatus::Ready;
    asset.proxy.width = 640;
    asset.proxy.height = 360;

    // Sanity check: Preview resolver DOES select the Red proxy
    media::MediaSourceResolver resolver;
    EXPECT_TRUE(resolver.resolve(asset, media::ResolveMode::Preview, true).isProxy);

    core::Project project;
    project.assets.emplace(asset.id, asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_proxy_bypass"};
    seq.frameRate = core::kRate30;
    seq.width = 640;
    seq.height = 360;
    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip c;
    c.id = core::ClipId{"c1"};
    c.source = core::MediaClipSource{asset.id};
    c.timelineStart = core::RationalTime{0, core::kRate30};
    c.duration = core::RationalTime{2, core::kRate30};
    v1.clips.push_back(c);
    seq.tracks.push_back(v1);
    project.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(project, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    ExportSettings settings;
    settings.outputPath = tempDir_ / "proxy_bypass_verified.mp4";
    settings.width = 640;
    settings.height = 360;
    settings.frameRate = core::kRate30;
    settings.includeAudio = false;

    // Exercise async `ExportSession::startAsync` as well!
    ExportSession session;
    std::promise<core::Result<ExportResult>> donePromise;
    auto doneFuture = donePromise.get_future();
    ASSERT_TRUE(session.startAsync(
        snap.value(),
        settings,
        {},
        [&](core::Result<ExportResult> r) { donePromise.set_value(std::move(r)); }));
    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(15)), std::future_status::ready);
    const auto res = doneFuture.get();
    session.wait();

    ASSERT_TRUE(res.hasValue()) << res.error().message;
    EXPECT_TRUE(res->bypassedProxies);

    // Exported video MUST be Green (from original full-res), NEVER Red (from proxy)!
    const auto rgba = decodeVideoFrameToRgba(settings.outputPath, core::RationalTime{0, core::kRate30});
    const auto px = rgba.pixelAt(320, 180);
    EXPECT_GT(px[1], 175); // Green channel high!
    EXPECT_LT(px[0], 70);  // Red channel low!
}

TEST_F(ExportPipelineTestFixture, VerticalPresetAudioOnlyFormatsUtf8PathAndCancellationSafety) {
    // Prepare a tiny 0.2s project with solid color video + stereo audio
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 320;
    cfg.height = 180;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.includeStereoAudio = true;
    cfg.audioSampleRate = 48000;
    cfg.totalAudioSamples = 48000;

    std::vector<media::test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 45; ++i) {
        frames.push_back({i, 1, 120, 100, 160});
    }
    const std::filesystem::path mediaPath = tempDir_ / "preset_media.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(mediaPath, cfg, frames));

    auto probed = media::MediaProber::probeFile(mediaPath, core::AssetId{"asset_p"});
    ASSERT_TRUE(probed.hasValue());

    core::Project project;
    project.assets.emplace(probed->asset.id, probed->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_presets"};
    seq.frameRate = core::kRate30;
    seq.width = 1080;
    seq.height = 1920;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip vc;
    vc.id = core::ClipId{"vc"};
    vc.source = core::SolidColorSource{core::ColorRGBA{0.2f, 0.7f, 0.9f, 1.0f}};
    vc.timelineStart = core::RationalTime{0, core::kRate30};
    vc.duration = core::RationalTime{45, core::kRate30};
    v1.clips.push_back(vc);

    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;
    core::Clip ac;
    ac.id = core::ClipId{"ac"};
    ac.source = core::MediaClipSource{probed->asset.id};
    ac.timelineStart = core::RationalTime{0, core::kRate30};
    ac.duration = core::RationalTime{30, core::kRate30};
    a1.clips.push_back(ac);

    seq.tracks.push_back(v1);
    seq.tracks.push_back(a1);
    project.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(project, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    ExportPresetRegistry registry;

    // 1. 9:16 Vertical Preset (1080x1920) + UTF-8 non-ASCII output path on Windows!
    const std::filesystem::path utf8VertPath =
        tempDir_ / u8"エクスポート_출력" / u8"vertical_ショート_영상.mp4";
    auto vertSettings = registry.makeSettingsFromPreset("social_vertical_9x16", utf8VertPath).value();
    vertSettings.exportRange =
        core::TimeRange{core::RationalTime{0, core::kRate30}, core::RationalTime{6, core::kRate30}};
    const auto vertRes = ExportSession::run(*snap.value(), vertSettings);
    ASSERT_TRUE(vertRes.hasValue()) << vertRes.error().message;
    const auto vertProbe = media::MediaProber::probeFile(utf8VertPath);
    ASSERT_TRUE(vertProbe.hasValue()) << vertProbe.error().message;
    ASSERT_TRUE(vertProbe->asset.video.has_value());
    EXPECT_EQ(vertProbe->asset.video->width, 1080u);
    EXPECT_EQ(vertProbe->asset.video->height, 1920u);

    // 2. Audio-Only M4A & WAV presets
    const std::filesystem::path m4aPath = tempDir_ / "audio_only.m4a";
    auto m4aSettings = registry.makeSettingsFromPreset("audio_m4a", m4aPath).value();
    m4aSettings.exportRange =
        core::TimeRange{core::RationalTime{0, core::kRate30}, core::RationalTime{15, core::kRate30}};
    const auto m4aRes = ExportSession::run(*snap.value(), m4aSettings);
    ASSERT_TRUE(m4aRes.hasValue()) << m4aRes.error().message;
    const auto m4aProbe = media::MediaProber::probeFile(m4aPath);
    ASSERT_TRUE(m4aProbe.hasValue());
    EXPECT_FALSE(m4aProbe->asset.video.has_value());
    ASSERT_TRUE(m4aProbe->asset.audio.has_value());

    const std::filesystem::path wavPath = tempDir_ / "audio_only.wav";
    auto wavSettings = registry.makeSettingsFromPreset("audio_wav", wavPath).value();
    wavSettings.exportRange =
        core::TimeRange{core::RationalTime{0, core::kRate30}, core::RationalTime{15, core::kRate30}};
    const auto wavRes = ExportSession::run(*snap.value(), wavSettings);
    ASSERT_TRUE(wavRes.hasValue()) << wavRes.error().message;
    auto wavDec = audio::AudioClipDecoder::open(wavPath, 48000);
    ASSERT_TRUE(wavDec.hasValue());
    std::vector<float> wavPcm(12000 * 2U, 0.0f);
    ASSERT_TRUE(wavDec.value()->readStereoFrames(0, 12000, wavPcm.data()));
    EXPECT_GT(computeStereoSliceRms(wavPcm, 1000, 8000), 0.10);

    // 3. Mid-Export Cancellation & Sentinel Target File Preservation Test
    const std::filesystem::path sentinelPath = tempDir_ / "existing_target_sentinel.mp4";
    const std::string sentinelBytes = "ORIGINAL_SENTINEL_CONTENT_DO_NOT_CORRUPT";
    {
        std::ofstream out(sentinelPath, std::ios::binary);
        out << sentinelBytes;
    }

    auto cancelSettings = registry.makeSettingsFromPreset("draft_720p", sentinelPath).value();
    std::stop_source stopSrc;
    const auto cancelledRes = ExportSession::run(
        *snap.value(),
        cancelSettings,
        [&](const ExportProgress& p) {
            if (p.currentFrame >= 3) {
                stopSrc.request_stop();
            }
        },
        stopSrc.get_token());

    EXPECT_FALSE(cancelledRes.hasValue());
    EXPECT_EQ(countTempFilesRecursive(tempDir_), 0u);

    // Verify existing sentinel file was NOT overwritten or deleted!
    ASSERT_TRUE(std::filesystem::exists(sentinelPath));
    std::ifstream checkIn(sentinelPath, std::ios::binary);
    const std::string preserved((std::istreambuf_iterator<char>(checkIn)),
                                std::istreambuf_iterator<char>());
    EXPECT_EQ(preserved, sentinelBytes);
}

} // namespace
} // namespace cutpro::export_engine
