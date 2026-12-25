#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/span_fingerprint.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <memory>
#include <string>

namespace cutpro::core {
namespace {

Project makeSampleProjectWithObjectRemoval() {
    Project proj;
    proj.name = "Object Removal Project";
    proj.activeSequenceId = SequenceId{"seq_1"};

    MediaAsset asset;
    asset.id = AssetId{"asset_1"};
    asset.name = "street_shot.mp4";
    asset.filePath = std::filesystem::path("C:/Users/TestUser/Videos/street_shot.mp4");
    asset.kind = MediaKind::Video;
    asset.duration = RationalTime{300, kRate30};
    VideoStreamInfo vs;
    vs.width = 1920;
    vs.height = 1080;
    vs.nominalFps = kRate30;
    asset.video = vs;
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = *proj.activeSequenceId;
    seq.name = "Main";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate30;

    Track vTrack;
    vTrack.id = TrackId{"v1"};
    vTrack.name = "V1";
    vTrack.type = TrackType::Video;

    Clip clip;
    clip.id = ClipId{"clip_1"};
    clip.name = "Street";
    clip.source = MediaClipSource{asset.id};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.sourceIn = RationalTime{0, kRate30};
    clip.duration = RationalTime{90, kRate30};

    ObjectMarkKeyframe mk0;
    mk0.sourcePts = RationalTime{0, kRate30};
    mk0.box = RectF{0.20f, 0.30f, 0.12f, 0.16f};
    mk0.strokes.push_back(ImageStroke{{{0.22f, 0.32f}, {0.28f, 0.38f}}, 0.03f});

    ObjectMarkKeyframe mk30;
    mk30.sourcePts = RationalTime{30, kRate30};
    mk30.box = RectF{0.50f, 0.34f, 0.12f, 0.16f};

    clip.objectRemoval.enabled = true;
    clip.objectRemoval.useLamaModel = true;
    clip.objectRemoval.edgeBlend = 0.42f;
    clip.objectRemoval.sourceFileSizeSnapshot = 987654ULL;
    clip.objectRemoval.sourceLastWriteTicksSnapshot = 123456789LL;
    clip.objectRemoval.marks = {mk0, mk30};

    for (int f = 0; f <= 60; ++f) {
        ObjectTrackSample ts;
        ts.sourcePts = RationalTime{f, kRate30};
        ts.center = Vec2{0.26f + 0.008f * static_cast<float>(f), 0.38f};
        ts.scale = 1.0f;
        ts.rotationDegrees = 0.0f;
        ts.confidence = 0.95f;
        ts.cut = (f == 45);
        clip.objectRemoval.track.push_back(ts);
    }

    vTrack.clips.push_back(std::move(clip));
    seq.tracks.push_back(std::move(vTrack));
    proj.sequences.emplace(seq.id, std::move(seq));
    return proj;
}

TEST(ObjectRemovalCoreTest, EvaluatesSingleAndMultiKeyframeMarksAcrossTrackAndSceneCuts) {
    const Project proj = makeSampleProjectWithObjectRemoval();
    const Clip& clip = proj.sequences.at(*proj.activeSequenceId).tracks[0].clips[0];
    const ObjectRemovalSettings& rem = clip.objectRemoval;

    // Exact hit on frame 0 keyframe
    const EvaluatedObjectMark at0 = evaluateObjectMark(rem, RationalTime{0, kRate30});
    ASSERT_TRUE(at0.valid);
    EXPECT_TRUE(at0.atKeyframe);
    EXPECT_EQ(at0.keyframeIndex, 0U);
    ASSERT_TRUE(at0.box.has_value());
    EXPECT_NEAR(at0.box->x, 0.20f, 1e-4f);
    EXPECT_EQ(at0.strokes.size(), 1U);

    // Exact hit on frame 30 user correction keyframe
    const EvaluatedObjectMark at30 = evaluateObjectMark(rem, RationalTime{30, kRate30});
    ASSERT_TRUE(at30.valid);
    EXPECT_TRUE(at30.atKeyframe);
    EXPECT_EQ(at30.keyframeIndex, 1U);
    ASSERT_TRUE(at30.box.has_value());
    EXPECT_NEAR(at30.box->x, 0.50f, 1e-4f);

    // Midpoint frame 15 smoothly blends forward-tracked mk0 and backward-tracked mk30
    const EvaluatedObjectMark at15 = evaluateObjectMark(rem, RationalTime{15, kRate30});
    ASSERT_TRUE(at15.valid);
    EXPECT_FALSE(at15.atKeyframe);
    EXPECT_GT(at15.center.x, at0.center.x + 0.08f);
    EXPECT_LT(at15.center.x, at30.center.x - 0.08f);

    // Past scene cut at frame 45: marks in scene [0..44] do not leak across camera cut!
    const EvaluatedObjectMark at50 = evaluateObjectMark(rem, RationalTime{50, kRate30});
    EXPECT_FALSE(at50.valid);
}

TEST(ObjectRemovalCoreTest, CommandStackUndoRedoAndMergeKeyCoalescing) {
    Project proj = makeSampleProjectWithObjectRemoval();
    const SequenceId seqId = *proj.activeSequenceId;
    const ClipId clipId{"clip_1"};
    CommandStack stack;

    ObjectRemovalSettings toggledOff = proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval;
    toggledOff.enabled = false;
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSmartVideoCommand>(
            seqId, clipId, toggledOff, std::string{}, "Turn Off Object Removal"),
        proj));
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval.enabled);

    ASSERT_TRUE(stack.undo(proj));
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval.enabled);

    ASSERT_TRUE(stack.redo(proj));
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval.enabled);

    // Coalesced slider drag on `edgeBlend` collapses into one undo step
    for (float blend : {0.15f, 0.55f, 0.80f}) {
        ObjectRemovalSettings s = proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval;
        s.edgeBlend = blend;
        ASSERT_TRUE(stack.execute(
            std::make_unique<SetClipSmartVideoCommand>(
                seqId, clipId, std::move(s), "objrem.blend.1", "Object Edge Blend"),
            proj));
    }
    EXPECT_NEAR(proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval.edgeBlend, 0.80f, 1e-5f);
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_NEAR(proj.sequences.at(seqId).tracks[0].clips[0].objectRemoval.edgeBlend, 0.42f, 1e-5f);
}

