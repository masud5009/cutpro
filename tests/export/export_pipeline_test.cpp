#include <cutpro/ai/segmentation/alpha_matte_cache.h>
#include <cutpro/audio/mixer/audio_clip_decoder.h>
#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/template_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/speed_ramp_preset_catalog.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/transition_catalog.h>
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

TEST_F(ExportPipelineTestFixture, ExportsVideoWithBakedStyledAnimatedTextAndStickerOverlaysToMp4) {
    // 1. Dark blue base video fixture on V1
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};

    const Yuv8 darkBlue = rgbToBt709Limited(15, 25, 95);
    std::vector<media::test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 15; ++i) {
        frames.push_back(media::test::SyntheticFrameSpec{i, 1, darkBlue.y, darkBlue.u, darkBlue.v});
    }
    const auto bgPath = tempDir_ / "bg_dark_blue.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(bgPath, cfg, frames));

    const auto probedBg = media::MediaProber::probeFile(bgPath, core::AssetId{"asset_bg"});
    ASSERT_TRUE(probedBg.hasValue());

    core::Project proj;
    proj.assets.emplace(probedBg->asset.id, probedBg->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_text_export"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;

    // V1: Base video
    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip bgClip;
    bgClip.id = core::ClipId{"c_bg"};
    bgClip.source = core::MediaClipSource{probedBg->asset.id};
    bgClip.timelineStart = core::RationalTime{0, core::kRate30};
    bgClip.duration = core::RationalTime{15, core::kRate30};
    v1.clips.push_back(bgClip);
    seq.tracks.push_back(v1);

    // V2: Bright yellow boxed title at upper half (posY = -0.22)
    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::TextClipSource titleSrc;
    titleSrc.text = "BAKED TITLE";
    titleSrc.style.fontSize = 110.0f;
    titleSrc.style.bold = true;
    titleSrc.style.fillColor = core::ColorRGBA{1.0f, 0.95f, 0.1f, 1.0f};
    titleSrc.style.backgroundBox = core::TextBoxStyle{
        true, core::ColorRGBA{0.9f, 0.1f, 0.1f, 1.0f}, 30.0f, 18.0f, 10.0f};
    titleSrc.inAnimation = core::TextInOutAnimation{
        core::TextInOutAnimationType::Fade, core::RationalTime{3, core::kRate30}};

    core::Clip txtClip;
    txtClip.id = core::ClipId{"c_title"};
    txtClip.source = titleSrc;
    txtClip.timelineStart = core::RationalTime{0, core::kRate30};
    txtClip.duration = core::RationalTime{15, core::kRate30};
    txtClip.transform.position.setStaticValue(core::Vec2{0.0f, -0.22f});
    v2.clips.push_back(txtClip);
    seq.tracks.push_back(v2);

    // V3: Built-in gold star sticker at lower half (posY = +0.24, scale = 1.6)
    core::Track v3;
    v3.id = core::TrackId{"v3"};
    v3.type = core::TrackType::Video;
    core::StickerClipSource stkSrc;
    stkSrc.stickerId = "builtin:star_burst";
    core::Clip stkClip;
    stkClip.id = core::ClipId{"c_star"};
    stkClip.source = stkSrc;
    stkClip.timelineStart = core::RationalTime{0, core::kRate30};
    stkClip.duration = core::RationalTime{15, core::kRate30};
    stkClip.transform.position.setStaticValue(core::Vec2{0.0f, 0.24f});
    stkClip.transform.scale.setStaticValue(core::Vec2{1.6f, 1.6f});
    v3.clips.push_back(stkClip);
    seq.tracks.push_back(v3);

    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "baked_overlays.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.includeAudio = false;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, 15u);

    // Decode mid-clip frame (frame 8) from exported MP4 and verify BOTH baked overlays exist!
    const auto decodedMid =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{8, core::kRate30});
    ASSERT_EQ(decodedMid.width, 640u);
    ASSERT_EQ(decodedMid.height, 360u);

    std::size_t upperOverlayWarmPixels = 0;
    std::size_t lowerStickerGoldPixels = 0;
    for (std::uint32_t y = 0; y < decodedMid.height; ++y) {
        const std::uint8_t* row =
            decodedMid.pixels.data() + static_cast<std::size_t>(y) * decodedMid.strideBytes;
        for (std::uint32_t x = 0; x < decodedMid.width; ++x) {
            const int r = row[x * 4U + 0];
            const int g = row[x * 4U + 1];
            const int b = row[x * 4U + 2];
            // Base video has R ~ 15, B ~ 95; both red/yellow title box and gold star have high R (> 150)
            if (y < 180 && r > 150 && b < 80) {
                ++upperOverlayWarmPixels;
            }
            if (y >= 180 && r > 170 && g > 130 && b < 90) {
                ++lowerStickerGoldPixels;
            }
        }
    }

    EXPECT_GT(upperOverlayWarmPixels, 400u) << "Expected baked red/yellow title overlay in upper half";
    EXPECT_GT(lowerStickerGoldPixels, 250u) << "Expected baked gold star sticker in lower half";
}

