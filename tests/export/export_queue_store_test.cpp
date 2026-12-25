#include <cutpro/export/pipeline/export_session.h>
#include <cutpro/export/presets/export_preset_registry.h>
#include <cutpro/export/queue/export_queue_store.h>
#include <cutpro/media/decode/video_decoder.h>
#include <cutpro/media/probe/media_prober.h>
#include <cutpro/render/rhi/rhi_context.h>

#include "../media/synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace cutpro::export_engine {
namespace {

namespace fs = std::filesystem;

class ExportQueueStoreTest : public ::testing::Test {
protected:
    void SetUp() override {
        render::ensureGuiPlatformInitialized();
        static std::atomic<int> sCounter{0};
        dir_ = fs::temp_directory_path() /
               ("cutpro_eq_store_" + std::to_string(++sCounter) + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir_ / "media");
        fs::create_directories(dir_ / "out");
    }

    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir_, ec);
    }

    [[nodiscard]] fs::path makeClipFile(const std::string& name,
                                        int width,
                                        int height,
                                        int frames,
                                        std::uint8_t luma) const {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = width;
        cfg.height = height;
        cfg.timeBase = AVRational{1, 30};
        cfg.includeStereoAudio = true;
        cfg.totalAudioSamples = frames * 1600;
        std::vector<media::test::SyntheticFrameSpec> specs;
        specs.reserve(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            specs.push_back({i, 1, luma, 128, 128, true});
        }
        const fs::path p = dir_ / "media" / name;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(p, cfg, specs));
        return p;
    }

    [[nodiscard]] core::Project makeSampleProject(const fs::path& mediaPath,
                                                  std::uint32_t seqW = 1920,
                                                  std::uint32_t seqH = 1080) const {
        auto probed = media::MediaProber::probeFile(mediaPath, core::AssetId{"asset_1"});
        EXPECT_TRUE(probed.hasValue());

        core::Project proj;
        proj.schemaVersion = 1;
        proj.name = "Sample Queue Project";
        if (probed.hasValue()) {
            proj.assets.emplace(probed->asset.id, probed->asset);
        }

        core::Clip clip;
        clip.id = core::ClipId{"clip_1"};
        clip.name = "Main Clip";
        clip.source = core::MediaClipSource{core::AssetId{"asset_1"}};
        clip.timelineStart = core::RationalTime{0, core::kRate30};
        clip.sourceIn = core::RationalTime{0, core::kRate30};
        clip.duration = core::RationalTime{15, core::kRate30};

        core::Track vTrack;
        vTrack.id = core::TrackId{"v1"};
        vTrack.type = core::TrackType::Video;
        vTrack.clips.push_back(clip);

        core::Sequence seq;
        seq.id = core::SequenceId{"seq_1"};
        seq.name = "Main";
        seq.width = seqW;
        seq.height = seqH;
        seq.frameRate = core::kRate30;
        seq.tracks.push_back(std::move(vTrack));

        proj.activeSequenceId = seq.id;
        proj.sequences.emplace(seq.id, std::move(seq));
        return proj;
    }

    [[nodiscard]] static double decodeMeanLuma(const fs::path& videoFile) {
        auto dec = media::VideoDecoder::open(
            videoFile, media::VideoDecoderOptions{media::HwAccelMode::ForceSoftware, true});
        EXPECT_TRUE(dec.hasValue());
        if (!dec.hasValue()) return 0.0;
        auto frame = dec.value()->decodeFrameAt(core::RationalTime{2, core::kRate30});
        EXPECT_TRUE(frame.hasValue());
        if (!frame.hasValue()) return 0.0;
        const auto& f = *frame.value();
        double sum = 0.0;
        for (std::uint32_t y = 0; y < f.height; ++y) {
            const std::uint8_t* row = f.planeY.data() + static_cast<std::size_t>(y) * f.strideY;
            for (std::uint32_t x = 0; x < f.width; ++x) {
                sum += static_cast<double>(row[x]);
            }
        }
        return sum / (static_cast<double>(f.width) * static_cast<double>(f.height));
    }

    fs::path dir_;
};

TEST_F(ExportQueueStoreTest, PathNormalizationAndUniqueNaming) {
#ifdef _WIN32
    EXPECT_TRUE(outputPathsConflict(dir_ / "out" / "Video.MP4", dir_ / "out" / "." / "video.mp4"));
#endif
    EXPECT_FALSE(outputPathsConflict(dir_ / "out" / "a.mp4", dir_ / "out" / "b.mp4"));

    const fs::path existing = dir_ / "out" / "clip.mp4";
    std::ofstream(existing) << "existing";

    const std::vector<fs::path> reserved{dir_ / "out" / "clip_2.mp4"};
    const fs::path unique = uniqueOutputPathForQueue(existing, reserved, /*avoidExistingOnDisk=*/true);
    EXPECT_EQ(unique.filename(), fs::path("clip_3.mp4"));
}

