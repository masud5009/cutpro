#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/trim_commands.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/trim_tools.h>

#include <gtest/gtest.h>

namespace cutpro::core {
namespace {

MediaAsset makeAvAsset(const std::string& id, std::int64_t durationFrames) {
    MediaAsset a;
    a.id = AssetId{id};
    a.name = id + ".mp4";
    a.kind = MediaKind::VideoAudio;
    a.duration = RationalTime{durationFrames, kRate30};
    a.video = VideoStreamInfo{1920, 1080, kRate30};
    a.audio = AudioStreamInfo{48000, 2};
    return a;
}

Clip makeMediaClip(const std::string& id,
                   const std::string& assetId,
                   std::int64_t startF,
                   std::int64_t durF,
                   std::int64_t srcInF,
                   std::optional<std::string> linkGroup = std::nullopt) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{assetId}};
    c.timelineStart = RationalTime{startF, kRate30};
    c.duration = RationalTime{durF, kRate30};
    c.sourceIn = RationalTime{srcInF, kRate30};
    if (linkGroup.has_value()) {
        c.linkGroupId = LinkGroupId{*linkGroup};
    }
    return c;
}

TEST(TrimToolsCoreTest,
     RippleTrimMultiTrackSyncLockLockedTrackProtectionAndGapCollisionPrevention) {
    Project proj;
    proj.assets.emplace(AssetId{"asset_a"}, makeAvAsset("asset_a", 200));
    proj.assets.emplace(AssetId{"asset_b"}, makeAvAsset("asset_b", 200));

    Sequence seq;
    seq.id = SequenceId{"seq_ripple"};
    seq.frameRate = kRate30;

    // V1 (active track): [v1_c1: 0..100, srcIn=20] [v1_c2: 100..160, srcIn=0]
    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    v1.syncLock = true;
    v1.clips.push_back(makeMediaClip("v1_c1", "asset_a", 0, 100, 20));
    v1.clips.push_back(makeMediaClip("v1_c2", "asset_b", 100, 60, 0));

    // Cross-clip dissolve on V1 (`12f` across cut at `100f`)
    Transition tr;
    tr.id = TransitionId{"tr_v1"};
    tr.fromClipId = ClipId{"v1_c1"};
    tr.toClipId = ClipId{"v1_c2"};
    tr.duration = RationalTime{12, kRate30};
    tr.shaderId = "cutpro.transition.cross_dissolve";
    v1.transitions.push_back(tr);

    // V2 (unlocked `syncLock = true` overlay track):
    //   [v2_early: 0..90] ... (ONLY 10-frame gap `[90..100)`!) ... [v2_down: 100..140]
    Track v2;
    v2.id = TrackId{"v2"};
    v2.type = TrackType::Video;
    v2.syncLock = true;
    v2.locked = false;
    v2.clips.push_back(makeMediaClip("v2_early", "asset_a", 0, 90, 0));
    v2.clips.push_back(makeMediaClip("v2_down", "asset_b", 100, 40, 0));

    // V3 (`locked = true`, `syncLock = true`): MUST remain 100% untouched!
    Track v3Locked;
    v3Locked.id = TrackId{"v3_locked"};
    v3Locked.type = TrackType::Video;
    v3Locked.syncLock = true;
    v3Locked.locked = true;
    v3Locked.clips.push_back(makeMediaClip("v3_frozen", "asset_b", 100, 50, 0));
    const Track v3OriginalSnapshot = v3Locked;

    const SequenceId seqId = seq.id;
    seq.tracks = {v1, v2, v3Locked};
    proj.activeSequenceId = seqId;
    proj.sequences.emplace(seqId, seq);

    const Project initialProj = proj;
    CommandStack stack;

    // 1. Lengthen `v1_c1` Out by `+25f` (`RippleTrimCommand`):
    //    `v1_c2` and `v2_down` both shift right to `125f`; `v3_locked` stays at `100f`!
    {
        auto cmd = std::make_unique<RippleTrimCommand>(
            seqId, ClipId{"v1_c1"}, TrimEdge::Out, RationalTime{25, kRate30});
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
    }
    const Sequence& afterGrow = proj.sequences.at(seqId);
    EXPECT_EQ(afterGrow.tracks[0].clips[0].duration, (RationalTime{125, kRate30}));
    EXPECT_EQ(afterGrow.tracks[0].clips[1].timelineStart, (RationalTime{125, kRate30}));
    EXPECT_EQ(afterGrow.tracks[1].clips[1].timelineStart, (RationalTime{125, kRate30}));
    EXPECT_EQ(afterGrow.tracks[2], v3OriginalSnapshot); // Locked track 100% untouched!
    ASSERT_EQ(afterGrow.tracks[0].transitions.size(), 1u); // Cross-clip transition preserved!

    // Undo restores exact initial project
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);

    // 2. Gap Collision Prevention on negative Ripple shift:
    //    Request `-35f` on `v1_c1` Out, but `v2` only has a `10f` gap (`[90..100)`) before `v2_down`!
    //    Engine MUST clamp both `V1` and `V2` to `-10f` and flag `hitSyncLockCollision == true`!
    {
        auto cmd = std::make_unique<RippleTrimCommand>(
            seqId, ClipId{"v1_c1"}, TrimEdge::Out, RationalTime{-35, kRate30});
        auto* raw = cmd.get();
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
        EXPECT_EQ(raw->appliedDelta(), (RationalTime{-10, kRate30}));
        EXPECT_TRUE(raw->bounds().hitSyncLockCollision);
    }
    const Sequence& afterClampedShrink = proj.sequences.at(seqId);
    EXPECT_EQ(afterClampedShrink.tracks[0].clips[0].duration, (RationalTime{90, kRate30}));
    EXPECT_EQ(afterClampedShrink.tracks[0].clips[1].timelineStart, (RationalTime{90, kRate30}));
    EXPECT_EQ(afterClampedShrink.tracks[1].clips[0].timelineRange().end(),
              (RationalTime{90, kRate30}));
    EXPECT_EQ(afterClampedShrink.tracks[1].clips[1].timelineStart,
              (RationalTime{90, kRate30})); // Zero overlap!
    EXPECT_EQ(afterClampedShrink.tracks[2], v3OriginalSnapshot);

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);

    // 3. Ripple Trim `In` + `mergeKey` drag coalescing (3 drag updates -> 1 Undo step!):
    //    `v1_c1` has `srcIn = 20f` (`20f` left handle). Dragging In `-8f`, then `-15f`, then `-25f`
    //    clamps total to `-20f` (`hitLeftMediaLimit == true`) and coalesces into 1 Undo step!
    const RationalTime steps[3] = {
        RationalTime{-8, kRate30},
        RationalTime{-7, kRate30},
        RationalTime{-10, kRate30}, // pushes past 20f handle -> clamps to -5f!
    };
    TrimToolResult lastOut{};
    for (const RationalTime& st : steps) {
        auto cmd = std::make_unique<RippleTrimCommand>(
            seqId, ClipId{"v1_c1"}, TrimEdge::In, st, RippleTrimOptions{}, "drag_ripple_in", &lastOut);
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
    }
    EXPECT_TRUE(lastOut.bounds.hitLeftMediaLimit);
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[0].sourceIn, (RationalTime{0, kRate30}));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[0].duration, (RationalTime{120, kRate30}));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[1].timelineStart,
              (RationalTime{120, kRate30}));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[1].clips[1].timelineStart,
              (RationalTime{120, kRate30}));

    // Single Undo reverts all 3 coalesced steps back to `initialProj`!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_FALSE(stack.canUndo());
    EXPECT_EQ(proj, initialProj);
}