TEST_F(ExportPipelineTestFixture, ExportsTwoClipSequenceWithCrossClipTransitionAndFilterBakedIntoMp4) {
    // 1. Outgoing clip asset (45 frames = 1.5s pure Red) -> trimmed on timeline [0.0s, 1.0s)
    //    so it has 15 frames (0.5s) of real post-cut tail media handle!
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};

    const Yuv8 pureRed = rgbToBt709Limited(235, 20, 20);
    std::vector<media::test::SyntheticFrameSpec> redFrames;
    for (int i = 0; i < 45; ++i) {
        redFrames.push_back({i, 1, pureRed.y, pureRed.u, pureRed.v});
    }
    const auto redPath = tempDir_ / "trans_clip_a_red.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(redPath, cfg, redFrames));

    // 2. Incoming clip asset (60 frames = 2.0s vivid Cyan) -> trimmed on timeline [1.0s, 2.0s)
    //    with `sourceIn = 15f` (0.5s pre-cut head media handle!) + `noir_bw` 1-click filter!
    const Yuv8 vividCyan = rgbToBt709Limited(20, 200, 230);
    std::vector<media::test::SyntheticFrameSpec> cyanFrames;
    for (int i = 0; i < 60; ++i) {
        cyanFrames.push_back({i, 1, vividCyan.y, vividCyan.u, vividCyan.v});
    }
    const auto cyanPath = tempDir_ / "trans_clip_b_cyan.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(cyanPath, cfg, cyanFrames));

    const auto probedA = media::MediaProber::probeFile(redPath, core::AssetId{"asset_red"});
    const auto probedB = media::MediaProber::probeFile(cyanPath, core::AssetId{"asset_cyan"});
    ASSERT_TRUE(probedA.hasValue());
    ASSERT_TRUE(probedB.hasValue());

    core::Project proj;
    proj.assets.emplace(probedA->asset.id, probedA->asset);
    proj.assets.emplace(probedB->asset.id, probedB->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_trans_flt_export"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;

    core::Clip clipA;
    clipA.id = core::ClipId{"c_a"};
    clipA.source = core::MediaClipSource{probedA->asset.id};
    clipA.timelineStart = core::RationalTime{0, core::kRate30};
    clipA.duration = core::RationalTime{30, core::kRate30}; // [0, 30) -> 15f tail handle
    clipA.sourceIn = core::RationalTime{0, core::kRate30};

    core::Clip clipB;
    clipB.id = core::ClipId{"c_b"};
    clipB.source = core::MediaClipSource{probedB->asset.id};
    clipB.timelineStart = core::RationalTime{30, core::kRate30};
    clipB.duration = core::RationalTime{30, core::kRate30}; // [30, 60)
    clipB.sourceIn = core::RationalTime{15, core::kRate30}; // 15f head handle!
    ASSERT_TRUE(core::FilterPresetCatalog::setOrUpdateClipFilter(clipB, "noir_bw", 1.0f, true));

    v1.clips.push_back(clipA);
    v1.clips.push_back(clipB);

    // Centered 12-frame (0.4s) `cross_dissolve` spanning `[24, 36)` across the `frame 30` cut
    core::Transition tr;
    tr.id = core::TransitionId{"tr_dissolve"};
    tr.fromClipId = clipA.id;
    tr.toClipId = clipB.id;
    tr.alignment = core::CutAlignment::Center;
    tr.duration = core::RationalTime{12, core::kRate30};
    tr.shaderId = "cutpro.transition.cross_dissolve";
    v1.transitions.push_back(tr);

    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "baked_transition_and_filter.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.includeAudio = false;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, 60u);

    // A. Pre-transition frame 6 (0.2s): pure Red (`R > 200, G < 45, B < 45`)
    const auto preFrame = decodeVideoFrameToRgba(outMp4, core::RationalTime{6, core::kRate30});
    const auto prePx = preFrame.pixelAt(320, 180);
    EXPECT_GT(prePx[0], 200);
    EXPECT_LT(prePx[1], 45);
    EXPECT_LT(prePx[2], 45);

    // B. Transition midpoint frame 30 (1.0s, u = 0.5): 50% Red (~235,20,20) + 50% Noir Gray (~160,160,160)
    //    -> ~`(197, 90, 90)`: R is clearly below 225 and G/B are clearly elevated (> 65)!
    const auto midFrame = decodeVideoFrameToRgba(outMp4, core::RationalTime{30, core::kRate30});
    const auto midPx = midFrame.pixelAt(320, 180);
    EXPECT_GT(midPx[0], 165);
    EXPECT_LT(midPx[0], 220);
    EXPECT_GT(midPx[1], 65);
    EXPECT_LT(midPx[1], 130);
    EXPECT_GT(midPx[2], 65);
    EXPECT_LT(midPx[2], 130);

    // C. Post-transition frame 48 (1.6s): Clip B with `noir_bw` -> neutral grayscale (`|R-G| <= 8, |G-B| <= 8`)
    //    (whereas unfiltered Cyan was `(20, 200, 230)` with `B - R == 210`!)
    const auto postFrame = decodeVideoFrameToRgba(outMp4, core::RationalTime{48, core::kRate30});
    const auto postPx = postFrame.pixelAt(320, 180);
    EXPECT_GT(postPx[0], 110);
    EXPECT_LE(std::abs(static_cast<int>(postPx[0]) - static_cast<int>(postPx[1])), 8);
    EXPECT_LE(std::abs(static_cast<int>(postPx[1]) - static_cast<int>(postPx[2])), 8);
}

