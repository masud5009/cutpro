#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <gtest/gtest.h>

#include <memory>

namespace {

using namespace cutpro::core;

const Rational kFps = kRate30;

RationalTime frames(std::int64_t f) {
    return RationalTime{f, kFps};
}

Clip makeMediaClip(const char* id,
                   const char* assetId,
                   std::int64_t startFrame,
                   std::int64_t durFrames,
                   std::int64_t srcInFrame = 0) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{assetId}};
    c.timelineStart = frames(startFrame);
    c.duration = frames(durFrames);
    c.sourceIn = frames(srcInFrame);
    return c;
}

Project makeBaseTimelineProject() {
    Project proj;
    proj.name = "Timeline Test Project";

    MediaAsset avAsset;
    avAsset.id = AssetId{"asset_av"};
    avAsset.name = "AV Clip 300f";
    avAsset.kind = MediaKind::VideoAudio;
    avAsset.duration = frames(300);
    proj.assets.emplace(avAsset.id, avAsset);

    MediaAsset shortAudioAsset;
    shortAudioAsset.id = AssetId{"asset_audio_short"};
    shortAudioAsset.name = "Short Audio 120f";
    shortAudioAsset.kind = MediaKind::Audio;
    shortAudioAsset.duration = frames(120);
    proj.assets.emplace(shortAudioAsset.id, shortAudioAsset);

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Main";
    seq.frameRate = kFps;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Track v2;
    v2.id = TrackId{"v2"};
    v2.name = "V2";
    v2.type = TrackType::Video;

    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "A1";
    a1.type = TrackType::Audio;

    Track c1;
    c1.id = TrackId{"c1"};
    c1.name = "Captions";
    c1.type = TrackType::Caption;
    c1.syncLock = false;

    seq.tracks = {v1, v2, a1, c1};
    proj.sequences.emplace(seq.id, seq);
    proj.activeSequenceId = seq.id;
    return proj;
}

TEST(TimelineOverwriteTest, HandlesLeftRightFullSwallowMiddleSplitAndMultiClipSpan) {
    const SequenceId seqId{"seq_1"};
    const TrackId v1Id{"v1"};

    // 1. Left overhang: [0, 100) overwritten by [60, 140) -> [0, 60), [60, 140)
    {
        Project proj = makeBaseTimelineProject();
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("base", "asset_av", 0, 100, 10)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("ov", "asset_av", 60, 80, 0)));
        const auto& clips = proj.sequences.at(seqId).tracks[0].clips;
        ASSERT_EQ(clips.size(), 2u);
        EXPECT_EQ(clips[0].id, ClipId{"base"});
        EXPECT_EQ(clips[0].timelineStart, frames(0));
        EXPECT_EQ(clips[0].duration, frames(60));
        EXPECT_EQ(clips[0].sourceIn, frames(10));
        EXPECT_EQ(clips[1].id, ClipId{"ov"});
        EXPECT_EQ(clips[1].timelineStart, frames(60));
        EXPECT_EQ(clips[1].duration, frames(80));
    }

    // 2. Right overhang: [50, 150) overwritten by [0, 80) -> [0, 80), [80, 150) with sourceIn += 30
    {
        Project proj = makeBaseTimelineProject();
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("base", "asset_av", 50, 100, 20)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("ov", "asset_av", 0, 80, 0)));
        const auto& clips = proj.sequences.at(seqId).tracks[0].clips;
        ASSERT_EQ(clips.size(), 2u);
        EXPECT_EQ(clips[0].id, ClipId{"ov"});
        EXPECT_EQ(clips[1].id, ClipId{"base"});
        EXPECT_EQ(clips[1].timelineStart, frames(80));
        EXPECT_EQ(clips[1].duration, frames(70));
        EXPECT_EQ(clips[1].sourceIn, frames(50)); // 20 + (80 - 50) = 50
    }

    // 3. Full swallow: [40, 80) overwritten by [20, 120) -> only [20, 120)
    {
        Project proj = makeBaseTimelineProject();
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("victim", "asset_av", 40, 40, 0)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("swallower", "asset_av", 20, 100, 0)));
        const auto& clips = proj.sequences.at(seqId).tracks[0].clips;
        ASSERT_EQ(clips.size(), 1u);
        EXPECT_EQ(clips[0].id, ClipId{"swallower"});
    }

    // 4. Middle split: [0, 200) overwritten by [60, 120) -> [0, 60), [60, 120), [120, 200)
    {
        Project proj = makeBaseTimelineProject();
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("long", "asset_av", 0, 200, 10)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("punch_in", "asset_av", 60, 60, 0)));
        const auto& clips = proj.sequences.at(seqId).tracks[0].clips;
        ASSERT_EQ(clips.size(), 3u);
        EXPECT_EQ(clips[0].timelineStart, frames(0));
        EXPECT_EQ(clips[0].duration, frames(60));
        EXPECT_EQ(clips[0].sourceIn, frames(10));

        EXPECT_EQ(clips[1].id, ClipId{"punch_in"});
        EXPECT_EQ(clips[1].timelineStart, frames(60));
        EXPECT_EQ(clips[1].duration, frames(60));

        EXPECT_EQ(clips[2].timelineStart, frames(120));
        EXPECT_EQ(clips[2].duration, frames(80));
        EXPECT_EQ(clips[2].sourceIn, frames(130)); // 10 + 120 = 130
    }

    // 5. Multi-clip span: 4 adjacent 50f clips overwritten by [30, 170)
    {
        Project proj = makeBaseTimelineProject();
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("c1", "asset_av", 0, 50, 0)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("c2", "asset_av", 50, 50, 50)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("c3", "asset_av", 100, 50, 100)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("c4", "asset_av", 150, 50, 150)));
        ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, makeMediaClip("span", "asset_av", 30, 140, 0)));

        const auto& clips = proj.sequences.at(seqId).tracks[0].clips;
        ASSERT_EQ(clips.size(), 3u);
        EXPECT_EQ(clips[0].id, ClipId{"c1"});
        EXPECT_EQ(clips[0].duration, frames(30));
        EXPECT_EQ(clips[1].id, ClipId{"span"});
        EXPECT_EQ(clips[1].timelineStart, frames(30));
        EXPECT_EQ(clips[1].duration, frames(140));
        EXPECT_EQ(clips[2].id, ClipId{"c4"});
        EXPECT_EQ(clips[2].timelineStart, frames(170));
        EXPECT_EQ(clips[2].duration, frames(30));
        EXPECT_EQ(clips[2].sourceIn, frames(170));
    }
}

