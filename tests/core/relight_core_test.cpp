#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace cutpro::core {
namespace {

Project makeOneClipProject() {
    Project p;
    MediaAsset a;
    a.id = AssetId("asset_rl");
    a.kind = MediaKind::Video;
    a.filePath = "C:/videos/talk.mp4";
    a.duration = RationalTime{90, kRate30};
    a.video = VideoStreamInfo{1280, 720};
    p.assets.emplace(a.id, a);

    Sequence seq;
    seq.id = SequenceId("seq_rl");
    seq.width = 1280;
    seq.height = 720;
    Track v;
    v.id = TrackId("v1");
    v.type = TrackType::Video;
    Clip c;
    c.id = ClipId("c1");
    c.source = MediaClipSource{a.id};
    c.timelineStart = RationalTime{0, kRate30};
    c.duration = RationalTime{90, kRate30};
    v.clips.push_back(c);
    seq.tracks.push_back(v);
    p.sequences.emplace(seq.id, seq);
    p.activeSequenceId = seq.id;
    return p;
}

TEST(RelightCoreTest, DefaultsSanitizeAndKeyframeEvaluation) {
    VideoRelightSettings r;
    EXPECT_FALSE(r.enabled);
    EXPECT_TRUE(r.isIdentity());
    EXPECT_FALSE(r.active());

    r.enabled = true;
    r.strength.upsertKeyframe({RationalTime{0, kRate30}, 0.0f, InterpolationMode::Linear});
    r.strength.upsertKeyframe({RationalTime{30, kRate30}, 1.0f, InterpolationMode::Linear});
    r.position.upsertKeyframe({RationalTime{0, kRate30}, Vec2{0.1f, 0.2f}, InterpolationMode::Linear});
    r.position.upsertKeyframe({RationalTime{30, kRate30}, Vec2{0.9f, 0.8f}, InterpolationMode::Linear});
    r.size = 9.0f;
    r.ambient = -1.0f;
    r.subjectBoost = 2.0f;
    sanitizeVideoRelightSettings(r);

    EXPECT_TRUE(r.active());
    EXPECT_FLOAT_EQ(r.size, 2.0f);
    EXPECT_FLOAT_EQ(r.ambient, 0.0f);
    EXPECT_FLOAT_EQ(r.subjectBoost, 1.0f);
    EXPECT_NEAR(r.strength.evaluate(RationalTime{15, kRate30}), 0.5f, 1e-4f);
    const Vec2 midPos = r.position.evaluate(RationalTime{15, kRate30});
    EXPECT_NEAR(midPos.x, 0.5f, 1e-4f);
    EXPECT_NEAR(midPos.y, 0.5f, 1e-4f);
}

TEST(RelightCoreTest, UndoRedoAndJsonRoundTripWithLegacyLoad) {
    Project p = makeOneClipProject();
    CommandStack stack;

    VideoRelightSettings r;
    r.enabled = true;
    r.color = {0.75f, 0.85f, 1.0f, 1.0f};
    r.size = 0.6f;
    r.softness = 0.4f;
    r.ambient = 0.5f;
    r.subjectBoost = 0.8f;
    r.strength.upsertKeyframe({RationalTime{0, kRate30}, 0.2f, InterpolationMode::Linear});
    r.strength.upsertKeyframe({RationalTime{30, kRate30}, 0.9f, InterpolationMode::Linear});
    r.position.setStaticValue(Vec2{0.25f, 0.35f});

    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSmartVideoCommand>(SequenceId("seq_rl"), ClipId("c1"), r, "rk", "Relight"),
        p).hasValue());
    EXPECT_EQ(p.sequences.at(SequenceId("seq_rl")).tracks[0].clips[0].relight, r);

    ASSERT_TRUE(stack.undo(p).hasValue());
    EXPECT_TRUE(p.sequences.at(SequenceId("seq_rl")).tracks[0].clips[0].relight.isIdentity());
    ASSERT_TRUE(stack.redo(p).hasValue());
    EXPECT_EQ(p.sequences.at(SequenceId("seq_rl")).tracks[0].clips[0].relight, r);

    const auto json = serializeProjectToJson(p);
    ASSERT_TRUE(json.hasValue()) << json.error().message;
    const auto parsed = nlohmann::json::parse(json.value());
    EXPECT_EQ(parsed.at("schemaVersion").get<int>(), 1);

    const auto loaded = deserializeProjectFromJson(json.value());
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded->sequences.at(SequenceId("seq_rl")).tracks[0].clips[0].relight, r);

    // Old schemaVersion 1 projects without `relight` load unchanged
    nlohmann::json legacy = parsed;
    legacy["sequences"][0]["tracks"][0]["clips"][0].erase("relight");
    const auto loadedLegacy = deserializeProjectFromJson(legacy.dump());
    ASSERT_TRUE(loadedLegacy.hasValue()) << loadedLegacy.error().message;
    EXPECT_TRUE(loadedLegacy->sequences.at(SequenceId("seq_rl")).tracks[0].clips[0].relight.isIdentity());
}

} // namespace
} // namespace cutpro::core