TEST_F(ExportPipelineTestFixture, ExportsSequenceWith2xPitchPreservedReversedAndFreezeFrameClipsToMp4) {
    // Build a 30-frame (1.0s) A/V source clip with 3 distinct color bands:
    //   - Frames  0.. 9: Pure Red   (235, 25, 25)
    //   - Frames 10..19: Pure Green (25, 225, 35)
    //   - Frames 20..29: Pure Blue  (30, 45, 235)
    // plus 1.0s of stereo 440 Hz audio (`synthetic_media_builder.h`)!
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.includeStereoAudio = true;
    cfg.audioSampleRate = 48000;
    cfg.totalAudioSamples = 48000;

    const Yuv8 redYuv = rgbToBt709Limited(235, 25, 25);
    const Yuv8 greenYuv = rgbToBt709Limited(25, 225, 35);
    const Yuv8 blueYuv = rgbToBt709Limited(30, 45, 235);

    std::vector<media::test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 30; ++i) {
        const Yuv8 c = (i < 10) ? redYuv : ((i < 20) ? greenYuv : blueYuv);
        frames.push_back({i, 1, c.y, c.u, c.v});
    }
    const auto srcPath = tempDir_ / "rgb_bands_av.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(srcPath, cfg, frames));

    const auto probed = media::MediaProber::probeFile(srcPath, core::AssetId{"asset_rgb"});
    ASSERT_TRUE(probed.hasValue()) << probed.error().message;

    core::Project proj;
    proj.assets.emplace(probed->asset.id, probed->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_speed_rev_freeze"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;
    seq.sampleRate = 48000;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;

    // Segment 1 [0..15f) (0.5s): 2.0x pitch-preserved clip covering all 30 source frames
    core::Clip vFast;
    vFast.id = core::ClipId{"v_fast"};
    vFast.source = core::MediaClipSource{probed->asset.id};
    vFast.timelineStart = core::RationalTime{0, core::kRate30};
    vFast.duration = core::RationalTime{15, core::kRate30};
    vFast.sourceIn = core::RationalTime{0, core::kRate30};
    vFast.linkGroupId = core::LinkGroupId{"lg_fast"};
    vFast.timeRemap.rate = 2.0;
    vFast.timeRemap.preservePitch = true;
    core::Clip aFast = vFast;
    aFast.id = core::ClipId{"a_fast"};

    // Segment 2 [15..45f) (1.0s): Reversed 1.0x clip -> plays Blue (frames 15..24) -> Green (25..34) -> Red (35..44)!
    core::Clip vRev;
    vRev.id = core::ClipId{"v_rev"};
    vRev.source = core::MediaClipSource{probed->asset.id};
    vRev.timelineStart = core::RationalTime{15, core::kRate30};
    vRev.duration = core::RationalTime{30, core::kRate30};
    vRev.sourceIn = core::RationalTime{0, core::kRate30};
    vRev.linkGroupId = core::LinkGroupId{"lg_rev"};
    vRev.timeRemap.rate = 1.0;
    vRev.timeRemap.reverse = true;
    core::Clip aRev = vRev;
    aRev.id = core::ClipId{"a_rev"};

    // Segment 3 [45..60f) (0.5s): Freeze-Frame hold at `frozenSourceTime = frame 15` (Pure Green), silent audio!
    core::Clip vFreeze;
    vFreeze.id = core::ClipId{"v_freeze"};
    vFreeze.source = core::MediaClipSource{probed->asset.id};
    vFreeze.timelineStart = core::RationalTime{45, core::kRate30};
    vFreeze.duration = core::RationalTime{15, core::kRate30};
    vFreeze.sourceIn = core::RationalTime{15, core::kRate30};
    vFreeze.timeRemap.mode = core::TimeRemapMode::FreezeFrame;
    vFreeze.timeRemap.freezeFrame = true;
    vFreeze.timeRemap.rate = 0.0;
    vFreeze.timeRemap.frozenSourceTime = core::RationalTime{15, core::kRate30};
    vFreeze.audioSettings.muted = true;

    v1.clips = {vFast, vRev, vFreeze};
    a1.clips = {aFast, aRev};
    seq.tracks = {v1, a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "speed_reverse_freeze.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.includeAudio = true;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, 60u);

    const auto outProbe = media::MediaProber::probeFile(outMp4);
    ASSERT_TRUE(outProbe.hasValue());
    ASSERT_TRUE(outProbe->asset.video.has_value());
    ASSERT_TRUE(outProbe->asset.audio.has_value());
    EXPECT_NEAR(outProbe->asset.duration.toSecondsDouble(), 2.0, 0.12);

    // 1. Verify 2.0x clip reaches Blue band by frame 12 (`12 * 2 = source frame 24` = Blue!)
    const auto fastEndPx =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{12, core::kRate30}).pixelAt(320, 180);
    EXPECT_GT(fastEndPx[2], 180);
    EXPECT_LT(fastEndPx[0], 70);

    // 2. Verify Reversed clip `[15..45)` plays Blue -> Green -> Red!
    const auto revStartPx =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{18, core::kRate30}).pixelAt(320, 180);
    const auto revMidPx =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{30, core::kRate30}).pixelAt(320, 180);
    const auto revEndPx =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{41, core::kRate30}).pixelAt(320, 180);

    EXPECT_GT(revStartPx[2], 180); // Blue first!
    EXPECT_GT(revMidPx[1], 175);   // Green middle!
    EXPECT_GT(revEndPx[0], 185);   // Red last!

    // 3. Verify Freeze-Frame `[45..60)` holds identical Green across frames 47 and 57!
    const auto freezeEarlyPx =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{47, core::kRate30}).pixelAt(320, 180);
    const auto freezeLatePx =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{57, core::kRate30}).pixelAt(320, 180);
    EXPECT_GT(freezeEarlyPx[1], 175);
    EXPECT_LE(std::abs(static_cast<int>(freezeEarlyPx[0]) - static_cast<int>(freezeLatePx[0])), 4);
    EXPECT_LE(std::abs(static_cast<int>(freezeEarlyPx[1]) - static_cast<int>(freezeLatePx[1])), 4);
    EXPECT_LE(std::abs(static_cast<int>(freezeEarlyPx[2]) - static_cast<int>(freezeLatePx[2])), 4);

    // 4. Verify exported audio is active during `[0..1.5s)` and silent during freeze `[1.65s..1.95s)`
    auto aDec = audio::AudioClipDecoder::open(outMp4, 48000);
    ASSERT_TRUE(aDec.hasValue());
    std::vector<float> exportedPcm(96000 * 2U, 0.0f);
    ASSERT_TRUE(aDec.value()->readStereoFrames(0, 96000, exportedPcm.data()));
    EXPECT_GT(computeStereoSliceRms(exportedPcm, 4000, 16000), 0.08);   // Active 2x WSOLA audio
    EXPECT_GT(computeStereoSliceRms(exportedPcm, 30000, 30000), 0.08);  // Active reversed audio
    EXPECT_LT(computeStereoSliceRms(exportedPcm, 80000, 12000), 0.005); // Silent freeze hold!
}