TEST(TimelineSplitTest, SpeedRatesReverseLinkedClipsAndKeyframeOffsets) {
    const SequenceId seqId{"seq_1"};
    const TrackId v1Id{"v1"};
    const TrackId a1Id{"a1"};

    Project proj = makeBaseTimelineProject();

    // 1. Boundary rejection + 2.0x constant speed split + keyframe preservation
    Clip fastClip = makeMediaClip("fast_v", "asset_av", 0, 100, 20);
    fastClip.timeRemap.rate = 2.0; // covers source [20 .. 220)
    fastClip.linkGroupId = LinkGroupId{"grp_1"};
    fastClip.opacity.upsertKeyframe(
        Keyframe<float>{frames(0), 0.0f, InterpolationMode::Linear, TangentMode::Broken});
    fastClip.opacity.upsertKeyframe(
        Keyframe<float>{frames(100), 1.0f, InterpolationMode::Linear, TangentMode::Broken});

    Clip linkedAudio = makeMediaClip("fast_a", "asset_av", 0, 100, 20);
    linkedAudio.timeRemap.rate = 2.0;
    linkedAudio.linkGroupId = LinkGroupId{"grp_1"};

    ASSERT_TRUE(insertClip(proj, seqId, v1Id, fastClip));
    ASSERT_TRUE(insertClip(proj, seqId, a1Id, linkedAudio));

    // Boundary rejections
    EXPECT_EQ(splitClip(proj, seqId, ClipId{"fast_v"}, frames(0)).error().code, ErrorCode::OutOfRange);
    EXPECT_EQ(splitClip(proj, seqId, ClipId{"fast_v"}, frames(100)).error().code, ErrorCode::OutOfRange);

    // Split at t = 40 (linked V+A split together!)
    const auto splitRes = splitClip(proj, seqId, ClipId{"fast_v"}, frames(40));
    ASSERT_TRUE(splitRes.hasValue()) << splitRes.error().message;
    ASSERT_EQ(splitRes->createdRightClipIds.size(), 2u);

    const auto& vClips = proj.sequences.at(seqId).tracks[0].clips;
    const auto& aClips = proj.sequences.at(seqId).tracks[2].clips;
    ASSERT_EQ(vClips.size(), 2u);
    ASSERT_EQ(aClips.size(), 2u);

    // Left 40 frames at 2.0x consumed 80 source frames -> right.sourceIn = 20 + 80 = 100
    EXPECT_EQ(vClips[0].sourceIn, frames(20));
    EXPECT_EQ(vClips[1].sourceIn, frames(100));
    EXPECT_EQ(aClips[1].sourceIn, frames(100));

    // Verify linked groups stayed paired independently on left and right
    EXPECT_EQ(vClips[0].linkGroupId, aClips[0].linkGroupId);
    EXPECT_EQ(vClips[1].linkGroupId, aClips[1].linkGroupId);
    EXPECT_NE(vClips[0].linkGroupId, vClips[1].linkGroupId);

    // Verify opacity keyframe continuity across split (0.0 -> 0.4 on left, 0.4 -> 1.0 on right)
    EXPECT_NEAR(vClips[0].opacity.evaluate(frames(0)), 0.0f, 1e-5f);
    EXPECT_NEAR(vClips[0].opacity.evaluate(frames(40)), 0.4f, 1e-5f);
    EXPECT_NEAR(vClips[1].opacity.evaluate(frames(0)), 0.4f, 1e-5f);
    EXPECT_NEAR(vClips[1].opacity.evaluate(frames(30)), 0.7f, 1e-5f);
    EXPECT_NEAR(vClips[1].opacity.evaluate(frames(60)), 1.0f, 1e-5f);

    // 2. 0.5x slow-mo split + Reverse 2.0x split frame-for-frame source continuity
    Project revProj = makeBaseTimelineProject();
    Clip revClip = makeMediaClip("rev_c", "asset_av", 10, 60, 40);
    revClip.timeRemap.rate = 2.0;
    revClip.timeRemap.reverse = true; // plays source [160 -> 40] over timeline [10, 70)
    ASSERT_TRUE(insertClip(revProj, seqId, v1Id, revClip));

    const RationalTime expectedBeforeSplit = revClip.mapToSourceTime(frames(20)); // at timeline t = 30
    ASSERT_TRUE(splitClip(revProj, seqId, ClipId{"rev_c"}, frames(30)));

    const auto& rClips = revProj.sequences.at(seqId).tracks[0].clips;
    ASSERT_EQ(rClips.size(), 2u);
    // Left half [10, 30) dur=20, right half [30, 70) dur=40 (covers 80 source frames [40..120])
    // So left.sourceIn must be 40 + 80 = 120, right.sourceIn must remain 40!
    EXPECT_EQ(rClips[0].sourceIn, frames(120));
    EXPECT_EQ(rClips[1].sourceIn, frames(40));
    EXPECT_EQ(rClips[0].mapToSourceTime(frames(20)), expectedBeforeSplit);
    EXPECT_EQ(rClips[1].mapToSourceTime(frames(0)), expectedBeforeSplit);
}