TEST(TrimToolsCoreTest,
     RollTrimDurationInvarianceHandleClampingLinkedAvAndIgnoreLinkJAndLCuts) {
    Project proj;
    // `asset_1`: 120f total (`c1` uses `[0..100)` -> `20f` tail handle!)
    // `asset_2`: 120f total (`c2` uses `[15..115)` -> `15f` head handle!)
    proj.assets.emplace(AssetId{"asset_1"}, makeAvAsset("asset_1", 120));
    proj.assets.emplace(AssetId{"asset_2"}, makeAvAsset("asset_2", 120));

    Sequence seq;
    seq.id = SequenceId{"seq_roll"};
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    v1.clips.push_back(makeMediaClip("v_1", "asset_1", 0, 100, 0, "lg_1"));
    v1.clips.push_back(makeMediaClip("v_2", "asset_2", 100, 100, 15, "lg_2"));

    Track a1;
    a1.id = TrackId{"a1"};
    a1.type = TrackType::Audio;
    a1.clips.push_back(makeMediaClip("a_1", "asset_1", 0, 100, 0, "lg_1"));
    a1.clips.push_back(makeMediaClip("a_2", "asset_2", 100, 100, 15, "lg_2"));

    const SequenceId seqId = seq.id;
    seq.tracks = {v1, a1};
    proj.activeSequenceId = seqId;
    proj.sequences.emplace(seqId, seq);

    const Project initialProj = proj;
    CommandStack stack;

    // 1. Linked A/V Roll right by `+30f` -> clamped to `+20f` (`v_1` tail handle = `20f`!),
    //    total sequence duration stays `200f`!
    {
        auto cmd = std::make_unique<RollTrimCommand>(
            seqId, ClipId{"v_1"}, ClipId{"v_2"}, RationalTime{30, kRate30});
        auto* raw = cmd.get();
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
        EXPECT_EQ(raw->appliedDelta(), (RationalTime{20, kRate30}));
        EXPECT_TRUE(raw->bounds().hitRightMediaLimit);
    }
    {
        const Sequence& s = proj.sequences.at(seqId);
        EXPECT_EQ(s.tracks[0].clips[0].duration, (RationalTime{120, kRate30}));
        EXPECT_EQ(s.tracks[0].clips[1].timelineStart, (RationalTime{120, kRate30}));
        EXPECT_EQ(s.tracks[0].clips[1].duration, (RationalTime{80, kRate30}));
        EXPECT_EQ(s.tracks[0].clips[1].sourceIn, (RationalTime{35, kRate30}));
        EXPECT_EQ(s.tracks[0].clips[1].timelineRange().end(), (RationalTime{200, kRate30}));
        // Linked Audio rolled in lockstep (`SplitEditKind::None`)
        EXPECT_EQ(s.tracks[1].clips[1].timelineStart, (RationalTime{120, kRate30}));
        EXPECT_FALSE(computeSplitEditOffset(s, LinkGroupId{"lg_2"}).hasSplitOffset());
    }
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);

    // 2. J-Cut via `ignoreLink = true` on Audio cut (`-12f`: Audio of shot 2 enters 12f early!)
    {
        RollTrimOptions jOpts;
        jOpts.ignoreLink = true;
        auto cmd = std::make_unique<RollTrimCommand>(
            seqId, ClipId{"a_1"}, ClipId{"a_2"}, RationalTime{-12, kRate30}, jOpts);
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
    }
    {
        const Sequence& s = proj.sequences.at(seqId);
        // Video cut untouched at `100f`; Audio cut rolled to `88f`!
        EXPECT_EQ(s.tracks[0].clips[1].timelineStart, (RationalTime{100, kRate30}));
        EXPECT_EQ(s.tracks[1].clips[1].timelineStart, (RationalTime{88, kRate30}));

        const SplitEditOffsetInfo off1 = computeSplitEditOffset(s, LinkGroupId{"lg_1"});
        const SplitEditOffsetInfo off2 = computeSplitEditOffset(s, LinkGroupId{"lg_2"});
        EXPECT_TRUE(off1.hasSplitOffset());
        EXPECT_EQ(off1.kind, SplitEditKind::JCut);
        EXPECT_EQ(off1.outOffsetFrames, -12);
        EXPECT_TRUE(off2.hasSplitOffset());
        EXPECT_EQ(off2.kind, SplitEditKind::JCut);
        EXPECT_EQ(off2.inOffsetFrames, -12);
    }
    ASSERT_TRUE(stack.undo(proj).hasValue());

    // 3. L-Cut via `ignoreLink = true` on Audio cut (`+14f`: Audio of shot 1 lingers 14f into shot 2!)
    {
        RollTrimOptions lOpts;
        lOpts.ignoreLink = true;
        auto cmd = std::make_unique<RollTrimCommand>(
            seqId, ClipId{"a_1"}, ClipId{"a_2"}, RationalTime{14, kRate30}, lOpts);
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
    }
    {
        const Sequence& s = proj.sequences.at(seqId);
        const SplitEditOffsetInfo off1 = computeSplitEditOffset(s, LinkGroupId{"lg_1"});
        const SplitEditOffsetInfo off2 = computeSplitEditOffset(s, LinkGroupId{"lg_2"});
        EXPECT_EQ(off1.kind, SplitEditKind::LCut);
        EXPECT_EQ(off1.outOffsetFrames, +14);
        EXPECT_EQ(off2.kind, SplitEditKind::LCut);
        EXPECT_EQ(off2.inOffsetFrames, +14);
    }
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);
}