TEST(ObjectRemovalCoreTest, ProjectSchemaVersionOneRoundTripAndBackwardCompatibility) {
    const Project orig = makeSampleProjectWithObjectRemoval();
    const auto jsonRes = serializeProjectToJson(orig, 2);
    ASSERT_TRUE(jsonRes.hasValue());

    const auto parsedDoc = nlohmann::json::parse(jsonRes.value());
    EXPECT_EQ(parsedDoc.at("schemaVersion").get<int>(), 1);
    // Project JSON must never store local cache paths inside objectRemoval
    EXPECT_EQ(jsonRes.value().find(".cpor"), std::string::npos);

    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue());
    const Clip& origClip =
        orig.sequences.at(*orig.activeSequenceId).tracks[0].clips[0];
    const Clip& loadedClip =
        loadedRes.value().sequences.at(*orig.activeSequenceId).tracks[0].clips[0];
    EXPECT_EQ(loadedClip.objectRemoval.enabled, origClip.objectRemoval.enabled);
    EXPECT_EQ(loadedClip.objectRemoval.useLamaModel, origClip.objectRemoval.useLamaModel);
    EXPECT_FLOAT_EQ(loadedClip.objectRemoval.edgeBlend, origClip.objectRemoval.edgeBlend);
    EXPECT_EQ(loadedClip.objectRemoval.sourceFileSizeSnapshot, origClip.objectRemoval.sourceFileSizeSnapshot);
    EXPECT_EQ(loadedClip.objectRemoval.sourceLastWriteTicksSnapshot, origClip.objectRemoval.sourceLastWriteTicksSnapshot);
    EXPECT_EQ(loadedClip.objectRemoval.marks.size(), origClip.objectRemoval.marks.size());
    EXPECT_EQ(loadedClip.objectRemoval.track.size(), origClip.objectRemoval.track.size());
    if (loadedClip.objectRemoval.marks.size() == origClip.objectRemoval.marks.size()) {
        for (std::size_t i = 0; i < loadedClip.objectRemoval.marks.size(); ++i) {
            EXPECT_EQ(loadedClip.objectRemoval.marks[i].sourcePts, origClip.objectRemoval.marks[i].sourcePts);
            EXPECT_EQ(loadedClip.objectRemoval.marks[i].box, origClip.objectRemoval.marks[i].box);
            EXPECT_EQ(loadedClip.objectRemoval.marks[i].strokes, origClip.objectRemoval.marks[i].strokes);
        }
    }
    if (loadedClip.objectRemoval.track.size() == origClip.objectRemoval.track.size()) {
        for (std::size_t i = 0; i < loadedClip.objectRemoval.track.size(); ++i) {
            EXPECT_EQ(loadedClip.objectRemoval.track[i].sourcePts, origClip.objectRemoval.track[i].sourcePts);
            EXPECT_FLOAT_EQ(loadedClip.objectRemoval.track[i].center.x, origClip.objectRemoval.track[i].center.x);
            EXPECT_FLOAT_EQ(loadedClip.objectRemoval.track[i].center.y, origClip.objectRemoval.track[i].center.y);
            EXPECT_FLOAT_EQ(loadedClip.objectRemoval.track[i].scale, origClip.objectRemoval.track[i].scale);
            EXPECT_FLOAT_EQ(loadedClip.objectRemoval.track[i].rotationDegrees, origClip.objectRemoval.track[i].rotationDegrees);
            EXPECT_FLOAT_EQ(loadedClip.objectRemoval.track[i].confidence, origClip.objectRemoval.track[i].confidence);
            EXPECT_EQ(loadedClip.objectRemoval.track[i].cut, origClip.objectRemoval.track[i].cut);
        }
    }

    // Backward compatibility: an old schemaVersion 1 project without `objectRemoval` loads cleanly
    nlohmann::json legacyDoc = parsedDoc;
    legacyDoc["sequences"][0]["tracks"][0]["clips"][0].erase("objectRemoval");
    const auto legacyLoaded = deserializeProjectFromJson(legacyDoc.dump());
    ASSERT_TRUE(legacyLoaded.hasValue());
    const Clip& legacyClip =
        legacyLoaded.value().sequences.at(*orig.activeSequenceId).tracks[0].clips[0];
    EXPECT_FALSE(legacyClip.objectRemoval.enabled);
    EXPECT_TRUE(legacyClip.objectRemoval.marks.empty());
    EXPECT_TRUE(legacyClip.objectRemoval.track.empty());
}