TEST(TimelineTrimMoveDeleteAndTransitionCleanupTest, EnforcesBoundsSyncLockTrackLockAndTransitions) {
    const SequenceId seqId{"seq_1"};
    const TrackId v1Id{"v1"};
    const TrackId v2Id{"v2"};
    const TrackId a1Id{"a1"};
    const TrackId c1Id{"c1"};

    Project proj = makeBaseTimelineProject();
    // V1 is magnetic; V2 is sync-locked unlocked; C1 is locked!
    proj.sequences.at(seqId).tracks[0].magnetic = true;
    proj.sequences.at(seqId).tracks[1].syncLock = true;
    proj.sequences.at(seqId).tracks[3].syncLock = true;
    proj.sequences.at(seqId).tracks[3].locked = true;

    // Place a caption clip on C1 BEFORE locking? Unlock temporarily to populate C1, then lock it
    proj.sequences.at(seqId).tracks[3].locked = false;
    Clip capClip;
    capClip.id = ClipId{"cap_1"};
    capClip.name = "Locked Caption";
    capClip.source = TextClipSource{"Do not move me", {}, std::nullopt};
    capClip.timelineStart = frames(150);
    capClip.duration = frames(50);
    ASSERT_TRUE(insertClip(proj, seqId, c1Id, capClip));
    proj.sequences.at(seqId).tracks[3].locked = true;

    // Linked V1 (asset 300f) + A1 (asset 120f!) starting at 0, sourceIn = 20, dur = 80
    Clip vClip1 = makeMediaClip("v_1", "asset_av", 0, 80, 20);
    vClip1.linkGroupId = LinkGroupId{"lnk"};
    Clip aClip1 = makeMediaClip("a_1", "asset_audio_short", 0, 80, 20); // max tail left = 120 - 100 = 20f!
    aClip1.linkGroupId = LinkGroupId{"lnk"};

    Clip vClip2 = makeMediaClip("v_2", "asset_av", 80, 60, 0);
    Clip v2Marker = makeMediaClip("v2_downstream", "asset_av", 100, 40, 0);

    ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, vClip1));
    ASSERT_TRUE(overwriteClip(proj, seqId, a1Id, aClip1));
    ASSERT_TRUE(overwriteClip(proj, seqId, v1Id, vClip2));
    ASSERT_TRUE(overwriteClip(proj, seqId, v2Id, v2Marker));

    // Attach a 40-frame cross-transition between v_1 and v_2
    Transition tr;
    tr.id = TransitionId{"tr_12"};
    tr.fromClipId = ClipId{"v_1"};
    tr.toClipId = ClipId{"v_2"};
    tr.duration = frames(40);
    proj.sequences.at(seqId).tracks[0].transitions.push_back(tr);

    // 1. Linked Trim Out by +50 frames -> clamped to +20 frames by short audio asset (120f total)!
    const auto trimOutRes = trimClip(proj, seqId, ClipId{"v_1"}, TrimEdge::Out, frames(50));
    ASSERT_TRUE(trimOutRes.hasValue());
    EXPECT_EQ(trimOutRes.value(), frames(20));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[0].duration, frames(100));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[2].clips[0].duration, frames(100));
    // Magnetic ripple pushed v_2 from 80 -> 100 AND sync-locked V2 clip from 100 -> 120, while locked C1 stayed at 150!
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[1].timelineStart, frames(100));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[1].clips[0].timelineStart, frames(120));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[3].clips[0].timelineStart, frames(150));

    // 2. Trim Out v_2 down to 15 frames (request -500 -> clamped to minDuration = 1 frame if -500, let's request -45 -> 15f)
    // Verify transition duration (40f) clamps automatically to min(100f, 15f) = 15f!
    ASSERT_TRUE(trimClip(proj, seqId, ClipId{"v_2"}, TrimEdge::Out, frames(-45)));
    ASSERT_EQ(proj.sequences.at(seqId).tracks[0].transitions.size(), 1u);
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].transitions[0].duration, frames(15));

    // Minimum duration floor check (request -999 frames -> clamps to -14f, leaving 1 frame;
    // primaryOldEnd was 115, so sync-locked V2 clip at 120 shifts left by -14f to 106!)
    ASSERT_TRUE(trimClip(proj, seqId, ClipId{"v_2"}, TrimEdge::Out, frames(-999)));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[1].duration, frames(1));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].transitions[0].duration, frames(1));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[1].clips[0].timelineStart, frames(106));

    // 3. Move tests: incompatible track type & locked track rejected; cross-track V1->V2 move succeeds
    MediaAsset videoOnlyAsset;
    videoOnlyAsset.id = AssetId{"asset_video_only"};
    videoOnlyAsset.name = "Silent B-Roll";
    videoOnlyAsset.kind = MediaKind::Video;
    videoOnlyAsset.duration = frames(100);
    proj.assets.emplace(videoOnlyAsset.id, videoOnlyAsset);
    ASSERT_TRUE(overwriteClip(proj, seqId, v2Id, makeMediaClip("silent_v", "asset_video_only", 300, 30, 0)));

    const auto badAudioMove = moveClip(proj, seqId, ClipId{"silent_v"}, a1Id, frames(300));
    ASSERT_FALSE(badAudioMove.hasValue());
    EXPECT_EQ(badAudioMove.error().code, ErrorCode::InvalidArgument);

    const auto lockedTrackMove = moveClip(proj, seqId, ClipId{"v_2"}, c1Id, frames(200));
    ASSERT_FALSE(lockedTrackMove.hasValue());
    EXPECT_EQ(lockedTrackMove.error().code, ErrorCode::InvalidState);

    const auto lockedDelete = deleteClip(proj, seqId, ClipId{"cap_1"});
    ASSERT_FALSE(lockedDelete.hasValue());
    EXPECT_EQ(lockedDelete.error().code, ErrorCode::InvalidState);

    // Delete temporary silent_v before checking V1->V2 move & ripple delete offsets
    DeleteClipOptions freeDeleteOpts;
    freeDeleteOpts.ripplePolicy = RipplePolicy::ForceFree;
    ASSERT_TRUE(deleteClip(proj, seqId, ClipId{"silent_v"}, freeDeleteOpts));

    ASSERT_TRUE(moveClip(proj, seqId, ClipId{"v_2"}, v2Id, frames(200)));
    // Transition on V1 referencing moved v_2 must be cleaned up automatically!
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].transitions.empty());

    // 4. Ripple Delete of v_1 (duration 100f): deletes linked a_1 too, shifts sync-locked V2 left by 100f, leaves locked C1 at 150!
    ASSERT_TRUE(deleteClip(proj, seqId, ClipId{"v_1"}));
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].clips.empty());
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[2].clips.empty());
    EXPECT_EQ(proj.sequences.at(seqId).tracks[1].clips[0].timelineStart, frames(6));   // 106 - 100 = 6
    EXPECT_EQ(proj.sequences.at(seqId).tracks[1].clips[1].timelineStart, frames(100)); // 200 - 100 = 100
    EXPECT_EQ(proj.sequences.at(seqId).tracks[3].clips[0].timelineStart, frames(150)); // locked C1 untouched!
}

