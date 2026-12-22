#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/transition_handle_validator.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

namespace {

using namespace cutpro::core;

Project makeTwoTrackAvProject() {
    Project p;
    MediaAsset asset;
    asset.id = AssetId{"asset_av"};
    asset.name = "Hero AV";
    asset.filePath = "D:/media/hero.mp4";
    asset.kind = MediaKind::VideoAudio;
    asset.duration = RationalTime{180, kRate30}; // 6.0s
    asset.video = VideoStreamInfo{1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    asset.audio = AudioStreamInfo{48000, 2, "aac"};
    p.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Speed Seq";
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    v1.magnetic = false;
    v1.syncLock = true;

    Track a1;
    a1.id = TrackId{"a1"};
    a1.type = TrackType::Audio;
    a1.magnetic = false;
    a1.syncLock = true;

    Track v2;
    v2.id = TrackId{"v2"};
    v2.type = TrackType::Video;
    v2.magnetic = false;
    v2.syncLock = true;

    seq.tracks = {v1, a1, v2};
    p.activeSequenceId = seq.id;
    p.sequences.emplace(seq.id, seq);
    return p;
}

Clip makeLinkedClip(const char* id,
                    const char* linkId,
                    int startFrame,
                    int durationFrames,
                    int sourceInFrame = 0) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{"asset_av"}};
    c.timelineStart = RationalTime{startFrame, kRate30};
    c.duration = RationalTime{durationFrames, kRate30};
    c.sourceIn = RationalTime{sourceInFrame, kRate30};
    if (linkId != nullptr) {
        c.linkGroupId = LinkGroupId{linkId};
    }
    return c;
}

