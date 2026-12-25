#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/source_edit.h>
#include <cutpro/core/timeline/span_fingerprint.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace cutpro::core {
namespace {

RationalTime f(std::int64_t frames) { return RationalTime{frames, kRate30}; }

Track track(const char* id, TrackType type) {
    Track t;
    t.id = TrackId{id};
    t.name = id;
    t.type = type;
    return t;
}

Clip clip(const char* id, std::int64_t start, std::int64_t length, const char* link = nullptr) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{"a"}};
    c.timelineStart = f(start);
    c.duration = f(length);
    c.sourceIn = f(0);
    if (link != nullptr) c.linkGroupId = LinkGroupId{link};
    return c;
}

// V1 and A1 hold one linked clip of 100 frames, V2 one clip that starts at 40
class SourceEditTest : public ::testing::Test {
protected:
    void SetUp() override {
        MediaAsset a;
        a.id = AssetId{"a"};
        a.name = "a.mp4";
        a.duration = f(300);
        a.video = VideoStreamInfo{};
        a.video->width = 3840;
        a.video->height = 2160;
        a.audio = AudioStreamInfo{};
        p.assets.emplace(a.id, a);
        Sequence s;
        s.id = seq;
        s.frameRate = kRate30;
        s.tracks = {track("V1", TrackType::Video), track("V2", TrackType::Video), track("A1", TrackType::Audio)};
        s.tracks[0].clips = {clip("v", 0, 100, "l")};
        s.tracks[1].clips = {clip("over", 40, 20)};
        s.tracks[2].clips = {clip("s", 0, 100, "l")};
        p.activeSequenceId = seq;
        p.sequences.emplace(seq, s);
    }
    std::vector<SourcePlacement> both(std::int64_t start, std::int64_t length) const {
        return {{TrackId{"V1"}, clip("nv", start, length, "n")}, {TrackId{"A1"}, clip("na", start, length, "n")}};
    }
    // "v@0+30 nv@30+10 ..."
    std::string lane(std::size_t i) {
        std::string out;
        for (const Clip& c : tracks()[i].clips) {
            out += (out.empty() ? "" : " ") + c.id.value() + "@" + std::to_string(c.timelineStart.rescaledTo(kRate30).value()) + "+" +
                   std::to_string(c.duration.rescaledTo(kRate30).value());
        }
        return out;
    }
    std::vector<Track>& tracks() { return p.sequences.at(seq).tracks; }

    Project p;
    SequenceId seq{"seq"};
};

TEST_F(SourceEditTest, InsertCutsAndMovesEveryTrackOnce) {
    ASSERT_TRUE(placeSource(p, seq, SourceEditMode::Insert, both(30, 10)));
    EXPECT_EQ(lane(0), "v@0+30 nv@30+10 v_split_1@40+70");
    EXPECT_EQ(lane(2), "s@0+30 na@30+10 s_split_1@40+70");
    EXPECT_EQ(lane(1), "over@50+20"); // Keeps its place over the picture
    EXPECT_EQ(tracks()[0].clips[2].sourceIn, f(30));
    // The halves are linked with each other and not with the first ones
    EXPECT_EQ(tracks()[0].clips[2].linkGroupId, tracks()[2].clips[2].linkGroupId);
    EXPECT_TRUE(tracks()[0].clips[2].linkGroupId.has_value());
    EXPECT_NE(tracks()[0].clips[2].linkGroupId, tracks()[0].clips[0].linkGroupId);
    EXPECT_EQ(tracks()[0].clips[0].linkGroupId, LinkGroupId{"l"});
}

TEST_F(SourceEditTest, InsertLeavesLockedAndUnsyncedTracks) {
    tracks()[1].locked = true;
    tracks()[2].syncLock = false;
    ASSERT_TRUE(placeSource(p, seq, SourceEditMode::Insert, {{TrackId{"V1"}, clip("nv", 30, 10)}}));
    EXPECT_EQ(lane(0), "v@0+30 nv@30+10 v_split_1@40+70");
    EXPECT_EQ(lane(1), "over@40+20");
    EXPECT_EQ(lane(2), "s@0+100");
    // The sound was not cut, so the second half has no partner
    EXPECT_FALSE(tracks()[0].clips[2].linkGroupId.has_value());
    EXPECT_EQ(tracks()[0].clips[0].linkGroupId, tracks()[2].clips[0].linkGroupId);
}

TEST_F(SourceEditTest, InsertMovesATargetTrackWithoutSyncLock) {
    tracks()[0].syncLock = false;
    tracks()[2].syncLock = false;
    ASSERT_TRUE(placeSource(p, seq, SourceEditMode::Insert, both(0, 10)));
    EXPECT_EQ(lane(0), "nv@0+10 v@10+100");
    EXPECT_EQ(lane(2), "na@0+10 s@10+100");
}

TEST_F(SourceEditTest, OverwriteTakesThePlaceAndMovesNothing) {
    ASSERT_TRUE(placeSource(p, seq, SourceEditMode::Overwrite, both(30, 10)));
    ASSERT_EQ(tracks()[0].clips.size(), 3U);
    EXPECT_EQ(tracks()[0].clips[2].timelineStart, f(40));
    EXPECT_EQ(tracks()[0].clips[2].duration, f(60));
    EXPECT_EQ(tracks()[0].clips[2].sourceIn, f(40));
    EXPECT_EQ(lane(1), "over@40+20");
    EXPECT_EQ(tracks()[0].clips[2].linkGroupId, tracks()[2].clips[2].linkGroupId);
    EXPECT_NE(tracks()[0].clips[2].linkGroupId, tracks()[0].clips[0].linkGroupId);
}