TEST(TimelineMoveTest, PictureAndSoundClipsKeepTheirKindOfTrack) {
    const SequenceId seqId{"seq_1"};
    Project proj = makeBaseTimelineProject();
    // Both clips use a file that has picture and sound
    ASSERT_TRUE(overwriteClip(proj, seqId, TrackId{"v1"}, makeMediaClip("picture", "asset_av", 0, 60)));
    ASSERT_TRUE(overwriteClip(proj, seqId, TrackId{"a1"}, makeMediaClip("sound", "asset_av", 100, 60)));
    const Project before = proj;

    const auto pictureDown = moveClip(proj, seqId, ClipId{"picture"}, TrackId{"a1"}, frames(110));
    ASSERT_FALSE(pictureDown);
    EXPECT_EQ(pictureDown.error().code, ErrorCode::InvalidArgument);
    const auto soundUp = moveClip(proj, seqId, ClipId{"sound"}, TrackId{"v2"}, frames(0));
    ASSERT_FALSE(soundUp);
    EXPECT_EQ(soundUp.error().code, ErrorCode::InvalidArgument);
    EXPECT_EQ(proj, before);

    EXPECT_TRUE(moveClip(proj, seqId, ClipId{"picture"}, TrackId{"v2"}, frames(110)));
}

TEST(TimelineCommandsUndoRedoTest, ExactStructuralEqualityAcrossAllCommandsAndMacros) {
    const SequenceId seqId{"seq_1"};
    const TrackId v1Id{"v1"};
    const TrackId v2Id{"v2"};

    Project proj = makeBaseTimelineProject();
    proj.sequences.at(seqId).tracks[0].magnetic = true;
    CommandStack stack;

    const Project state0 = proj;

    ASSERT_TRUE(stack.execute(
        std::make_unique<InsertClipCommand>(seqId, v1Id, makeMediaClip("c1", "asset_av", 0, 120, 10)),
        proj));
    const Project state1 = proj;

    ASSERT_TRUE(stack.execute(
        std::make_unique<OverwriteClipCommand>(seqId, v1Id, makeMediaClip("c2", "asset_av", 60, 80, 0)),
        proj));
    const Project state2 = proj;

    SplitClipOptions splitOpts;
    splitOpts.primaryRightClipId = ClipId{"c2_right"};
    ASSERT_TRUE(stack.execute(
        std::make_unique<SplitClipCommand>(seqId, ClipId{"c2"}, frames(100), splitOpts), proj));
    const Project state3 = proj;

    ASSERT_TRUE(stack.execute(
        std::make_unique<TrimClipCommand>(seqId, ClipId{"c1"}, TrimEdge::Out, frames(20)), proj));
    const Project state4 = proj;

    ASSERT_TRUE(stack.execute(
        std::make_unique<MoveClipCommand>(seqId, ClipId{"c2_right"}, v2Id, frames(180)), proj));
    const Project state5 = proj;

    // MacroCommand combining Trim In + Lift Delete
    auto macro = std::make_unique<MacroCommand>("Trim and Lift Delete");
    macro->addCommand(
        std::make_unique<TrimClipCommand>(seqId, ClipId{"c2_right"}, TrimEdge::In, frames(10)));
    DeleteClipOptions liftOpts;
    liftOpts.ripplePolicy = RipplePolicy::ForceFree;
    macro->addCommand(std::make_unique<DeleteClipCommand>(seqId, ClipId{"c2"}, liftOpts));
    ASSERT_TRUE(stack.execute(std::move(macro), proj));
    const Project state6 = proj;

    // Walk all 6 steps backward and verify exact equality at every checkpoint
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, state5);
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, state4);
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, state3);
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, state2);
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, state1);
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, state0);

    // Walk all 6 steps forward via redo and verify exact reproduction
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, state1);
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, state2);
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, state3);
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, state4);
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, state5);
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, state6);
}

} // namespace
