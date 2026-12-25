#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/clip_edit_ops.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <string>

namespace cutpro::core {
namespace {

Project makeOneClipProject() {
    Project p;
    MediaAsset a;
    a.id = AssetId("asset_1");
    a.kind = MediaKind::Video;
    a.filePath = "C:/videos/person.mp4";
    a.duration = RationalTime{120, kRate30};
    a.video = VideoStreamInfo{1280, 720};
    p.assets.emplace(a.id, a);

    Sequence seq;
    seq.id = SequenceId("seq_1");
    seq.width = 1280;
    seq.height = 720;
    Track v;
    v.id = TrackId("v1");
    v.type = TrackType::Video;

    Clip c1;
    c1.id = ClipId("c1");
    c1.name = "Person A";
    c1.source = MediaClipSource{a.id};
    c1.timelineStart = RationalTime{0, kRate30};
    c1.duration = RationalTime{60, kRate30};
    v.clips.push_back(c1);

    Clip c2 = c1;
    c2.id = ClipId("c2");
    c2.name = "Person B";
    c2.timelineStart = RationalTime{60, kRate30};
    v.clips.push_back(c2);

    seq.tracks.push_back(v);
    p.sequences.emplace(seq.id, seq);
    p.activeSequenceId = seq.id;
    return p;
}

TEST(VideoBeautyCoreTest, DefaultsAndMakeupPresets) {
    const VideoBeautySettings defaults{};
    EXPECT_TRUE(defaults.enabled);
    EXPECT_TRUE(defaults.isIdentity());
    EXPECT_FALSE(defaults.active());
    EXPECT_FALSE(defaults.hasTracks());
    EXPECT_EQ(defaults.targetFaceId, -1);

    const auto& presets = builtInMakeupPresets();
    ASSERT_GE(presets.size(), 4U);
    EXPECT_NE(findMakeupPreset("none"), nullptr);
    const MakeupPresetSpec* everyday = findMakeupPreset("everyday");
    ASSERT_NE(everyday, nullptr);
    EXPECT_FALSE(everyday->settings.isIdentity());
    // Default natural look should stay subtle (below 0.5 strength)
    EXPECT_LE(everyday->settings.lipstickStrength, 0.5f);
    EXPECT_LE(everyday->settings.blushStrength, 0.5f);
    EXPECT_LE(everyday->settings.eyeShadowStrength, 0.5f);
    EXPECT_LE(everyday->settings.eyebrowStrength, 0.5f);
}

TEST(VideoBeautyCoreTest, EvaluateVideoFacesInterpolatesTargetsAndIsolatesCuts) {
    VideoBeautySettings b;
    b.face.smooth = 0.5f;

    TrackedFaceTrack t0;
    t0.id = 0;
    t0.label = "Face 1";
    t0.samples.push_back({RationalTime{0, kRate30}, {0.20f, 0.20f, 0.20f, 0.25f}, {0.26f, 0.29f}, {0.34f, 0.29f}, {0.30f, 0.39f}, 1.0f, false});
    t0.samples.push_back({RationalTime{10, kRate30}, {0.40f, 0.20f, 0.20f, 0.25f}, {0.46f, 0.29f}, {0.54f, 0.29f}, {0.50f, 0.39f}, 0.5f, false});
    // Scene cut right after frame 10 -> must NOT blend across the cut
    t0.samples.push_back({RationalTime{12, kRate30}, {0.70f, 0.25f, 0.18f, 0.22f}, {0.75f, 0.32f}, {0.83f, 0.32f}, {0.79f, 0.41f}, 0.9f, true});
    b.tracks.push_back(t0);

    TrackedFaceTrack t1;
    t1.id = 1;
    t1.label = "Face 2";
    t1.samples.push_back({RationalTime{0, kRate30}, {0.65f, 0.20f, 0.20f, 0.25f}, {0.71f, 0.29f}, {0.79f, 0.29f}, {0.75f, 0.39f}, 1.0f, false});
    t1.samples.push_back({RationalTime{10, kRate30}, {0.65f, 0.20f, 0.20f, 0.25f}, {0.71f, 0.29f}, {0.79f, 0.29f}, {0.75f, 0.39f}, 1.0f, false});
    b.tracks.push_back(t1);

    const auto mid = evaluateVideoFaces(b, RationalTime{5, kRate30});
    ASSERT_EQ(mid.size(), 2U);
    auto findById = [](const std::vector<EvaluatedVideoFace>& list, int id) -> const EvaluatedVideoFace* {
        for (const auto& f : list) {
            if (f.id == id) return &f;
        }
        return nullptr;
    };
    const EvaluatedVideoFace* f0 = findById(mid, 0);
    ASSERT_NE(f0, nullptr);
    EXPECT_NEAR(f0->box.x, 0.30f, 1e-4f);
    EXPECT_NEAR(f0->confidence, 0.75f, 1e-4f);

    b.targetFaceId = 1;
    const auto onlyOne = evaluateVideoFaces(b, RationalTime{5, kRate30});
    ASSERT_EQ(onlyOne.size(), 1U);
    EXPECT_EQ(onlyOne[0].id, 1);

    b.targetFaceId = -1;
    const auto atCut = evaluateVideoFaces(b, RationalTime{11, kRate30});
    const EvaluatedVideoFace* f0Cut = findById(atCut, 0);
    ASSERT_NE(f0Cut, nullptr);
    // Across cut boundary (sample 10 -> sample 12 with cut=true), holds sample 10 instead of teleporting
    EXPECT_NEAR(f0Cut->box.x, 0.40f, 1e-4f);
}

TEST(VideoBeautyCoreTest, UndoRedoAndCopyPastePreserveTargetTracks) {
    Project p = makeOneClipProject();
    CommandStack stack;

    TrackedFaceTrack tSrc;
    tSrc.id = 0;
    tSrc.label = "Face 1";
    tSrc.samples.push_back({RationalTime{0, kRate30}, {0.3f, 0.2f, 0.2f, 0.3f}, {0.36f, 0.31f}, {0.44f, 0.31f}, {0.40f, 0.42f}, 1.0f, false});

    TrackedFaceTrack tDst;
    tDst.id = 0;
    tDst.label = "Face 1";
    tDst.samples.push_back({RationalTime{0, kRate30}, {0.5f, 0.2f, 0.2f, 0.3f}, {0.56f, 0.31f}, {0.64f, 0.31f}, {0.60f, 0.42f}, 1.0f, false});

    VideoBeautySettings b1;
    b1.face.smooth = 0.65f;
    b1.darkCircles = 0.40f;
    b1.noseSize = -0.25f;
    b1.makeup = findMakeupPreset("warm_glow")->settings;
    b1.body.waist = 0.30f;
    b1.tracks = {tSrc};
    b1.sourceFileSizeSnapshot = 12345;

    VideoBeautySettings b2;
    b2.tracks = {tDst};
    b2.bodyAvailable = false;
    b2.bodyUnavailableReason = "Only head and shoulders visible.";

    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSmartVideoCommand>(SequenceId("seq_1"), ClipId("c1"), b1, "k1", "Beauty"),
        p).hasValue());
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSmartVideoCommand>(SequenceId("seq_1"), ClipId("c2"), b2, "k2", "Tracks"),
        p).hasValue());

    const auto attrs = copyClipAttributes(p, SequenceId("seq_1"), ClipId("c1"));
    ASSERT_TRUE(attrs.hasValue()) << attrs.error().message;
    EXPECT_NE(attrs->available & bit(ClipAttribute::Beauty), 0U);
    EXPECT_NE(attrs->changed & bit(ClipAttribute::Beauty), 0U);

    const auto pasted = pasteClipAttributes(
        p, SequenceId("seq_1"), {ClipId("c2")}, attrs.value(), bit(ClipAttribute::Beauty));
    ASSERT_TRUE(pasted.hasValue()) << pasted.error().message;
    EXPECT_EQ(pasted.value(), 1U);

    const auto& dstClip = p.sequences.at(SequenceId("seq_1")).tracks[0].clips[1];
    EXPECT_NEAR(dstClip.beauty.face.smooth, 0.65f, 1e-4f);
    EXPECT_NEAR(dstClip.beauty.darkCircles, 0.40f, 1e-4f);
    EXPECT_NEAR(dstClip.beauty.noseSize, -0.25f, 1e-4f);
    EXPECT_EQ(dstClip.beauty.makeup, b1.makeup);
    // Target clip keeps its OWN face tracks and body availability!
    ASSERT_EQ(dstClip.beauty.tracks.size(), 1U);
    EXPECT_NEAR(dstClip.beauty.tracks[0].samples[0].box.x, 0.5f, 1e-4f);
    EXPECT_FALSE(dstClip.beauty.bodyAvailable);
    EXPECT_EQ(dstClip.beauty.bodyUnavailableReason, "Only head and shoulders visible.");

    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSmartVideoCommand>(
            SequenceId("seq_1"), ClipId("c2"), VideoBeautySettings{}, "k3", "Reset Beauty"),
        p).hasValue());
    EXPECT_TRUE(p.sequences.at(SequenceId("seq_1")).tracks[0].clips[1].beauty.isIdentity());
    ASSERT_TRUE(stack.undo(p).hasValue());
    EXPECT_NEAR(p.sequences.at(SequenceId("seq_1")).tracks[0].clips[1].beauty.face.smooth, 0.65f, 1e-4f);
    ASSERT_TRUE(stack.redo(p).hasValue());
    EXPECT_TRUE(p.sequences.at(SequenceId("seq_1")).tracks[0].clips[1].beauty.isIdentity());
}