TEST(SpeedReverseAndFreezeCoreTest, SpeedDurationMatrixLinkedResizeMagneticVsFreeAndUndoCoalescing) {
    Project proj = makeTwoTrackAvProject();
    const SequenceId seqId{"seq_1"};
    auto& seq = proj.sequences.at(seqId);

    // Place 2.0s (60 frames) linked clip at [0, 60) on V1 + A1
    seq.tracks[0].clips.push_back(makeLinkedClip("v_c1", "lg_1", 0, 60, 0));
    seq.tracks[1].clips.push_back(makeLinkedClip("a_c1", "lg_1", 0, 60, 0));

    CommandStack stack;

    struct MatrixCase {
        double rate;
        std::int64_t expectedFrames;
    };
    // 60 frames (2.0s) source span across 0.1x .. 100.0x -> back to 1.0x!
    const std::vector<MatrixCase> kMatrix = {
        {0.1, 600},
        {0.5, 120},
        {1.0, 60},
        {2.0, 30},
        {10.0, 6},
        {100.0, 1}, // 60 / 100 = 0.6 -> rounded/clamped >= 1 frame!
        {1.0, 60},  // Exact recovery from `constantSourceSpan` without quantization drift!
    };

    for (const auto& tc : kMatrix) {
        SetClipSpeedOptions opts;
        opts.affectLinkedClips = true;
        opts.preservePitch = (tc.rate <= 4.0);
        ASSERT_TRUE(stack.execute(
            std::make_unique<SetClipSpeedCommand>(seqId, ClipId{"v_c1"}, tc.rate, opts, "spd_drag"),
            proj));

        const Clip& vc = seq.tracks[0].clips[0];
        const Clip& ac = seq.tracks[1].clips[0];
        EXPECT_NEAR(vc.timeRemap.rate, tc.rate, 1e-6);
        EXPECT_NEAR(ac.timeRemap.rate, tc.rate, 1e-6);
        EXPECT_EQ(vc.duration, (RationalTime{tc.expectedFrames, kRate30})) << "rate=" << tc.rate;
        EXPECT_EQ(ac.duration, (RationalTime{tc.expectedFrames, kRate30})) << "rate=" << tc.rate;
        EXPECT_EQ(vc.timeRemap.preservePitch, (tc.rate <= 4.0));
        EXPECT_EQ(ac.timeRemap.preservePitch, (tc.rate <= 4.0));
    }

    // All 7 coalesced steps undo in a SINGLE `stack.undo()` call!
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_FALSE(stack.canUndo());
    EXPECT_EQ(seq.tracks[0].clips[0].duration, (RationalTime{60, kRate30}));
    EXPECT_DOUBLE_EQ(seq.tracks[0].clips[0].timeRemap.rate, 1.0);

    // Free-track vs Magnetic-track behavior with a downstream clip + cross-clip transition!
    seq.tracks[0].clips.push_back(makeLinkedClip("v_c2", nullptr, 60, 60, 60)); // [60, 120)
    seq.tracks[2].clips.push_back(makeLinkedClip("v2_marker", nullptr, 90, 30, 0)); // syncLock marker on V2

    Transition tr;
    tr.id = TransitionId{"tr_cut"};
    tr.fromClipId = ClipId{"v_c1"};
    tr.toClipId = ClipId{"v_c2"};
    tr.duration = RationalTime{15, kRate30};
    tr.shaderId = "cutpro.transition.cross_dissolve";
    seq.tracks[0].transitions.push_back(tr);

    // A. Free track (`magnetic = false`): speeding up `v_c1` to `2.0x` ([0, 30)) leaves a [30, 60) gap,
    //    does NOT shift `v_c2` or `v2_marker`, and sanitizes/removes the broken cut transition!
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSpeedCommand>(seqId, ClipId{"v_c1"}, 2.0), proj));
    EXPECT_EQ(seq.tracks[0].clips[0].duration, (RationalTime{30, kRate30}));
    EXPECT_EQ(seq.tracks[0].clips[1].timelineStart, (RationalTime{60, kRate30}));
    EXPECT_EQ(seq.tracks[2].clips[0].timelineStart, (RationalTime{90, kRate30}));
    EXPECT_TRUE(seq.tracks[0].transitions.empty());
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(seq.tracks[0].transitions.size(), 1u);

    // B. Magnetic track (`magnetic = true`): speeding up `v_c1` to `2.0x` ripples `v_c2` left to 30f,
    //    shifts `v2_marker` on sync-locked V2 left by -30f (90 -> 60), AND keeps `tr_cut` valid!
    seq.tracks[0].magnetic = true;
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSpeedCommand>(seqId, ClipId{"v_c1"}, 2.0), proj));
    EXPECT_EQ(seq.tracks[0].clips[1].timelineStart, (RationalTime{30, kRate30}));
    EXPECT_EQ(seq.tracks[2].clips[0].timelineStart, (RationalTime{60, kRate30}));
    EXPECT_EQ(seq.tracks[0].transitions.size(), 1u);

    // Slowing `v_c1` to `0.5x` (120f) on Magnetic track ripples `v_c2` right to 120f and `v2_marker` to 150f!
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipSpeedCommand>(seqId, ClipId{"v_c1"}, 0.5), proj));
    EXPECT_EQ(seq.tracks[0].clips[0].duration, (RationalTime{120, kRate30}));
    EXPECT_EQ(seq.tracks[0].clips[1].timelineStart, (RationalTime{120, kRate30}));
    EXPECT_EQ(seq.tracks[2].clips[0].timelineStart, (RationalTime{150, kRate30}));
}