TEST_F(ExportPipelineTestFixture, InstantiatesStarterTemplateReplacesAllSlotsAndExportsCompleteMp4) {
    const auto starters = core::buildBuiltInStarterTemplates();
    ASSERT_EQ(starters.size(), 3u);
    const core::TemplatePackage& promoPkg = starters[2]; // `promo_beat_cut_16x9` (3 slots, 4.5s)
    ASSERT_EQ(promoPkg.manifest.templateId, "promo_beat_cut_16x9");

    auto projRes = core::instantiateTemplate(promoPkg);
    ASSERT_TRUE(projRes.hasValue()) << projRes.error().message;
    core::Project proj = std::move(projRes.value());

    // Generate 3 distinct 2.5s synthetic A/V clips (Red, Green, Blue) so cross-clip transitions have ample handles
    auto makeColoredClip = [&](const std::string& filename,
                               const std::string& assetIdStr,
                               std::uint8_t r,
                               std::uint8_t g,
                               std::uint8_t b) {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 640;
        cfg.height = 360;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.includeStereoAudio = true;
        cfg.audioSampleRate = 48000;
        cfg.totalAudioSamples = 120000; // 2.5s

        const Yuv8 yuv = rgbToBt709Limited(r, g, b);
        std::vector<media::test::SyntheticFrameSpec> frames;
        for (int i = 0; i < 75; ++i) {
            frames.push_back({i, 1, yuv.y, yuv.u, yuv.v});
        }
        const auto p = tempDir_ / filename;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(p, cfg, frames));
        return media::MediaProber::probeFile(p, core::AssetId{assetIdStr}).value().asset;
    };

    const core::MediaAsset redAsset = makeColoredClip("slot1_red.mkv", "asset_slot_1", 235, 30, 30);
    const core::MediaAsset greenAsset = makeColoredClip("slot2_green.mkv", "asset_slot_2", 25, 225, 35);
    const core::MediaAsset blueAsset = makeColoredClip("slot3_blue.mkv", "asset_slot_3", 30, 60, 235);

    core::CommandStack stack{32};
    ASSERT_TRUE(stack
                    .execute(std::make_unique<core::ReplacePlaceholderMediaCommand>(
                                 core::PlaceholderId{"slot_beat_1"}, redAsset),
                             proj)
                    .hasValue());
    ASSERT_TRUE(stack
                    .execute(std::make_unique<core::ReplacePlaceholderMediaCommand>(
                                 core::PlaceholderId{"slot_beat_2"}, greenAsset),
                             proj)
                    .hasValue());
    ASSERT_TRUE(stack
                    .execute(std::make_unique<core::ReplacePlaceholderMediaCommand>(
                                 core::PlaceholderId{"slot_beat_3"}, blueAsset),
                             proj)
                    .hasValue());

    for (const auto& s : proj.templateManifest.placeholders) {
        EXPECT_TRUE(s.filled) << s.id.value();
    }

    const auto snap = core::SequenceSnapshot::create(proj, core::SequenceId{"seq_main"}, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "promo_template_export.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.includeAudio = false;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, 135u); // 3 * 45 frames = 4.5s @ 30fps

    const auto outProbe = media::MediaProber::probeFile(outMp4);
    ASSERT_TRUE(outProbe.hasValue());
    EXPECT_EQ(outProbe->asset.video->width, 640u);
    EXPECT_EQ(outProbe->asset.video->height, 360u);
    EXPECT_NEAR(outProbe->asset.duration.toSecondsDouble(), 4.5, 0.12);

    // Sample lower half (`x = 320, y = 260`, away from upper `LIMITED LAUNCH` title overlay)
    // across Slot 1 (frame 20), Slot 2 (frame 67), and Slot 3 (frame 115):
    // Even with `teal_orange` grade, Red dominates Slot 1, Green dominates Slot 2, Blue/Teal dominates Slot 3!
    const auto px1 =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{20, core::kRate30}).pixelAt(320, 260);
    const auto px2 =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{67, core::kRate30}).pixelAt(320, 260);
    const auto px3 =
        decodeVideoFrameToRgba(outMp4, core::RationalTime{115, core::kRate30}).pixelAt(320, 260);

    EXPECT_GT(px1[0], px1[1] + 70);
    EXPECT_GT(px1[0], px1[2] + 70);

    EXPECT_GT(px2[1], px2[0] + 60);
    EXPECT_GT(px2[1], px2[2] + 60);

    EXPECT_GT(px3[2], px3[0] + 60);
}