TEST(TrimToolsCoreTest, SlipEditClampsSourceBoundsHandles2xSpeedReverseAndRejectsFreezeFrame) {
    Project proj;
    // `asset_main`: 120f (`4.0s`)
    proj.assets.emplace(AssetId{"asset_main"}, makeAvAsset("asset_main", 120));

    Sequence seq;
    seq.id = SequenceId{"seq_slip"};
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    // Clip 0: `2.0x` constant speed, `duration = 30f` (`sourceSpan = 60f`), `sourceIn = 20f`
    // -> head source = `20f` (`10f` timeline), tail source = `120 - (20+60) = 40f` (`20f` timeline)!
    Clip fastClip = makeMediaClip("c_fast", "asset_main", 0, 30, 20);
    fastClip.timeRemap.rate = 2.0;

    // Clip 1: `reverse = true`, `1.0x`, `duration = 40f`, `sourceIn = 30f`
    // -> `[30..70)` in source (`30f` head, `50f` tail)!
    Clip revClip = makeMediaClip("c_rev", "asset_main", 30, 40, 30);
    revClip.timeRemap.reverse = true;

    // Clip 2: `FreezeFrame` hold -> MUST reject `slipClip` cleanly!
    Clip freezeClip = makeMediaClip("c_freeze", "asset_main", 70, 30, 15);
    freezeClip.timeRemap.mode = TimeRemapMode::FreezeFrame;
    freezeClip.timeRemap.freezeFrame = true;
    freezeClip.timeRemap.frozenSourceTime = RationalTime{15, kRate30};

    v1.clips = {fastClip, revClip, freezeClip};
    const SequenceId seqId = seq.id;
    seq.tracks = {v1};
    proj.activeSequenceId = seqId;
    proj.sequences.emplace(seqId, seq);

    const Project initialProj = proj;
    CommandStack stack;

    // 1. Freeze-frame clip rejects Slip cleanly
    EXPECT_FALSE(slipClip(proj, seqId, ClipId{"c_freeze"}, RationalTime{5, kRate30}).hasValue());

    // 2. Slip `2.0x` clip by `+25f` timeline -> clamps to `+20f` timeline (`+40f` source -> `sourceIn = 60f`),
    //    `timelineRange` `[0, 30)` is 100% invariant!
    {
        auto cmd = std::make_unique<SlipClipCommand>(
            seqId, ClipId{"c_fast"}, RationalTime{25, kRate30}, SlipClipOptions{}, "slip_fast");
        auto* raw = cmd.get();
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
        EXPECT_EQ(raw->appliedDelta(), (RationalTime{20, kRate30}));
        EXPECT_TRUE(raw->bounds().hitRightMediaLimit);
    }
    {
        const Clip& c = proj.sequences.at(seqId).tracks[0].clips[0];
        EXPECT_EQ(c.timelineStart, (RationalTime{0, kRate30}));
        EXPECT_EQ(c.duration, (RationalTime{30, kRate30}));
        EXPECT_EQ(c.sourceIn, (RationalTime{60, kRate30})); // 60 + 30*2.0 == 120 == asset.duration!
    }
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);

    // 3. Slip `reverse` clip by `-40f` -> clamps to `-30f` (`sourceIn = 0f`), `timelineRange` `[30, 70)` invariant!
    {
        auto cmd = std::make_unique<SlipClipCommand>(
            seqId, ClipId{"c_rev"}, RationalTime{-40, kRate30});
        auto* raw = cmd.get();
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
        EXPECT_EQ(raw->appliedDelta(), (RationalTime{-30, kRate30}));
        EXPECT_TRUE(raw->bounds().hitLeftMediaLimit);
        const Clip& c = proj.sequences.at(seqId).tracks[0].clips[1];
        EXPECT_EQ(c.timelineStart, (RationalTime{30, kRate30}));
        EXPECT_EQ(c.duration, (RationalTime{40, kRate30}));
        EXPECT_EQ(c.sourceIn, (RationalTime{0, kRate30}));
    }
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);
}