TEST(SpeedReverseAndFreezeCoreTest, ReverseMappingFreezeFrameCommandSilentAudioGapAndJsonRoundTrip) {
    Project proj = makeTwoTrackAvProject();
    const SequenceId seqId{"seq_1"};
    auto& seq = proj.sequences.at(seqId);

    // Linked A/V clip covering timeline [0, 60) with `sourceIn = 30` (source `[30..90)`)
    seq.tracks[0].clips.push_back(makeLinkedClip("v_main", "lg_av", 0, 60, 30));
    seq.tracks[1].clips.push_back(makeLinkedClip("a_main", "lg_av", 0, 60, 30));
    // Trailing clip on V2 at [60, 90) to verify sync-lock shift during freeze insertion
    seq.tracks[2].clips.push_back(makeLinkedClip("v2_tail", nullptr, 60, 30, 0));

    const Project initialBackup = proj;
    CommandStack stack;

    // 1. Reverse toggle on linked A/V clip
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipReverseCommand>(seqId, ClipId{"v_main"}, true), proj));
    const Clip& revV = seq.tracks[0].clips[0];
    const Clip& revA = seq.tracks[1].clips[0];
    EXPECT_TRUE(revV.timeRemap.reverse);
    EXPECT_TRUE(revA.timeRemap.reverse);
    // Reverse mapping: t=0 -> sourceEnd (90f), t=30 -> midpoint (60f), t=60 -> sourceIn (30f)
    EXPECT_EQ(revV.mapToSourceTime(RationalTime{0, kRate30}), (RationalTime{90, kRate30}));
    EXPECT_EQ(revV.mapToSourceTime(RationalTime{30, kRate30}), (RationalTime{60, kRate30}));
    EXPECT_EQ(revV.mapToSourceTime(RationalTime{60, kRate30}), (RationalTime{30, kRate30}));

    // Unreverse back to forward before testing interior freeze frame
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, initialBackup);

    // 2. Insert 3.0s (90 frames) Freeze Frame at interior playhead `t = 24f` (0.8s):
    //    `sourceIn = 30f` + `localOffset = 24f` => `frozenSourceTime == 54f`!
    InsertFreezeFrameOptions ffOpts;
    ffOpts.freezeClipId = ClipId{"v_freeze_hold"};
    auto ffCmd = std::make_unique<InsertFreezeFrameCommand>(
        seqId, ClipId{"v_main"}, RationalTime{24, kRate30}, RationalTime{90, kRate30}, ffOpts);
    ASSERT_TRUE(stack.execute(std::move(ffCmd), proj));

    // V1 now has 3 contiguous clips: `[0, 24)`, freeze `[24, 114)`, right half `[114, 150)`
    ASSERT_EQ(seq.tracks[0].clips.size(), 3u);
    EXPECT_EQ(seq.tracks[0].clips[0].timelineRange(),
              (TimeRange{RationalTime{0, kRate30}, RationalTime{24, kRate30}}));
    const Clip& freezeClip = seq.tracks[0].clips[1];
    EXPECT_EQ(freezeClip.id, ClipId{"v_freeze_hold"});
    EXPECT_TRUE(freezeClip.timeRemap.isFreezeFrame());
    EXPECT_EQ(freezeClip.timelineRange(),
              (TimeRange{RationalTime{24, kRate30}, RationalTime{90, kRate30}}));
    EXPECT_TRUE(freezeClip.audioSettings.muted);
    // Frozen source time is invariant across start, middle, and end of the 3.0s hold!
    EXPECT_EQ(freezeClip.mapToSourceTime(RationalTime{0, kRate30}), (RationalTime{54, kRate30}));
    EXPECT_EQ(freezeClip.mapToSourceTime(RationalTime{45, kRate30}), (RationalTime{54, kRate30}));
    EXPECT_EQ(freezeClip.mapToSourceTime(RationalTime{90, kRate30}), (RationalTime{54, kRate30}));

    // Right half of V1 starts at `114f` with `sourceIn = 54f` and duration `36f`
    EXPECT_EQ(seq.tracks[0].clips[2].timelineRange(),
              (TimeRange{RationalTime{114, kRate30}, RationalTime{36, kRate30}}));
    EXPECT_EQ(seq.tracks[0].clips[2].sourceIn, (RationalTime{54, kRate30}));

    // A1 has 2 clips with a clean 90-frame (`3.0s`) silent gap `[24, 114)`!
    ASSERT_EQ(seq.tracks[1].clips.size(), 2u);
    EXPECT_EQ(seq.tracks[1].clips[0].timelineRange(),
              (TimeRange{RationalTime{0, kRate30}, RationalTime{24, kRate30}}));
    EXPECT_EQ(seq.tracks[1].clips[1].timelineRange(),
              (TimeRange{RationalTime{114, kRate30}, RationalTime{36, kRate30}}));
    EXPECT_EQ(seq.tracks[1].clips[1].sourceIn, (RationalTime{54, kRate30}));

    // Sync-locked V2 trailing clip shifted cleanly from `60f` to `150f`
    EXPECT_EQ(seq.tracks[2].clips[0].timelineStart, (RationalTime{150, kRate30}));

    // Freeze clip also supports unbounded handles in `TransitionHandleValidator` & `trimClip`
    const Project postFreezeState = proj;

    // 3. Lossless JSON round-trip of `FreezeFrame` + `frozenSourceTime`
    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto roundTripRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(roundTripRes.hasValue()) << roundTripRes.error().message;
    EXPECT_EQ(roundTripRes.value(), postFreezeState);

    // 4. Single Undo (`Ctrl+Z`) restores exact pre-freeze `initialBackup` state; Redo restores `postFreezeState`!
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj, initialBackup);
    ASSERT_TRUE(stack.redo(proj));
    EXPECT_EQ(proj, postFreezeState);
}

} // namespace
