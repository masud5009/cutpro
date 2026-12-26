#include "app_workspace.h"

#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/sequence_settings_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/encoders/hw_sw_encoder_selector.h>
#include <cutpro/export/pipeline/video_upscaler.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/rhi_context.h>
#include <cutpro/render/rhi/texture_pool.h>

#include <QCoreApplication>

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::app {
namespace {

namespace fs = std::filesystem;

class HardeningRecoveryTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = fs::temp_directory_path() / ("cutpro_harden_" + std::to_string(stamp));
        fs::create_directories(root_ / "app");
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    fs::path root_;
};

TEST_F(HardeningRecoveryTest, RotatingAutosaveRecoversFromDamagedEmptyAndTruncatedFiles) {
    auto ws = std::make_unique<AppWorkspace>(root_ / "app");
    ProjectController* pc = ws->project();

    // Save baseline valid project file
    const fs::path mainProj = root_ / "good_project.cutpro";
    ASSERT_TRUE(pc->saveProjectAsPath(QString::fromStdU16String(mainProj.u16string())));

    // Create 6 edits + autosaves -> rotates cleanly, keeps at most kMaxAutosaveHistory (5)
    for (int i = 0; i < 6; ++i) {
        core::SequenceSettingsPatch patch;
        patch.updateCoverFrame = true;
        patch.coverFrameTimestamp = core::RationalTime{i * 15, core::kRate30};
        ASSERT_TRUE(pc->executeCommand(std::make_unique<core::ModifySequenceSettingsCommand>(
            pc->activeSequenceId(),
            std::move(patch),
            std::string{},
            "Edit " + std::to_string(i))));
        pc->triggerAutosave(true);
    }
    EXPECT_TRUE(pc->hasRecoveryAvailable());

    // Confirm no stray .tmp files remain
    const fs::path autosaveDir = root_ / "app" / "autosave";
    for (const auto& e : fs::directory_iterator(autosaveDir)) {
        EXPECT_EQ(e.path().filename().string().find(".tmp."), std::string::npos);
    }

    // Corrupt latest with EMPTY file (0 bytes) and backup #1 with TRUNCATED half-written JSON
    {
        std::ofstream f(pc->autosaveBackupPath(0), std::ios::binary | std::ios::trunc);
    }
    {
        std::ofstream f(pc->autosaveBackupPath(1), std::ios::binary | std::ios::trunc);
        f << "{\"schemaVersion\":1,\"name\":\"HalfWr";
    }
    // Backup #2 stays intact! Should automatically recover from #2 and keep it until saved/discarded.
    ASSERT_TRUE(pc->recoverFromAutosave());
    EXPECT_NE(pc->statusMessage().indexOf(QStringLiteral("older backup")), -1);
    EXPECT_TRUE(pc->isDirty());
    EXPECT_TRUE(fs::exists(pc->autosaveBackupPath(2)));

    // Corrupt ALL slots -> recovery fails cleanly without crashing or losing open project
    for (int i = 0; i < ProjectController::kMaxAutosaveHistory; ++i) {
        std::ofstream f(pc->autosaveBackupPath(i), std::ios::binary | std::ios::trunc);
        f << "not json at all {{{";
    }
    EXPECT_FALSE(pc->recoverFromAutosave());
    // Original saved project file on disk is still 100% intact
    const auto reloaded = core::loadProjectFromFile(mainProj);
    ASSERT_TRUE(reloaded.hasValue()) << reloaded.error().message;

    // Empty & half-written direct project loads return clear errors
    const fs::path emptyFile = root_ / "empty.cutpro";
    { std::ofstream f(emptyFile, std::ios::binary | std::ios::trunc); }
    EXPECT_FALSE(core::loadProjectFromFile(emptyFile).hasValue());

    const fs::path halfFile = root_ / "half.cutpro";
    { std::ofstream f(halfFile, std::ios::binary | std::ios::trunc); f << "{\"schemaVersion\":1"; }
    EXPECT_FALSE(core::loadProjectFromFile(halfFile).hasValue());

    // Stray .tmp.* files are cleaned up on next startup
    const fs::path strayTmp = autosaveDir / "recovery_latest.cutpro.tmp.12345";
    { std::ofstream f(strayTmp); f << "partial"; }
    ws->shutdown();
    ws.reset();

    auto ws2 = std::make_unique<AppWorkspace>(root_ / "app");
    EXPECT_FALSE(fs::exists(strayTmp));
    ws2->shutdown();
}

TEST_F(HardeningRecoveryTest, UnusualSituationsHandleErrorsGracefully) {
    // 1. Disconnected drive / missing media path
    const auto probeRes = media::MediaProber::probeFile(
        fs::path(L"Z:\\cutpro_missing_drive_xyz\\gone.mp4"), core::AssetId{"missing"});
    EXPECT_FALSE(probeRes.hasValue());

    // 2. Full disk check in upscale refuses write without touching output
    export_engine::UpscaleRequest upReq;
    upReq.inputPath = root_ / "nonexistent.mp4";
    upReq.outputPath = root_ / "out.mp4";
    upReq.queryAvailableBytes = [](const fs::path&) -> std::uint64_t { return 0ULL; };
    EXPECT_FALSE(export_engine::upscaleVideoFile(upReq).hasValue());
    EXPECT_FALSE(fs::exists(upReq.outputPath));

    // 3. Audio device callback works cleanly without physical device (headless safe)
    audio::MasterAudioClock clock(48000);
    audio::LockFreePcmRingBuffer ring(4096);
    audio::AudioOutputDevice dev(clock, ring);
    EXPECT_FALSE(dev.isOpen());
    EXPECT_FALSE(dev.consumeDeviceChanged());
    std::vector<float> buf(960, 1.0f);
    // When paused: outputs silence and does not advance rendered frames
    dev.renderCallback(buf.data(), 480);
    EXPECT_EQ(dev.renderedCallbackFrames(), 0U);
    EXPECT_FLOAT_EQ(buf[0], 0.0f);
    // When playing with no device / empty ring: outputs silence, records underrun, advances
    clock.play();
    dev.renderCallback(buf.data(), 480);
    EXPECT_EQ(dev.renderedCallbackFrames(), 480U);
    EXPECT_EQ(dev.underrunCount(), 1U);
    clock.pause();

    // 4. Null/invalid GPU backend fails cleanly without crashing
    render::RhiInitOptions opts;
    opts.backend = render::RhiBackendPreference::Null;
    auto rhiRes = render::RhiContext::createOffscreen(opts);
    if (rhiRes.hasValue()) {
        render::TexturePool pool(rhiRes.value()->rhi(), 16ULL * 1024ULL * 1024ULL);
        render::Compositor comp(*rhiRes.value(), pool);
        render::RenderFrameDescriptor desc;
        desc.targetWidth = 64;
        desc.targetHeight = 64;
        auto frameRes = comp.renderToRgba8(desc);
        (void)frameRes; // Must not crash on Null RHI backend
    }

    // 5. Encoder selector with unavailable codec fails cleanly (no crash)
    export_engine::ExportSettings es;
    es.videoCodec = export_engine::VideoCodecPreference::None;
    EXPECT_FALSE(export_engine::HwSwEncoderSelector::openVideoEncoder(es, 0).hasValue());
}

TEST_F(HardeningRecoveryTest, ScaleTest2000ClipsAnd500MediaFilesStaysResponsive) {
    core::Project p;
    p.name = "Large Scale Test";

    constexpr int kAssets = 500;
    constexpr int kClips = 2000;

    for (int i = 0; i < kAssets; ++i) {
        core::MediaAsset a;
        a.id = core::AssetId("asset_" + std::to_string(i));
        a.name = "Clip " + std::to_string(i);
        a.kind = core::MediaKind::Video;
        a.filePath = "C:/media/folder_" + std::to_string(i / 25) + "/clip_" + std::to_string(i) + ".mp4";
        a.duration = core::RationalTime{300, core::kRate30};
        a.video = core::VideoStreamInfo{1920, 1080};
        p.assets.emplace(a.id, std::move(a));
    }

    core::Sequence seq;
    seq.id = core::SequenceId("seq_big");
    seq.name = "Main";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = core::kRate30;
    constexpr int kTracks = 10;
    for (int t = 0; t < kTracks; ++t) {
        core::Track tr;
        tr.id = core::TrackId("v" + std::to_string(t));
        tr.name = "V" + std::to_string(t + 1);
        tr.type = core::TrackType::Video;
        seq.tracks.push_back(std::move(tr));
    }
    for (int i = 0; i < kClips; ++i) {
        const int t = i % kTracks;
        const int slot = i / kTracks;
        core::Clip c;
        c.id = core::ClipId("clip_" + std::to_string(i));
        c.name = "C" + std::to_string(i);
        c.source = core::MediaClipSource{core::AssetId("asset_" + std::to_string(i % kAssets))};
        c.timelineStart = core::RationalTime{slot * 30, core::kRate30};
        c.duration = core::RationalTime{30, core::kRate30};
        seq.tracks[t].clips.push_back(std::move(c));
    }
    p.sequences.emplace(seq.id, std::move(seq));
    p.activeSequenceId = core::SequenceId("seq_big");

    const auto t0 = std::chrono::steady_clock::now();
    const auto snap = core::SequenceSnapshot::create(p, core::SequenceId("seq_big"), 1);
    const auto t1 = std::chrono::steady_clock::now();
    ASSERT_TRUE(snap.hasValue());

    const auto json = core::serializeProjectToJson(p, -1);
    const auto t2 = std::chrono::steady_clock::now();
    ASSERT_TRUE(json.hasValue());

    const auto loaded = core::deserializeProjectFromJson(json.value());
    const auto t3 = std::chrono::steady_clock::now();
    ASSERT_TRUE(loaded.hasValue());
    EXPECT_EQ(loaded->assets.size(), static_cast<std::size_t>(kAssets));

    const double snapMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double serMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
    const double deserMs = std::chrono::duration<double, std::milli>(t3 - t2).count();
    RecordProperty("snapshot_ms", static_cast<int>(snapMs));
    RecordProperty("serialize_ms", static_cast<int>(serMs));
    RecordProperty("deserialize_ms", static_cast<int>(deserMs));

    // Must stay snappy (well under 5 s even in unoptimized Debug builds!)
    EXPECT_LT(snapMs, 2000.0);
    EXPECT_LT(serMs, 5000.0);
    EXPECT_LT(deserMs, 5000.0);

    // Save/load round-trip on disk with atomic flush
    const fs::path bigFile = root_ / "big_2000.cutpro";
    const auto t4 = std::chrono::steady_clock::now();
    ASSERT_TRUE(core::saveProjectToFile(p, bigFile, -1).hasValue());
    const auto t5 = std::chrono::steady_clock::now();
    const auto fromDisk = core::loadProjectFromFile(bigFile);
    const auto t6 = std::chrono::steady_clock::now();
    ASSERT_TRUE(fromDisk.hasValue());
    EXPECT_EQ(fromDisk->assets.size(), static_cast<std::size_t>(kAssets));

    const double saveMs = std::chrono::duration<double, std::milli>(t5 - t4).count();
    const double loadMs = std::chrono::duration<double, std::milli>(t6 - t5).count();
    std::printf("[Scale 2000c/500a] snapshot=%.1f ms  serialize=%.1f ms  deserialize=%.1f ms  disk_save=%.1f ms  disk_load=%.1f ms  size=%llu bytes\n",
                snapMs, serMs, deserMs, saveMs, loadMs,
                static_cast<unsigned long long>(fs::file_size(bigFile)));
    RecordProperty("disk_save_ms", static_cast<int>(saveMs));
    RecordProperty("disk_load_ms", static_cast<int>(loadMs));
}

} // namespace
} // namespace cutpro::app