TEST(TrimToolsCoreTest,
     SlideEditCompensatesNeighborsPreservesDurationUpdatesTransitionsAndComputesTrimMonitor) {
    Project proj;
    // `a_prev`: 80f (`c_prev` uses `[0..60)` -> `20f` tail handle)
    // `a_mid`:  100f (`c_mid` uses `[10..50)`)
    // `a_next`: 90f (`c_next` uses `[12..72)` -> `12f` head handle!)
    proj.assets.emplace(AssetId{"a_prev"}, makeAvAsset("a_prev", 80));
    proj.assets.emplace(AssetId{"a_mid"}, makeAvAsset("a_mid", 100));
    proj.assets.emplace(AssetId{"a_next"}, makeAvAsset("a_next", 90));

    Sequence seq;
    seq.id = SequenceId{"seq_slide"};
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    v1.clips.push_back(makeMediaClip("c_prev", "a_prev", 0, 60, 0));
    v1.clips.push_back(makeMediaClip("c_mid", "a_mid", 60, 40, 10));
    v1.clips.push_back(makeMediaClip("c_next", "a_next", 100, 60, 12));

    Transition trLeft;
    trLeft.id = TransitionId{"tr_left"};
    trLeft.fromClipId = ClipId{"c_prev"};
    trLeft.toClipId = ClipId{"c_mid"};
    trLeft.duration = RationalTime{10, kRate30};
    trLeft.shaderId = "cutpro.transition.cross_dissolve";
    v1.transitions.push_back(trLeft);

    const SequenceId seqId = seq.id;
    seq.tracks = {v1};
    proj.activeSequenceId = seqId;
    proj.sequences.emplace(seqId, seq);

    const Project initialProj = proj;
    CommandStack stack;

    // 1. Slide `c_mid` LEFT by `-20f` -> clamped to `-12f` because `c_next` only has `12f` head handle!
    TrimBounds slideBounds{};
    {
        auto cmd = std::make_unique<SlideClipCommand>(
            seqId, ClipId{"c_mid"}, RationalTime{-20, kRate30}, SlideClipOptions{}, "slide_1");
        auto* raw = cmd.get();
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
        EXPECT_EQ(raw->appliedDelta(), (RationalTime{-12, kRate30}));
        EXPECT_TRUE(raw->bounds().hitLeftMediaLimit);
        slideBounds = raw->bounds();
    }

    const Sequence& s = proj.sequences.at(seqId);
    // `c_prev`: `[0..48)` (`-12f`)
    EXPECT_EQ(s.tracks[0].clips[0].duration, (RationalTime{48, kRate30}));
    // `c_mid`: `[48..88)`, `duration == 40f` & `sourceIn == 10f` INVARIANT!
    EXPECT_EQ(s.tracks[0].clips[1].timelineStart, (RationalTime{48, kRate30}));
    EXPECT_EQ(s.tracks[0].clips[1].duration, (RationalTime{40, kRate30}));
    EXPECT_EQ(s.tracks[0].clips[1].sourceIn, (RationalTime{10, kRate30}));
    // `c_next`: `[88..160)` (`sourceIn == 0f`, total sequence end == `160f` INVARIANT!)
    EXPECT_EQ(s.tracks[0].clips[2].timelineStart, (RationalTime{88, kRate30}));
    EXPECT_EQ(s.tracks[0].clips[2].duration, (RationalTime{72, kRate30}));
    EXPECT_EQ(s.tracks[0].clips[2].sourceIn, (RationalTime{0, kRate30}));
    EXPECT_EQ(s.tracks[0].clips[2].timelineRange().end(), (RationalTime{160, kRate30}));
    ASSERT_EQ(s.tracks[0].transitions.size(), 1u);

    // 2. Verify `computeTrimMonitorState` for `Slide` (`PREV OUT | NEXT IN`), `Slip` (`SLIP IN | SLIP OUT`), and `Roll` (`OUT | IN`)
    const auto snapRes = SequenceSnapshot::create(proj, seqId, 1);
    ASSERT_TRUE(snapRes.hasValue());

    ActiveTrimSession slideSess;
    slideSess.toolMode = TrimToolMode::Slide;
    slideSess.primaryClipId = ClipId{"c_mid"};
    slideSess.cumulativeAppliedDelta = RationalTime{-12, kRate30};
    slideSess.latestBounds = slideBounds;
    const TrimMonitorState slideMon = computeTrimMonitorState(*snapRes.value(), slideSess);
    EXPECT_TRUE(slideMon.active);
    EXPECT_EQ(slideMon.toolBadge, "SLIDE");
    EXPECT_EQ(slideMon.leftPane.label, "PREV OUT");
    EXPECT_EQ(slideMon.rightPane.label, "NEXT IN");
    EXPECT_EQ(slideMon.leftPane.timelineTime, (RationalTime{47, kRate30}));
    EXPECT_EQ(slideMon.rightPane.timelineTime, (RationalTime{88, kRate30}));
    EXPECT_EQ(slideMon.deltaFrames, -12);
    EXPECT_TRUE(slideMon.rightPane.atMediaLimit);

    ActiveTrimSession slipSess;
    slipSess.toolMode = TrimToolMode::Slip;
    slipSess.primaryClipId = ClipId{"c_mid"};
    const TrimMonitorState slipMon = computeTrimMonitorState(*snapRes.value(), slipSess);
    EXPECT_EQ(slipMon.leftPane.label, "SLIP IN");
    EXPECT_EQ(slipMon.rightPane.label, "SLIP OUT");
    EXPECT_EQ(slipMon.leftPane.timelineTime, (RationalTime{48, kRate30}));
    EXPECT_EQ(slipMon.rightPane.timelineTime, (RationalTime{87, kRate30}));

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);
}

} // namespace
} // namespace cutpro::core