TEST_F(ExportQueueStoreTest, SerializationRoundTripAndWorkingBecomesInterrupted) {
    const fs::path srcFile = makeClipFile("src.mkv", 320, 180, 15, 160);
    auto sharedProj = std::make_shared<const core::Project>(makeSampleProject(srcFile));
    const ExportPresetRegistry presets;
    const auto p1080 = presets.findPreset("mp4_1080p");
    const auto pAudio = presets.findPreset("audio_m4a");
    ASSERT_TRUE(p1080.has_value() && pAudio.has_value());

    const auto range = core::TimeRange::make(
        core::RationalTime{0, core::kRate30}, core::RationalTime{10, core::kRate30});
    ASSERT_TRUE(range.hasValue());

    auto e1 = buildFrozenQueueEntry(
        sharedProj, core::SequenceId{"seq_1"}, "id_1", "My Show",
        p1080->id, p1080->name, p1080->options, dir_ / "out" / "one.mp4",
        range.value(), /*allowOverwrite=*/false, false, false);
    auto e2 = buildFrozenQueueEntry(
        sharedProj, core::SequenceId{"seq_1"}, "id_2", "My Show",
        pAudio->id, pAudio->name, pAudio->options, dir_ / "out" / "two.m4a",
        std::nullopt, /*allowOverwrite=*/true, false, false);
    ASSERT_TRUE(e1.hasValue() && e2.hasValue());

    // Simulate app exit while entry 1 was Working and entry 2 was Waiting
    e1->state = ExportQueueState::Working;

    ExportQueueDocument doc;
    doc.afterFinish = ExportQueueFinishAction::PlaySound;
    doc.entries.push_back(std::move(e1.value()));
    doc.entries.push_back(std::move(e2.value()));

    const fs::path queueJsonPath = dir_ / "export_queue.json";
    ASSERT_TRUE(saveExportQueueToFile(doc, queueJsonPath).hasValue());

    const ExportQueueLoadResult loaded = loadExportQueueFromFile(queueJsonPath);
    EXPECT_TRUE(loaded.fileExisted);
    EXPECT_FALSE(loaded.damaged) << loaded.errorMessage;
    EXPECT_EQ(loaded.document.afterFinish, ExportQueueFinishAction::PlaySound);
    ASSERT_EQ(loaded.document.entries.size(), 2U);

    // Working entry must reload as Interrupted!
    EXPECT_EQ(loaded.document.entries[0].id, "id_1");
    EXPECT_EQ(loaded.document.entries[0].state, ExportQueueState::Interrupted);
    EXPECT_FALSE(loaded.document.entries[0].errorText.empty());
    EXPECT_TRUE(loaded.document.entries[0].settings.exportRange.has_value());
    EXPECT_FALSE(loaded.document.entries[0].settings.allowOverwrite);

    // Waiting entry stays Waiting and shares the deduplicated Project instance
    EXPECT_EQ(loaded.document.entries[1].id, "id_2");
    EXPECT_EQ(loaded.document.entries[1].state, ExportQueueState::Waiting);
    EXPECT_EQ(loaded.document.entries[0].frozenProject.get(),
              loaded.document.entries[1].frozenProject.get());
    EXPECT_NE(loaded.document.entries[1].frozenSnapshot, nullptr);
}

TEST_F(ExportQueueStoreTest, DamagedQueueFilesRecoverSafelyWithoutCrashing) {
    const std::vector<std::string> badPayloads = {
        "",
        "{ truncated json...",
        R"({"schemaVersion": 99, "projects": [], "entries": []})",
        R"({"schemaVersion": 1, "projects": "not_an_array", "entries": []})",
        R"({"schemaVersion": 1, "projects": [{"key":"p0","projectJson":"{broken}"}], "entries": []})",
        R"({"schemaVersion": 1, "projects": [], "entries": [{"id":"x"}]})",
    };

    for (std::size_t i = 0; i < badPayloads.size(); ++i) {
        const fs::path p = dir_ / ("bad_" + std::to_string(i) + ".json");
        {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            out << badPayloads[i];
        }
        const auto res = loadExportQueueFromFile(p);
        EXPECT_TRUE(res.fileExisted) << i;
        EXPECT_TRUE(res.damaged) << i;
        EXPECT_FALSE(res.errorMessage.empty()) << i;
        EXPECT_TRUE(res.document.entries.empty()) << i;
    }

    // Non-existent queue file is NOT marked damaged
    const auto missing = loadExportQueueFromFile(dir_ / "does_not_exist.json");
    EXPECT_FALSE(missing.fileExisted);
    EXPECT_FALSE(missing.damaged);
    EXPECT_TRUE(missing.document.entries.empty());
}