TEST(VideoBeautyCoreTest, ProjectJsonRoundTripLegacyLoadAndTemplateStripping) {
    Project p = makeOneClipProject();
    VideoBeautySettings b;
    b.enabled = false;
    b.face.smooth = 0.55f;
    b.face.whitenTeeth = 0.30f;
    b.darkCircles = 0.25f;
    b.noseSize = -0.15f;
    b.makeup = findMakeupPreset("fresh_rose")->settings;
    b.body.legs = 0.20f;
    b.targetFaceId = 0;
    b.bodyAvailable = false;
    b.bodyUnavailableReason = "Framing is too close.";
    b.sourceFileSizeSnapshot = 987654321;
    b.sourceLastWriteTicksSnapshot = 555666777;
    TrackedFaceTrack tr;
    tr.id = 0;
    tr.label = "Face 1";
    tr.samples.push_back({RationalTime{3, kRate30}, {0.3f, 0.2f, 0.2f, 0.3f}, {0.36f, 0.31f}, {0.44f, 0.31f}, {0.40f, 0.42f}, 0.9f, false});
    b.tracks.push_back(tr);
    p.sequences.at(SequenceId("seq_1")).tracks[0].clips[0].beauty = b;

    const auto json = serializeProjectToJson(p);
    ASSERT_TRUE(json.hasValue()) << json.error().message;
    const auto parsed = nlohmann::json::parse(json.value());
    EXPECT_EQ(parsed.at("schemaVersion").get<int>(), 1);

    const auto loaded = deserializeProjectFromJson(json.value());
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded->sequences.at(SequenceId("seq_1")).tracks[0].clips[0].beauty, b);

    // Legacy project JSON without `beauty` loads cleanly with identity defaults
    nlohmann::json legacy = parsed;
    legacy["sequences"][0]["tracks"][0]["clips"][0].erase("beauty");
    const auto loadedLegacy = deserializeProjectFromJson(legacy.dump());
    ASSERT_TRUE(loadedLegacy.hasValue()) << loadedLegacy.error().message;
    EXPECT_TRUE(loadedLegacy->sequences.at(SequenceId("seq_1")).tracks[0].clips[0].beauty.isIdentity());

    // `.cptpl` template export strips per-file face tracks, availability probe, and file signatures
    TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateName = "Beauty Template";
    const auto tplRes = exportProjectToTemplate(p, manifest, {ClipId{"c1"}});
    ASSERT_TRUE(tplRes.hasValue()) << tplRes.error().message;
    const auto tplJson = serializeTemplateToJson(tplRes.value());
    ASSERT_TRUE(tplJson.hasValue()) << tplJson.error().message;
    EXPECT_EQ(tplJson->find("987654321"), std::string::npos);
    EXPECT_EQ(tplJson->find("555666777"), std::string::npos);
    EXPECT_EQ(tplJson->find("Framing is too close."), std::string::npos);
    const auto tplClip = tplRes->templateProject.sequences.at(SequenceId("seq_1")).tracks[0].clips[0].beauty;
    EXPECT_NEAR(tplClip.face.smooth, 0.55f, 1e-4f);
    EXPECT_FALSE(tplClip.hasTracks());
    EXPECT_EQ(tplClip.sourceFileSizeSnapshot, 0U);
    EXPECT_EQ(tplClip.sourceLastWriteTicksSnapshot, 0);
}

} // namespace
} // namespace cutpro::core
