#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/template_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace cutpro::core {
namespace {

[[nodiscard]] std::string readRawFileText(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

[[nodiscard]] std::filesystem::path locateRepoAssetsDir() {
    std::vector<std::filesystem::path> candidates = {
        std::filesystem::current_path() / "assets",
        std::filesystem::current_path() / ".." / "assets",
        std::filesystem::current_path() / ".." / ".." / "assets",
        std::filesystem::path("d:/cutpro/assets"),
    };
    std::error_code ec;
    for (const auto& c : candidates) {
        if (std::filesystem::exists(c / "stickers", ec)) {
            return std::filesystem::weakly_canonical(c, ec);
        }
    }
    return {};
}

class TemplatesCoreTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> sSeq{1};
        const auto tag = std::to_string(sSeq.fetch_add(1)) + "_" +
                         std::to_string(
                             std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path() / ("cutpro_step24_core_" + tag);
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    std::filesystem::path tempDir_;
};

TEST_F(TemplatesCoreTest, FullProjectToTemplateRoundTripStripsLocalPathsAndPreservesAllCreativeState) {
    Project srcProj;
    srcProj.name = "Creator Edit";

    // Local user media assets with sensitive absolute Windows paths & proxy paths
    MediaAsset assetA;
    assetA.id = AssetId{"user_asset_a"};
    assetA.name = "My Private Clip A";
    assetA.filePath = std::filesystem::path("C:/Users/Alice/Videos/secret_clip_a.mp4");
    assetA.kind = MediaKind::VideoAudio;
    assetA.duration = RationalTime{180, kRate30};
    assetA.video = VideoStreamInfo{1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    assetA.audio = AudioStreamInfo{48000, 2, "aac"};
    assetA.proxy.proxyPath = std::filesystem::path("C:/Users/Alice/AppData/Local/proxy_secret_a.mp4");
    assetA.proxy.status = ProxyStatus::Ready;

    MediaAsset assetB = assetA;
    assetB.id = AssetId{"user_asset_b"};
    assetB.name = "My Private Clip B";
    assetB.filePath = std::filesystem::path("D:/PrivateVault/secret_clip_b.mov");

    MediaAsset unusedAsset = assetA;
    unusedAsset.id = AssetId{"unused_bin_asset"};
    unusedAsset.filePath = std::filesystem::path("C:/Users/Alice/Desktop/unused_private.mp4");

    srcProj.assets.emplace(assetA.id, assetA);
    srcProj.assets.emplace(assetB.id, assetB);
    srcProj.assets.emplace(unusedAsset.id, unusedAsset);

    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.name = "Main 16:9";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate30;
    seq.sampleRate = 48000;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    Track a1;
    a1.id = TrackId{"a1"};
    a1.type = TrackType::Audio;

    // Slot 1: Linked A/V clip with Teal & Orange filter + Bezier opacity & position keyframes
    Clip c1;
    c1.id = ClipId{"v_slot_1"};
    c1.name = "Opener Clip";
    c1.source = MediaClipSource{assetA.id};
    c1.timelineStart = RationalTime{0, kRate30};
    c1.duration = RationalTime{60, kRate30};
    c1.linkGroupId = LinkGroupId{"lg_1"};
    ASSERT_TRUE(FilterPresetCatalog::setOrUpdateClipFilter(c1, "teal_orange", 0.75f, true));
    c1.opacity.setKeyframes({
        Keyframe<float>{RationalTime{0, kRate30}, 0.4f, InterpolationMode::Bezier},
        Keyframe<float>{RationalTime{30, kRate30}, 1.0f, InterpolationMode::Bezier},
    });
    c1.transform.position.setKeyframes({
        Keyframe<Vec2>{RationalTime{0, kRate30}, Vec2{-0.15f, 0.0f}, InterpolationMode::Linear},
        Keyframe<Vec2>{RationalTime{60, kRate30}, Vec2{0.0f, 0.0f}, InterpolationMode::Linear},
    });

    Clip aClip1 = c1;
    aClip1.id = ClipId{"a_slot_1"};
    aClip1.effects.clear();
    aClip1.audioSettings.gainDb.setStaticValue(-3.5f);
    aClip1.audioSettings.pan.setStaticValue(0.25f);
    aClip1.audioSettings.fadeInDuration = RationalTime{12, kRate30};
    aClip1.audioSettings.fadeOutDuration = RationalTime{10, kRate30};

    // Slot 2: 2.0x pitch-preserved reversed clip!
    Clip c2;
    c2.id = ClipId{"v_slot_2"};
    c2.name = "Fast Rewind";
    c2.source = MediaClipSource{assetB.id};
    c2.timelineStart = RationalTime{60, kRate30};
    c2.duration = RationalTime{45, kRate30};
    c2.sourceIn = RationalTime{15, kRate30};
    c2.timeRemap.rate = 2.0;
    c2.timeRemap.reverse = true;
    c2.timeRemap.preservePitch = true;

    // Cross-clip transition between c1 and c2
    Transition tr;
    tr.id = TransitionId{"tr_zoom"};
    tr.fromClipId = c1.id;
    tr.toClipId = c2.id;
    tr.alignment = CutAlignment::Center;
    tr.duration = RationalTime{12, kRate30};
    const auto* zoomSpec = TransitionCatalog::findTransition("zoom_in");
    ASSERT_NE(zoomSpec, nullptr);
    TransitionCatalog::applyDefaultParameters(tr, *zoomSpec);

    v1.clips = {c1, c2};
    v1.transitions = {tr};
    a1.clips = {aClip1};

    // Overlay V2: Bangla UTF-8 animated title + Built-in Sticker
    Track v2;
    v2.id = TrackId{"v2"};
    v2.type = TrackType::Video;

    TextClipSource banglaTitle;
    banglaTitle.text = reinterpret_cast<const char*>(u8"স্বাগতম CutPro 🎬");
    banglaTitle.style.fontFamily = "Nirmala UI";
    banglaTitle.style.fontSize = 68.0f;
    banglaTitle.style.bold = true;
    banglaTitle.inAnimation =
        TextInOutAnimation{TextInOutAnimationType::PopZoom, RationalTime{15, kRate30}};
    banglaTitle.loopAnimation =
        TextLoopAnimation{TextLoopAnimationType::Pulse, RationalTime{30, kRate30}};

    Clip txtClip;
    txtClip.id = ClipId{"c_bangla_title"};
    txtClip.name = "Bangla Title";
    txtClip.source = banglaTitle;
    txtClip.timelineStart = RationalTime{5, kRate30};
    txtClip.duration = RationalTime{75, kRate30};

    StickerClipSource stkSrc;
    stkSrc.stickerId = "builtin:pulse_ring";
    stkSrc.playbackRate = 1.5;
    Clip stkClip;
    stkClip.id = ClipId{"c_sticker"};
    stkClip.name = "Pulse Sticker";
    stkClip.source = stkSrc;
    stkClip.timelineStart = RationalTime{10, kRate30};
    stkClip.duration = RationalTime{60, kRate30};

    v2.clips = {txtClip, stkClip};
    seq.tracks = {v1, v2, a1};
    srcProj.activeSequenceId = seq.id;
    srcProj.sequences.emplace(seq.id, seq);

    TemplateManifest reqManifest;
    reqManifest.templateName = "Bangla Action Opener";
    reqManifest.category = "Promo";
    reqManifest.description = "Preserves transitions, filters, keyframes, speed, and Bangla titles.";

    const auto exportedRes =
        exportProjectToTemplate(srcProj, reqManifest, {ClipId{"v_slot_1"}, ClipId{"v_slot_2"}});
    ASSERT_TRUE(exportedRes.hasValue()) << exportedRes.error().message;

    // Save to UTF-8 non-ASCII `.cptpl` filename on Windows
    const auto cptplPath =
        tempDir_ / std::filesystem::path(u8"টেমপ্লেট_action_opener.cptpl");
    const auto saveRes = saveTemplateToFile(exportedRes.value(), cptplPath);
    ASSERT_TRUE(saveRes.hasValue()) << saveRes.error().message;

    // Verify ZERO local user filesystem paths leaked into the raw `.cptpl` JSON file!
    const std::string rawJson = readRawFileText(cptplPath);
    EXPECT_NE(rawJson.find("cutpro-template"), std::string::npos);
    EXPECT_EQ(rawJson.find("Alice"), std::string::npos);
    EXPECT_EQ(rawJson.find("secret_clip"), std::string::npos);
    EXPECT_EQ(rawJson.find("PrivateVault"), std::string::npos);
    EXPECT_EQ(rawJson.find("unused_private"), std::string::npos);
    EXPECT_EQ(rawJson.find("proxy_secret"), std::string::npos);

    // Reload from disk and instantiate fresh editable Project
    const auto loadedRes = loadTemplateFromFile(cptplPath);
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    EXPECT_EQ(loadedRes.value(), exportedRes.value());

    const auto instRes = instantiateTemplate(loadedRes.value());
    ASSERT_TRUE(instRes.hasValue()) << instRes.error().message;
    const Project& inst = instRes.value();

    EXPECT_TRUE(inst.templateManifest.isTemplate);
    ASSERT_EQ(inst.templateManifest.placeholders.size(), 2u);
    EXPECT_FALSE(inst.templateManifest.placeholders[0].filled);
    EXPECT_FALSE(inst.templateManifest.placeholders[1].filled);
    ASSERT_EQ(inst.templateManifest.placeholders[0].linkedClipIds.size(), 1u);
    EXPECT_EQ(inst.templateManifest.placeholders[0].linkedClipIds[0], ClipId{"a_slot_1"});

    const Sequence& instSeq = inst.sequences.at(SequenceId{"seq_main"});
    const Track& instV1 = instSeq.tracks[0];
    const Track& instV2 = instSeq.tracks[1];
    const Track& instA1 = instSeq.tracks[2];

    // Transitions, filters, keyframes, speed/reverse, Bangla text, sticker & audio settings preserved!
    ASSERT_EQ(instV1.transitions.size(), 1u);
    EXPECT_EQ(instV1.transitions[0].shaderId, tr.shaderId);

    const auto evalFlt =
        FilterPresetCatalog::evaluateClipFilter(instV1.clips[0], RationalTime{0, kRate30});
    ASSERT_TRUE(evalFlt.has_value());
    EXPECT_EQ(evalFlt->presetId, "teal_orange");
    EXPECT_NEAR(evalFlt->intensity, 0.75f, 1e-4f);
    EXPECT_NEAR(instV1.clips[0].opacity.evaluate(RationalTime{0, kRate30}), 0.4f, 1e-4f);
    EXPECT_NEAR(instV1.clips[0].opacity.evaluate(RationalTime{30, kRate30}), 1.0f, 1e-4f);

    EXPECT_DOUBLE_EQ(instV1.clips[1].timeRemap.rate, 2.0);
    EXPECT_TRUE(instV1.clips[1].timeRemap.reverse);
    EXPECT_TRUE(instV1.clips[1].timeRemap.preservePitch);

    const auto& loadedTitle = std::get<TextClipSource>(instV2.clips[0].source);
    EXPECT_EQ(loadedTitle.text, banglaTitle.text);
    EXPECT_EQ(loadedTitle.inAnimation.type, TextInOutAnimationType::PopZoom);
    EXPECT_EQ(loadedTitle.loopAnimation.type, TextLoopAnimationType::Pulse);

    const auto& loadedSticker = std::get<StickerClipSource>(instV2.clips[1].source);
    EXPECT_EQ(loadedSticker.stickerId, "builtin:pulse_ring");
    EXPECT_DOUBLE_EQ(loadedSticker.playbackRate, 1.5);

    EXPECT_NEAR(instA1.clips[0].audioSettings.gainDb.evaluate(RationalTime{0, kRate30}), -3.5f, 1e-4f);
    EXPECT_NEAR(instA1.clips[0].audioSettings.pan.evaluate(RationalTime{0, kRate30}), 0.25f, 1e-4f);
    EXPECT_EQ(instA1.clips[0].audioSettings.fadeInDuration, RationalTime(12, kRate30));
}

TEST_F(TemplatesCoreTest, RejectsMalformedInvalidHeaderUnsupportedSchemaAndDanglingSlots) {
    EXPECT_EQ(deserializeTemplateFromJson("").error().code, ErrorCode::ParseError);
    EXPECT_EQ(deserializeTemplateFromJson("{bad json").error().code, ErrorCode::ParseError);

    EXPECT_EQ(deserializeTemplateFromJson(
                  R"({"format":"cutpro-project","schemaVersion":1,"project":{}})")
                  .error()
                  .code,
              ErrorCode::InvalidArgument);

    EXPECT_EQ(deserializeTemplateFromJson(
                  R"({"format":"cutpro-template","schemaVersion":99,"project":{}})")
                  .error()
                  .code,
              ErrorCode::UnsupportedSchemaVersion);

    EXPECT_EQ(deserializeTemplateFromJson(
                  R"({"format":"cutpro-template","schemaVersion":0,"project":{}})")
                  .error()
                  .code,
              ErrorCode::UnsupportedSchemaVersion);

    // Dangling `boundClipId` and non-media `TextClipSource` slot validation
    const auto starters = buildBuiltInStarterTemplates();
    ASSERT_FALSE(starters.empty());

    TemplatePackage broken = starters[0];
    broken.manifest.placeholders[0].boundClipId = ClipId{"missing_clip_xyz"};
    EXPECT_EQ(validateTemplateSlots(broken.templateProject, broken.manifest).error().code,
              ErrorCode::NotFound);

    TemplatePackage textSlotPkg = starters[0];
    textSlotPkg.manifest.placeholders[0].boundClipId = ClipId{"c_reel_title"}; // TextClipSource!
    EXPECT_EQ(
        validateTemplateSlots(textSlotPkg.templateProject, textSlotPkg.manifest).error().code,
        ErrorCode::InvalidArgument);
}

TEST_F(TemplatesCoreTest, ReplacePlaceholderMediaTrimToSlotFitSpeedLinkedAvAndUndoRedoEquality) {
    const auto starters = buildBuiltInStarterTemplates();
    ASSERT_GE(starters.size(), 2u);
    const TemplatePackage& ytPkg = starters[1]; // `youtube_intro_16x9` (2 linked A/V 3.0s slots)
    ASSERT_EQ(ytPkg.manifest.templateId, "youtube_intro_16x9");

    auto projRes = instantiateTemplate(ytPkg);
    ASSERT_TRUE(projRes.hasValue()) << projRes.error().message;
    Project proj = std::move(projRes.value());
    const Project initialUnfilledState = proj;

    MediaAsset longAsset;
    longAsset.id = AssetId{"asset_long_5s"};
    longAsset.name = "5s Camera Clip";
    longAsset.filePath = std::filesystem::path("D:/Media/long_5s.mp4");
    longAsset.kind = MediaKind::VideoAudio;
    longAsset.duration = RationalTime{150, kRate30}; // 5.0s > 3.0s slot
    longAsset.video = VideoStreamInfo{1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    longAsset.audio = AudioStreamInfo{48000, 2, "aac"};

    MediaAsset shortAsset = longAsset;
    shortAsset.id = AssetId{"asset_short_1s"};
    shortAsset.name = "1s Short Clip";
    shortAsset.filePath = std::filesystem::path("D:/Media/short_1s.mp4");
    shortAsset.duration = RationalTime{30, kRate30}; // 1.0s < 3.0s slot!

    MediaAsset sixSecAsset = longAsset;
    sixSecAsset.id = AssetId{"asset_six_6s"};
    sixSecAsset.name = "6s B-Roll";
    sixSecAsset.filePath = std::filesystem::path("D:/Media/six_6s.mp4");
    sixSecAsset.duration = RationalTime{180, kRate30}; // 6.0s -> 2.0x in 3.0s slot!

    CommandStack stack{64};

    // 1. `TrimToSlot` on `slot_intro_a` with 5.0s clip -> exact 3.0s preserved, linked A/V swapped, no warning
    auto cmd1 = std::make_unique<ReplacePlaceholderMediaCommand>(
        PlaceholderId{"slot_intro_a"}, longAsset, PlaceholderDurationPolicy::TrimToSlot);
    auto* raw1 = cmd1.get();
    ASSERT_TRUE(stack.execute(std::move(cmd1), proj).hasValue());
    EXPECT_FALSE(raw1->hasInsufficientDurationWarning());
    EXPECT_TRUE(proj.templateManifest.findSlot(PlaceholderId{"slot_intro_a"})->filled);
    EXPECT_FALSE(proj.templateManifest.findSlot(PlaceholderId{"slot_intro_b"})->filled);

    {
        const Sequence& seq = proj.sequences.at(SequenceId{"seq_main"});
        const Clip& vA = seq.tracks[0].clips[0];
        const Clip& aA = seq.tracks[3].clips[0];
        EXPECT_EQ(std::get<MediaClipSource>(vA.source).assetId, AssetId{"asset_long_5s"});
        EXPECT_EQ(std::get<MediaClipSource>(aA.source).assetId, AssetId{"asset_long_5s"});
        EXPECT_EQ(vA.duration, RationalTime(90, kRate30));
        EXPECT_EQ(aA.audioSettings.fadeInDuration, RationalTime(10, kRate30));
        EXPECT_TRUE(FilterPresetCatalog::evaluateClipFilter(vA, RationalTime{0, kRate30}).has_value());
        EXPECT_EQ(seq.tracks[0].transitions.size(), 1u);
    }

    // 2. `TrimToSlot` on `slot_intro_b` with 1.0s shorter clip -> preserves 3.0s slot & surfaces warning!
    auto cmd2 = std::make_unique<ReplacePlaceholderMediaCommand>(
        PlaceholderId{"slot_intro_b"}, shortAsset, PlaceholderDurationPolicy::TrimToSlot);
    auto* raw2 = cmd2.get();
    ASSERT_TRUE(stack.execute(std::move(cmd2), proj).hasValue());
    EXPECT_TRUE(raw2->hasInsufficientDurationWarning());
    EXPECT_FALSE(raw2->warningMessage().empty());
    EXPECT_EQ(proj.sequences.at(SequenceId{"seq_main"}).tracks[0].clips[1].duration,
              RationalTime(90, kRate30));

    // 3. `FitSpeedToSlot` on `slot_intro_b` with 6.0s clip -> adjusts rate to 2.0x to fit 3.0s slot!
    auto cmd3 = std::make_unique<ReplacePlaceholderMediaCommand>(
        PlaceholderId{"slot_intro_b"}, sixSecAsset, PlaceholderDurationPolicy::FitSpeedToSlot);
    auto* raw3 = cmd3.get();
    ASSERT_TRUE(stack.execute(std::move(cmd3), proj).hasValue());
    EXPECT_NEAR(raw3->appliedSpeedRate(), 2.0, 1e-4);
    EXPECT_NEAR(proj.sequences.at(SequenceId{"seq_main"}).tracks[0].clips[1].timeRemap.rate,
                2.0,
                1e-4);
    EXPECT_NEAR(proj.sequences.at(SequenceId{"seq_main"}).tracks[3].clips[1].timeRemap.rate,
                2.0,
                1e-4);
    EXPECT_EQ(proj.sequences.at(SequenceId{"seq_main"}).tracks[0].clips[1].duration,
              RationalTime(90, kRate30));

    const Project afterAllThreeSwaps = proj;

    // 4. Undo all 3 swaps -> restores exact structural equality with `initialUnfilledState`!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    ASSERT_TRUE(stack.undo(proj).hasValue());
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialUnfilledState);

    // 5. Redo all 3 swaps -> reproduces exact `afterAllThreeSwaps`!
    ASSERT_TRUE(stack.redo(proj).hasValue());
    ASSERT_TRUE(stack.redo(proj).hasValue());
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_EQ(proj, afterAllThreeSwaps);
}

TEST_F(TemplatesCoreTest, OnDiskBuiltInStarterTemplatesExistAndValidateCleanly) {
    const auto starters = buildBuiltInStarterTemplates();
    ASSERT_EQ(starters.size(), 3u);

    const std::filesystem::path repoAssets = locateRepoAssetsDir();
    ASSERT_FALSE(repoAssets.empty()) << "Could not locate repo assets/ directory";
    const std::filesystem::path templatesDir = repoAssets / "templates";
    std::filesystem::create_directories(templatesDir);

    for (const TemplatePackage& expectedPkg : starters) {
        const std::filesystem::path filePath =
            templatesDir / (expectedPkg.manifest.templateId + ".cptpl");
        if (!std::filesystem::exists(filePath)) {
            const auto seedRes = saveTemplateToFile(expectedPkg, filePath);
            ASSERT_TRUE(seedRes.hasValue()) << seedRes.error().message;
        }

        ASSERT_TRUE(std::filesystem::exists(filePath)) << filePath.string();
        const std::string raw = readRawFileText(filePath);
        EXPECT_NE(raw.find("cutpro-template"), std::string::npos);
        EXPECT_EQ(raw.find("Users"), std::string::npos);

        const auto loaded = loadTemplateFromFile(filePath);
        ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
        EXPECT_EQ(loaded->manifest.templateId, expectedPkg.manifest.templateId);
        EXPECT_GE(loaded->manifest.placeholders.size(), 2u);

        const auto inst = instantiateTemplate(loaded.value());
        ASSERT_TRUE(inst.hasValue()) << inst.error().message;
    }

    // Verify specific starter aspect ratios
    const auto reels = loadTemplateFromFile(templatesDir / "reels_opener_9x16.cptpl").value();
    EXPECT_EQ(reels.manifest.aspectLabel, "9:16");
    EXPECT_EQ(reels.templateProject.sequences.at(SequenceId{"seq_main"}).width, 1080u);
    EXPECT_EQ(reels.templateProject.sequences.at(SequenceId{"seq_main"}).height, 1920u);

    const auto yt = loadTemplateFromFile(templatesDir / "youtube_intro_16x9.cptpl").value();
    EXPECT_EQ(yt.manifest.aspectLabel, "16:9");
    EXPECT_EQ(yt.templateProject.sequences.at(SequenceId{"seq_main"}).width, 1920u);
    EXPECT_EQ(yt.templateProject.sequences.at(SequenceId{"seq_main"}).height, 1080u);

    const auto promo = loadTemplateFromFile(templatesDir / "promo_beat_cut_16x9.cptpl").value();
    EXPECT_EQ(promo.manifest.aspectLabel, "16:9");
    EXPECT_EQ(promo.manifest.placeholders.size(), 3u);
}

} // namespace
} // namespace cutpro::core