TEST(ObjectRemovalCoreTest, TemplateExportStripsLocalFileDataAndMarks) {
    Project proj = makeSampleProjectWithObjectRemoval();
    TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateName = "Clean Template";

    const auto pkgRes = exportProjectToTemplate(proj, manifest, {ClipId{"clip_1"}});
    ASSERT_TRUE(pkgRes.hasValue()) << pkgRes.error().message;
    const auto tplRes = serializeTemplateToJson(pkgRes.value());
    ASSERT_TRUE(tplRes.hasValue()) << tplRes.error().message;

    // Local file paths and per-file object marks/tracks/signatures must be stripped!
    EXPECT_EQ(tplRes.value().find("TestUser"), std::string::npos);
    EXPECT_EQ(tplRes.value().find("street_shot"), std::string::npos);
    EXPECT_EQ(tplRes.value().find("987654"), std::string::npos);

    const auto hydrated = instantiateTemplate(pkgRes.value());
    ASSERT_TRUE(hydrated.hasValue()) << hydrated.error().message;
    const Clip& tplClip =
        hydrated.value().sequences.at(*proj.activeSequenceId).tracks[0].clips[0];
    EXPECT_FALSE(tplClip.objectRemoval.enabled);
    EXPECT_TRUE(tplClip.objectRemoval.marks.empty());
    EXPECT_TRUE(tplClip.objectRemoval.track.empty());
    EXPECT_EQ(tplClip.objectRemoval.sourceFileSizeSnapshot, 0U);
    EXPECT_EQ(tplClip.objectRemoval.sourceLastWriteTicksSnapshot, 0);
}

TEST(ObjectRemovalCoreTest, SpanFingerprintChangesWhenObjectRemovalChanges) {
    Project p1 = makeSampleProjectWithObjectRemoval();
    Project p2 = p1;
    p2.sequences.at(*p2.activeSequenceId).tracks[0].clips[0].objectRemoval.enabled = false;

    const auto snap1 = SequenceSnapshot::create(p1, *p1.activeSequenceId, 1);
    const auto snap2 = SequenceSnapshot::create(p2, *p2.activeSequenceId, 2);
    ASSERT_TRUE(snap1.hasValue());
    ASSERT_TRUE(snap2.hasValue());

    const FrameSpan span{0, 30};
    const std::string fp1 = spanFingerprint(*snap1.value(), span, false);
    const std::string fp2 = spanFingerprint(*snap2.value(), span, false);
    EXPECT_FALSE(fp1.empty());
    EXPECT_NE(fp1, fp2);
}

} // namespace
} // namespace cutpro::core