TEST_F(ExportQueueStoreTest, OverwriteProtectionFreeSpaceMissingMediaAndOriginalsInsteadOfProxies) {
    const fs::path origPath = makeClipFile("orig_hd.mkv", 640, 360, 15, 205);
    const fs::path proxyPath = makeClipFile("proxy_small.mkv", 160, 90, 15, 35);

    core::Project proj = makeSampleProject(origPath, 640, 360);
    auto& asset = proj.assets.at(core::AssetId{"asset_1"});
    asset.proxy.status = core::ProxyStatus::Ready;
    asset.proxy.proxyPath = proxyPath;
    asset.proxy.width = 160;
    asset.proxy.height = 90;

    auto sharedProj = std::make_shared<const core::Project>(proj);
    ExportOptions opts;
    opts.shortSide = 0; // Keep 640x360 original size

    // 1. Overwrite refused when allowOverwrite == false and target already exists
    const fs::path preExisting = dir_ / "out" / "dont_clobber.mp4";
    {
        std::ofstream f(preExisting, std::ios::binary);
        f << "precious_bytes";
    }
    auto noOverwriteEntry = buildFrozenQueueEntry(
        sharedProj, core::SequenceId{"seq_1"}, "e_no_ow", "Proj",
        "mp4_1080p", "1080p", opts, preExisting, std::nullopt,
        /*allowOverwrite=*/false, false, false);
    ASSERT_TRUE(noOverwriteEntry.hasValue());
    const auto owRes = ExportSession::run(
        *noOverwriteEntry->frozenSnapshot, noOverwriteEntry->settings);
    EXPECT_FALSE(owRes.hasValue());
    EXPECT_EQ(owRes.error().code, core::ErrorCode::AlreadyExists);
    EXPECT_EQ(fs::file_size(preExisting), 14U);

    // 2. Insufficient free disk space checked before start
    const fs::path noSpaceOut = dir_ / "out" / "no_space.mp4";
    auto spaceEntry = buildFrozenQueueEntry(
        sharedProj, core::SequenceId{"seq_1"}, "e_space", "Proj",
        "mp4_1080p", "1080p", opts, noSpaceOut, std::nullopt,
        /*allowOverwrite=*/false, false, false);
    ASSERT_TRUE(spaceEntry.hasValue());
    ExportRuntimeHooks lowDiskHooks;
    lowDiskHooks.queryAvailableBytes = [](const fs::path&) -> std::optional<std::uint64_t> {
        return 1024ULL; // Only 1 KB free
    };
    const auto spaceRes = ExportSession::run(
        *spaceEntry->frozenSnapshot, spaceEntry->settings, {}, {}, lowDiskHooks);
    EXPECT_FALSE(spaceRes.hasValue());
    EXPECT_NE(spaceRes.error().message.find("Not enough free space"), std::string::npos);
    EXPECT_FALSE(fs::exists(noSpaceOut));

    // 3. Originals used instead of proxies!
    const fs::path fullResOut = dir_ / "out" / "full_res.mp4";
    auto fullEntry = buildFrozenQueueEntry(
        sharedProj, core::SequenceId{"seq_1"}, "e_full", "Proj",
        "mp4_1080p", "1080p", opts, fullResOut, std::nullopt,
        /*allowOverwrite=*/false, false, false);
    ASSERT_TRUE(fullEntry.hasValue());
    const auto fullRes = ExportSession::run(
        *fullEntry->frozenSnapshot, fullEntry->settings);
    ASSERT_TRUE(fullRes.hasValue()) << fullRes.error().message;
    EXPECT_TRUE(fullRes->bypassedProxies);
    EXPECT_EQ(fullRes->width, 640U);
    EXPECT_EQ(fullRes->height, 360U);
    // Decoded luma must match bright original (~205), NOT dark proxy (~35)!
    EXPECT_GT(decodeMeanLuma(fullResOut), 180.0);

    // 4. Missing original media fails with clear error even though proxy file still exists!
    fs::remove(origPath);
    ASSERT_TRUE(fs::exists(proxyPath));
    const fs::path missingOut = dir_ / "out" / "missing_orig.mp4";
    auto missingEntry = buildFrozenQueueEntry(
        sharedProj, core::SequenceId{"seq_1"}, "e_miss", "Proj",
        "mp4_1080p", "1080p", opts, missingOut, std::nullopt,
        /*allowOverwrite=*/false, false, false);
    ASSERT_TRUE(missingEntry.hasValue());
    const auto missingRes = ExportSession::run(
        *missingEntry->frozenSnapshot, missingEntry->settings);
    ASSERT_FALSE(missingRes.hasValue());
    EXPECT_EQ(missingRes.error().code, core::ErrorCode::NotFound);
    EXPECT_NE(missingRes.error().message.find("Missing media file"), std::string::npos);
    EXPECT_FALSE(fs::exists(missingOut));
}

} // namespace
} // namespace cutpro::export_engine
