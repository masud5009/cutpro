#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/matting_commands.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <system_error>

namespace cutpro::core {
namespace {

class BackgroundRemovalCoreTest : public ::testing::Test {
protected:
    void SetUp() override {
        tempDir_ = std::filesystem::temp_directory_path() / "cutpro_bg_core_tests";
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

TEST_F(BackgroundRemovalCoreTest, SerializationRoundTripBackwardCompatAndTemplatePathStripping) {
    Project proj;
    proj.name = "BgRemovalSerialization";

    MediaAsset asset;
    asset.id = AssetId{"asset_portrait"};
    asset.name = "Portrait.mp4";
    asset.filePath = tempDir_ / "user_local_secret_portrait.mp4";
    asset.kind = MediaKind::Video;
    asset.duration = RationalTime{120, kRate30};
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Main";
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    Clip clip;
    clip.id = ClipId{"clip_1"};
    clip.name = "Subject";
    clip.source = MediaClipSource{asset.id};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.duration = RationalTime{60, kRate30};
    clip.sourceIn = RationalTime{15, kRate30};
    clip.backgroundRemoval.enabled = true;
    clip.backgroundRemoval.modelId = "mediapipe-selfie-apache2";
    clip.backgroundRemoval.modelPath = "C:/Users/PrivateUser/models/selfie_apache2.onnx";
    clip.backgroundRemoval.matteCachePath = "C:/Users/PrivateUser/AppData/Local/CutPro/mattes/abc.cpmt";
    clip.backgroundRemoval.matteCacheKey = "abc123key";
    clip.backgroundRemoval.matteSourceIn = RationalTime{15, kRate30};
    clip.backgroundRemoval.matteSourceDuration = RationalTime{60, kRate30};
    clip.backgroundRemoval.sourceFileSizeSnapshot = 987654ULL;
    clip.backgroundRemoval.sourceLastWriteTicksSnapshot = 123456789LL;
    clip.backgroundRemoval.feather = 0.22f;
    clip.backgroundRemoval.edgeExpand = -0.15f;
    clip.backgroundRemoval.invert = true;

    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // 1. Lossless JSON round-trip
    const auto jsonRes = serializeProjectToJson(proj);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    EXPECT_EQ(loadedRes->sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval,
              clip.backgroundRemoval);

    // 2. `.cptpl` template export strips machine-local `modelPath` and `matteCachePath` while
    //    preserving `feather`, `edgeExpand`, `invert`, and `modelId`!
    TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateId = "tpl_bg";
    manifest.templateName = "Cutout Intro";
    PlaceholderSlot slot;
    slot.id = PlaceholderId{"slot_1"};
    slot.label = "Talent Clip";
    slot.boundClipId = clip.id;
    slot.expectedMediaType = PlaceholderMediaType::Video;
    slot.targetDuration = clip.duration;
    manifest.placeholders.push_back(slot);

    const auto tplRes = exportProjectToTemplate(proj, manifest);
    ASSERT_TRUE(tplRes.hasValue()) << tplRes.error().message;
    const auto& tplBg =
        tplRes->templateProject.sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval;
    EXPECT_TRUE(tplBg.modelPath.empty());
    EXPECT_TRUE(tplBg.matteCachePath.empty());
    EXPECT_TRUE(tplBg.matteCacheKey.empty());
    EXPECT_FLOAT_EQ(tplBg.feather, 0.22f);
    EXPECT_FLOAT_EQ(tplBg.edgeExpand, -0.15f);
    EXPECT_TRUE(tplBg.invert);
}

TEST_F(BackgroundRemovalCoreTest, TrimModelAndSourceSignatureInvalidationPlusUndoableCommand) {
    const auto mediaFile = tempDir_ / "source_clip.mkv";
    const auto cpmtFile = tempDir_ / "cached_matte.cpmt";
    {
        std::ofstream mf(mediaFile, std::ios::binary);
        mf << "synthetic_video_payload_v1";
        std::ofstream cf(cpmtFile, std::ios::binary);
        cf << "CPMT_stub";
    }
    const auto [origSize, origTicks] = captureMediaFileSignature(mediaFile);
    ASSERT_GT(origSize, 0u);

    Project proj;
    MediaAsset asset;
    asset.id = AssetId{"asset_1"};
    asset.filePath = mediaFile;
    asset.duration = RationalTime{150, kRate30};
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.frameRate = kRate30;
    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    Clip clip;
    clip.id = ClipId{"clip_1"};
    clip.source = MediaClipSource{asset.id};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.sourceIn = RationalTime{30, kRate30};
    clip.duration = RationalTime{60, kRate30}; // requires source [30..90)
    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // Initially no matte cache -> invalid
    EXPECT_FALSE(isMatteCacheValidForClip(
        proj.sequences.at(seq.id).tracks[0].clips[0], proj.assets.at(asset.id)));

    // Apply `SetBackgroundRemovalCommand` covering `[30, 90)`
    BackgroundRemovalSettings bg;
    bg.enabled = true;
    bg.modelId = "modnet-apache2";
    bg.matteCachePath = cpmtFile;
    bg.matteCacheKey = "key_30_90";
    bg.matteSourceIn = RationalTime{30, kRate30};
    bg.matteSourceDuration = RationalTime{60, kRate30};
    bg.sourceFileSizeSnapshot = origSize;
    bg.sourceLastWriteTicksSnapshot = origTicks;
    bg.feather = 0.10f;

    CommandStack stack;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<SetBackgroundRemovalCommand>(
                                 seq.id, clip.id, bg, "", "Apply Matte"),
                             proj)
                    .hasValue());