TEST_F(ExportPipelineTestFixture, ExportsSequenceWithWordHighlightedCaptionTrackToMp4) {
    // Dark-navy video background (`20, 30, 70`) for 2.0s (60 frames @ 30fps)
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.includeStereoAudio = false;

    const Yuv8 navyYuv = rgbToBt709Limited(20, 30, 70);
    std::vector<media::test::SyntheticFrameSpec> frames;
    for (int i = 0; i < 60; ++i) {
        frames.push_back({i, 1, navyYuv.y, navyYuv.u, navyYuv.v});
    }
    const auto bgPath = tempDir_ / "navy_bg.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(bgPath, cfg, frames));
    const auto probed = media::MediaProber::probeFile(bgPath, core::AssetId{"asset_navy"});
    ASSERT_TRUE(probed.hasValue());

    core::Project proj;
    proj.assets.emplace(probed->asset.id, probed->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_cap_export"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;
    seq.sampleRate = 48000;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip bgClip;
    bgClip.id = core::ClipId{"c_bg"};
    bgClip.source = core::MediaClipSource{probed->asset.id};
    bgClip.timelineStart = core::RationalTime{0, core::kRate30};
    bgClip.duration = core::RationalTime{60, core::kRate30};
    v1.clips.push_back(bgClip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // Add a 2.0s caption cue with 2 words (`[0..1.0s)` left, `[1.0..2.0s)` right) and bright Red/Gold accent
    core::CaptionStyle capStyle = core::CaptionStyle::defaultAutoCaptionStyle();
    capStyle.fontSize = 84.0f;
    capStyle.highlightColor = core::ColorRGBA{1.0f, 0.90f, 0.0f, 1.0f};
    capStyle.wordHighlightEnabled = true;
    capStyle.wordHighlightPillEnabled = true;
    capStyle.wordHighlightPillColor = core::ColorRGBA{0.92f, 0.15f, 0.10f, 0.95f};

    core::TimedCaptionCue cue;
    cue.startTime = core::RationalTime{0, core::Rational{1000, 1}};
    cue.duration = core::RationalTime{2000, core::Rational{1000, 1}};
    cue.text = "FIRST   SECOND";
    cue.words = {
        core::TimedWord{"FIRST",
                        core::RationalTime{0, core::Rational{1000, 1}},
                        core::RationalTime{1000, core::Rational{1000, 1}},
                        1.0f},
        core::TimedWord{"SECOND",
                        core::RationalTime{1000, core::Rational{1000, 1}},
                        core::RationalTime{1000, core::Rational{1000, 1}},
                        1.0f},
    };

    core::GenerateCaptionsCommand genCmd(seq.id, {cue}, capStyle);
    ASSERT_TRUE(genCmd.execute(proj).hasValue());

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "word_highlight_captions.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.includeAudio = false;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, 60u);

    const auto earlyFrame = decodeVideoFrameToRgba(outMp4, core::RationalTime{10, core::kRate30});
    const auto lateFrame = decodeVideoFrameToRgba(outMp4, core::RationalTime{42, core::kRate30});

    auto countAccentPixelsInHalf = [](const render::ReadbackRgbaFrame& img,
                                      std::uint32_t x0,
                                      std::uint32_t x1) {
        std::size_t hits = 0;
        for (std::uint32_t y = img.height / 2U; y < img.height; ++y) {
            for (std::uint32_t x = x0; x < x1; ++x) {
                const auto p = img.pixelAt(x, y);
                if (p[0] > 165 && (static_cast<int>(p[0]) - static_cast<int>(p[2])) > 80) {
                    ++hits;
                }
            }
        }
        return hits;
    };

    EXPECT_GT(countAccentPixelsInHalf(earlyFrame, 0, 320),
              countAccentPixelsInHalf(earlyFrame, 320, 640) + 80u);
    EXPECT_GT(countAccentPixelsInHalf(lateFrame, 320, 640),
              countAccentPixelsInHalf(lateFrame, 0, 320) + 80u);
}

TEST_F(ExportPipelineTestFixture, ExportsTwoTrackVideoWithCompressedCpmtR8AlphaMatteCutout) {
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};

    const Yuv8 vividBlue = rgbToBt709Limited(25, 50, 230);
    const Yuv8 vividGreen = rgbToBt709Limited(25, 225, 40);

    std::vector<media::test::SyntheticFrameSpec> blueFrames;
    std::vector<media::test::SyntheticFrameSpec> greenFrames;
    for (int i = 0; i < 24; ++i) {
        blueFrames.push_back({i, 1, vividBlue.y, vividBlue.u, vividBlue.v});
        greenFrames.push_back({i, 1, vividGreen.y, vividGreen.u, vividGreen.v});
    }

    const auto bgPath = tempDir_ / "matte_export_bg_blue.mkv";
    const auto fgPath = tempDir_ / "matte_export_fg_green.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(bgPath, cfg, blueFrames));
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(fgPath, cfg, greenFrames));

    const auto probedBg = media::MediaProber::probeFile(bgPath, core::AssetId{"asset_bg_blue"});
    const auto probedFg = media::MediaProber::probeFile(fgPath, core::AssetId{"asset_fg_green"});
    ASSERT_TRUE(probedBg.hasValue());
    ASSERT_TRUE(probedFg.hasValue());

    // Save a real compressed `.cpmt` center-box `R8` alpha matte covering all 24 frames of `fgPath`
    ai::AlphaMatteCache matteCache(tempDir_ / "export_mattes");
    std::vector<std::shared_ptr<const ai::AlphaMatteFrame>> matteFrames;
    for (int i = 0; i < 24; ++i) {
        auto mf = std::make_shared<ai::AlphaMatteFrame>();
        mf->width = 320;
        mf->height = 180;
        mf->strideBytes = 320;
        mf->pts = core::RationalTime{i, core::kRate30};
        mf->duration = core::RationalTime{1, core::kRate30};
        mf->r8Pixels.assign(320U * 180U, 0U);
        for (std::uint32_t y = 45; y < 135; ++y) {
            for (std::uint32_t x = 80; x < 240; ++x) {
                mf->r8Pixels[y * 320U + x] = 255U;
            }
        }
        matteFrames.push_back(std::move(mf));
    }

    const auto [fgSize, fgTicks] = core::captureMediaFileSignature(fgPath);
    const core::TimeRange fullRange{core::RationalTime{0, core::kRate30},
                                    core::RationalTime{24, core::kRate30}};
    const std::string cacheKey =
        ai::AlphaMatteCache::computeCacheKey(fgPath, fgSize, fgTicks, fullRange, "modnet-apache2");
    const auto cpmtPath = matteCache.cacheFilePathForKey(cacheKey);
    ASSERT_TRUE(matteCache
                    .saveMatteFile(cpmtPath,
                                   cacheKey,
                                   "modnet-apache2",
                                   fgSize,
                                   fgTicks,
                                   fullRange,
                                   matteFrames)
                    .hasValue());

    core::Project proj;
    proj.assets.emplace(probedBg->asset.id, probedBg->asset);
    proj.assets.emplace(probedFg->asset.id, probedFg->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_matte_export"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip bgClip;
    bgClip.id = core::ClipId{"c_bg"};
    bgClip.source = core::MediaClipSource{probedBg->asset.id};
    bgClip.timelineStart = core::RationalTime{0, core::kRate30};
    bgClip.duration = core::RationalTime{24, core::kRate30};
    v1.clips.push_back(bgClip);

    core::Track v2;
    v2.id = core::TrackId{"v2"};
    v2.type = core::TrackType::Video;
    core::Clip fgClip;
    fgClip.id = core::ClipId{"c_fg"};
    fgClip.source = core::MediaClipSource{probedFg->asset.id};
    fgClip.timelineStart = core::RationalTime{0, core::kRate30};
    fgClip.duration = core::RationalTime{24, core::kRate30};
    fgClip.backgroundRemoval.enabled = true;
    fgClip.backgroundRemoval.modelId = "modnet-apache2";
    fgClip.backgroundRemoval.matteCachePath = cpmtPath;
    fgClip.backgroundRemoval.matteCacheKey = cacheKey;
    fgClip.backgroundRemoval.matteSourceIn = core::RationalTime{0, core::kRate30};
    fgClip.backgroundRemoval.matteSourceDuration = core::RationalTime{24, core::kRate30};
    fgClip.backgroundRemoval.sourceFileSizeSnapshot = fgSize;
    fgClip.backgroundRemoval.sourceLastWriteTicksSnapshot = fgTicks;
    fgClip.backgroundRemoval.feather = 0.04f;
    v2.clips.push_back(fgClip);

    seq.tracks.push_back(v1);
    seq.tracks.push_back(v2);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "matted_foreground_over_background.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.includeAudio = false;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, 24u);

    const auto frame = decodeVideoFrameToRgba(outMp4, core::RationalTime{10, core::kRate30});
    // Center `(320, 180)` = matted Green foreground (`G > 180, B < 75`)
    const auto centerPx = frame.pixelAt(320, 180);
    EXPECT_GT(centerPx[1], 180);
    EXPECT_LT(centerPx[2], 75);

    // Corners `(40, 40)` & `(600, 320)` = transparent matte -> reveals `V1` Blue (`B > 180, G < 80`)!
    const auto tlPx = frame.pixelAt(40, 40);
    const auto brPx = frame.pixelAt(600, 320);
    EXPECT_GT(tlPx[2], 180);
    EXPECT_LT(tlPx[1], 80);
    EXPECT_GT(brPx[2], 180);
    EXPECT_LT(brPx[1], 80);
}

TEST_F(ExportPipelineTestFixture,
       ExportsSpeedRampedAvClipWithSynchronizedVideoColorBandsAndAudioImpulses) {
    // 3.0s (`90` frames @ `30 fps`, `144,000` stereo samples @ `48 kHz`) source media:
    //   - `[0.0s .. 1.0s)` (`0..29`): Vivid Red + audio impulse at `0.50s`
    //   - `[1.0s .. 2.0s)` (`30..59`): Vivid Green + audio impulse at `1.50s`
    //   - `[2.0s .. 3.0s)` (`60..89`): Vivid Blue + audio impulse at `2.50s`
    media::test::SyntheticVideoConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.timeBase = AVRational{1, 30};
    cfg.nominalFps = AVRational{30, 1};
    cfg.includeStereoAudio = true;
    cfg.audioSampleRate = 48000;
    cfg.totalAudioSamples = 144000;
    cfg.audioImpulseTimesSec = {0.50, 1.50, 2.50};

    const Yuv8 vividRed = rgbToBt709Limited(230, 25, 25);
    const Yuv8 vividGreen = rgbToBt709Limited(25, 225, 40);
    const Yuv8 vividBlue = rgbToBt709Limited(25, 55, 235);

    std::vector<media::test::SyntheticFrameSpec> frames;
    frames.reserve(90);
    for (int i = 0; i < 90; ++i) {
        const Yuv8 c = (i < 30) ? vividRed : ((i < 60) ? vividGreen : vividBlue);
        frames.push_back({i, 1, c.y, c.u, c.v, false});
    }

    const auto srcPath = tempDir_ / "speed_ramp_rgb_impulses.mkv";
    ASSERT_TRUE(media::test::writeSyntheticFfv1Mkv(srcPath, cfg, frames));

    const auto probed = media::MediaProber::probeFile(srcPath, core::AssetId{"asset_ramp_av"});
    ASSERT_TRUE(probed.hasValue()) << probed.error().message;

    core::Project proj;
    proj.assets.emplace(probed->asset.id, probed->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_speed_ramp_export"};
    seq.width = 640;
    seq.height = 360;
    seq.frameRate = core::kRate30;
    seq.sampleRate = 48000;

    core::Track v1;
    v1.id = core::TrackId{"v1"};
    v1.type = core::TrackType::Video;
    core::Clip vClip;
    vClip.id = core::ClipId{"v_ramp"};
    vClip.source = core::MediaClipSource{probed->asset.id};
    vClip.timelineStart = core::RationalTime{0, core::kRate30};
    vClip.duration = core::RationalTime{90, core::kRate30};
    vClip.audioSettings.muted = true; // Dedicated linked A1 track carries audio
    vClip.linkGroupId = core::LinkGroupId{"lg_ramp"};
    v1.clips.push_back(vClip);

    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;
    core::Clip aClip;
    aClip.id = core::ClipId{"a_ramp"};
    aClip.source = core::MediaClipSource{probed->asset.id};
    aClip.timelineStart = core::RationalTime{0, core::kRate30};
    aClip.duration = core::RationalTime{90, core::kRate30};
    aClip.linkGroupId = core::LinkGroupId{"lg_ramp"};
    a1.clips.push_back(aClip);

    seq.tracks = {v1, a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // Apply `ease_in_out` (`0.45x -> 2.20x -> 0.45x`) speed ramp across linked V1 + A1!
    core::TimeRemap ramp;
    ramp.mode = core::TimeRemapMode::SpeedRampCurve;
    ramp.preservePitch = true;
    ramp.speedCurve = core::SpeedRampPresetCatalog::buildSpeedCurve("ease_in_out").value();

    core::CommandStack stack;
    core::RationalTime syncedDur{0, core::kRate30};
    ASSERT_TRUE(
        stack
            .execute(std::make_unique<core::SetTimeRemapRampCommand>(
                         seq.id, core::ClipId{"v_ramp"}, ramp, core::SetTimeRemapOptions{}, "", &syncedDur),
                     proj)
            .hasValue());

    const core::Clip& rampedVideoClip = proj.sequences.at(seq.id).tracks[0].clips[0];
    const core::Clip& rampedAudioClip = proj.sequences.at(seq.id).tracks[1].clips[0];
    ASSERT_EQ(rampedVideoClip.duration, syncedDur);
    ASSERT_EQ(rampedAudioClip.duration, syncedDur);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    const auto outMp4 = tempDir_ / "exported_speed_ramp_av.mp4";
    ExportPresetRegistry registry;
    auto settings = registry.makeSettingsFromPreset("draft_720p", outMp4).value();
    settings.width = 640;
    settings.height = 360;
    settings.frameRate = core::kRate30;

    const auto expRes = ExportSession::run(*snap.value(), settings);
    ASSERT_TRUE(expRes.hasValue()) << expRes.error().message;
    EXPECT_EQ(expRes->encodedVideoFrames, static_cast<std::uint64_t>(syncedDur.value()));

    // Re-probe exported MP4 & verify total duration matches integrated speed-ramp duration
    const auto outProbe = media::MediaProber::probeFile(outMp4);
    ASSERT_TRUE(outProbe.hasValue()) << outProbe.error().message;
    EXPECT_NEAR(outProbe->asset.duration.toSecondsDouble(), syncedDur.toSecondsDouble(), 0.08);

    // Verify video color-band transitions occur at `mapSourceTimeToClipTime(0.5s, 1.5s, 2.5s)`!
    const core::RationalTime tRedMid =
        rampedVideoClip.mapSourceTimeToClipTime(core::RationalTime{15, core::kRate30})
            .rescaledTo(core::kRate30, core::RoundingMode::Nearest);
    const core::RationalTime tGreenMid =
        rampedVideoClip.mapSourceTimeToClipTime(core::RationalTime{45, core::kRate30})
            .rescaledTo(core::kRate30, core::RoundingMode::Nearest);
    const core::RationalTime tBlueMid =
        rampedVideoClip.mapSourceTimeToClipTime(core::RationalTime{75, core::kRate30})
            .rescaledTo(core::kRate30, core::RoundingMode::Nearest);

    const auto frameRed = decodeVideoFrameToRgba(outMp4, tRedMid);
    EXPECT_GT(frameRed.pixelAt(320, 180)[0], 180);
    EXPECT_LT(frameRed.pixelAt(320, 180)[1], 75);

    const auto frameGreen = decodeVideoFrameToRgba(outMp4, tGreenMid);
    EXPECT_GT(frameGreen.pixelAt(320, 180)[1], 180);
    EXPECT_LT(frameGreen.pixelAt(320, 180)[0], 75);

    const auto frameBlue = decodeVideoFrameToRgba(outMp4, tBlueMid);
    EXPECT_GT(frameBlue.pixelAt(320, 180)[2], 180);
    EXPECT_LT(frameBlue.pixelAt(320, 180)[1], 90);

    // Decode exported AAC audio and verify all 3 impulse bursts align with `mapSourceTimeToClipTime`!
    auto aDec = audio::AudioClipDecoder::open(outMp4, 48000);
    ASSERT_TRUE(aDec.hasValue()) << aDec.error().message;
    const auto totalPcmFrames =
        static_cast<std::size_t>(std::llround(syncedDur.toSecondsDouble() * 48000.0));
    std::vector<float> exportedPcm(totalPcmFrames * 2U, 0.0f);
    ASSERT_TRUE(aDec.value()->readStereoFrames(0, totalPcmFrames, exportedPcm.data()));

    for (const double srcMarkSec : cfg.audioImpulseTimesSec) {
        const core::RationalTime srcT{
            static_cast<std::int64_t>(std::llround(srcMarkSec * 48000.0)),
            core::Rational{48000, 1}};
        const double expectedClipSec =
            rampedAudioClip.mapSourceTimeToClipTime(srcT).toSecondsDouble();
        const auto centerSample =
            static_cast<std::int64_t>(std::llround(expectedClipSec * 48000.0));
        const std::size_t lo =
            static_cast<std::size_t>(std::max<std::int64_t>(0, centerSample - 9600));
        const std::size_t hi =
            std::min<std::size_t>(totalPcmFrames, static_cast<std::size_t>(centerSample + 9600));

        float peak = 0.0f;
        std::size_t peakIdx = lo;
        for (std::size_t f = lo; f < hi; ++f) {
            const float a = std::abs(exportedPcm[f * 2U]);
            if (a > peak) {
                peak = a;
                peakIdx = f;
            }
        }
        const double measuredClipSec = static_cast<double>(peakIdx) / 48000.0;
        EXPECT_GT(peak, 0.25f) << "Exported audio impulse attenuated/missing for src=" << srcMarkSec;
        EXPECT_NEAR(measuredClipSec, expectedClipSec, 0.055)
            << "Exported MP4 A/V impulse desync at src=" << srcMarkSec;
    }
}

} // namespace
} // namespace cutpro::export_engine