TEST_F(SourceEditTest, WhatDoesNotFitChangesNothing) {
    const Project before = p;
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Insert, {}));
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Insert, {{TrackId{"none"}, clip("n", 0, 5)}}));
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Insert, {{TrackId{"V1"}, clip("v", 0, 5)}}));
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Insert, {{TrackId{"V1"}, clip("n", 0, 0)}}));
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Insert,
                             {{TrackId{"V1"}, clip("n", 0, 5)}, {TrackId{"A1"}, clip("m", 0, 6)}}));
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Insert,
                             {{TrackId{"V1"}, clip("n", 0, 5)}, {TrackId{"V1"}, clip("m", 0, 5)}}));
    tracks()[2].locked = true;
    EXPECT_FALSE(placeSource(p, seq, SourceEditMode::Overwrite, both(0, 5)));
    tracks()[2].locked = false;
    EXPECT_EQ(p, before);
}

TEST_F(SourceEditTest, OneStepBackAndForth) {
    const Project before = p;
    for (const SourceEditMode mode : {SourceEditMode::Insert, SourceEditMode::Overwrite}) {
        CommandStack stack;
        ASSERT_TRUE(stack.execute(std::make_unique<PlaceSourceCommand>(seq, mode, both(30, 10)), p));
        const Project after = p;
        EXPECT_NE(p, before);
        ASSERT_TRUE(stack.undo(p));
        EXPECT_EQ(p, before);
        ASSERT_TRUE(stack.redo(p));
        EXPECT_EQ(p, after);
        ASSERT_TRUE(stack.undo(p));
    }
}

TEST_F(SourceEditTest, Marks) {
    const AssetId a{"a"};
    const auto range = [&] { return markedRange(p.assets.at(a)); };
    EXPECT_EQ(range(), (TimeRange{f(0), f(300)}));
    CommandStack stack;
    ASSERT_TRUE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, f(50), std::nullopt), p));
    ASSERT_TRUE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, f(50), f(80)), p));
    EXPECT_EQ(range(), (TimeRange{f(50), f(30)}));
    // An in mark behind the out mark drops the out mark, and the other way round
    ASSERT_TRUE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, f(90), f(80)), p));
    EXPECT_EQ(range(), (TimeRange{f(90), f(210)}));
    ASSERT_TRUE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, f(90), f(20)), p));
    EXPECT_EQ(range(), (TimeRange{f(0), f(20)}));
    ASSERT_TRUE(stack.undo(p));
    ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(range(), (TimeRange{f(50), f(30)}));

    EXPECT_FALSE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, f(301), std::nullopt), p));
    EXPECT_FALSE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, f(300), std::nullopt), p));
    EXPECT_FALSE(stack.execute(std::make_unique<SetSourceMarksCommand>(a, std::nullopt, f(0)), p));
    EXPECT_EQ(range(), (TimeRange{f(50), f(30)}));

    // Saved with the project, and old projects have none
    const auto text = serializeProjectToJson(p);
    ASSERT_TRUE(text);
    const auto again = deserializeProjectFromJson(*text);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->assets.at(a), p.assets.at(a));
    p.assets.at(a).markIn.reset();
    p.assets.at(a).markOut.reset();
    EXPECT_EQ(serializeProjectToJson(p)->find("markIn"), std::string::npos);
}

TEST_F(SourceEditTest, MarksDoNotMakeRenderingsOld) {
    const auto print = [&] { return spanFingerprint(**SequenceSnapshot::create(p, seq, 1), FrameSpan{0, 50}); };
    const std::string before = print();
    ASSERT_FALSE(before.empty());
    p.assets.at(AssetId{"a"}).markIn = f(5);
    EXPECT_EQ(print(), before);
}

TEST_F(SourceEditTest, MonitorHoldsTheFileOnly) {
    MediaAsset a = p.assets.at(AssetId{"a"});
    a.video->nominalFps = Rational{24000, 1001};
    Project m = makeSourceMonitor(a, kRate30);
    const Sequence* s = &m.sequences.at(sourceMonitorSequenceId());
    EXPECT_EQ(s->width, 1920U);
    EXPECT_EQ(s->height, 1080U);
    EXPECT_EQ(s->frameRate, (Rational{24000, 1001}));
    ASSERT_EQ(s->tracks.size(), 2U);
    EXPECT_EQ(s->tracks[0].clips[0].linkGroupId, s->tracks[1].clips[0].linkGroupId);
    EXPECT_TRUE(SequenceSnapshot::create(m, sourceMonitorSequenceId(), 1));

    a.video->rotationDegrees = 90;
    a.audio.reset();
    m = makeSourceMonitor(a, kRate30);
    s = &m.sequences.at(sourceMonitorSequenceId());
    EXPECT_EQ(s->width, 1080U);
    EXPECT_EQ(s->tracks.size(), 1U);

    a.kind = MediaKind::Image;
    a.duration = RationalTime{0, kRate30};
    m = makeSourceMonitor(a, kRate30);
    EXPECT_EQ(m.sequences.at(sourceMonitorSequenceId()).tracks[0].clips[0].duration, f(150));
    EXPECT_EQ(markedRange(a), (TimeRange{f(0), f(150)}));
}

} // namespace
} // namespace cutpro::core