    const Clip& liveClip = proj.sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_TRUE(isMatteCacheValidForClip(liveClip, asset, "modnet-apache2"));

    // 1. Trimming INWARD (`[40, 80)` inside `[30, 90)`) remains VALID!
    Clip inwardTrim = liveClip;
    inwardTrim.sourceIn = RationalTime{40, kRate30};
    inwardTrim.duration = RationalTime{40, kRate30};
    EXPECT_TRUE(isMatteCacheValidForClip(inwardTrim, asset, "modnet-apache2"));

    // 2. Trimming OUTWARD past tail (`[30, 105)`) or before head (`[15, 75)`) INVALIDATES cache!
    Clip tailExtended = liveClip;
    tailExtended.duration = RationalTime{75, kRate30};
    EXPECT_FALSE(isMatteCacheValidForClip(tailExtended, asset, "modnet-apache2"));

    Clip headExtended = liveClip;
    headExtended.sourceIn = RationalTime{15, kRate30};
    EXPECT_FALSE(isMatteCacheValidForClip(headExtended, asset, "modnet-apache2"));

    // 3. Changing expected model ID INVALIDATES cache!
    EXPECT_FALSE(isMatteCacheValidForClip(liveClip, asset, "u2netp-apache2"));

    // 4. Slider drag coalescing (`mergeKey`) merges multiple feather drags into 1 Undo step!
    BackgroundRemovalSettings f1 = bg;
    f1.feather = 0.25f;
    BackgroundRemovalSettings f2 = bg;
    f2.feather = 0.45f;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<SetBackgroundRemovalCommand>(
                                 seq.id, clip.id, f1, "feather:clip_1"),
                             proj)
                    .hasValue());
    ASSERT_TRUE(stack
                    .execute(std::make_unique<SetBackgroundRemovalCommand>(
                                 seq.id, clip.id, f2, "feather:clip_1"),
                             proj)
                    .hasValue());
    EXPECT_FLOAT_EQ(proj.sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval.feather, 0.45f);

    // Single undo reverts coalesced feather drag back to 0.10f; second undo reverts initial matte!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_FLOAT_EQ(proj.sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval.feather, 0.10f);
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_FALSE(proj.sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval.enabled);
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[0].clips[0].backgroundRemoval.enabled);

    // 5. Modifying source media file size on disk INVALIDATES cache!
    {
        std::ofstream mf(mediaFile, std::ios::binary | std::ios::app);
        mf << "_appended_bytes";
    }
    EXPECT_FALSE(isMatteCacheValidForClip(
        proj.sequences.at(seq.id).tracks[0].clips[0], asset, "modnet-apache2"));
}

} // namespace
} // namespace cutpro::core
