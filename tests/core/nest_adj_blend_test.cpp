#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/nesting_commands.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/math/blend_math.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

namespace cutpro::core {
namespace {

TEST(NestAdjBlendCoreTest, All26BlendModesFiniteClampedAndMatchKnownReferenceIdentities) {
    const auto modes = allBlendModes();
    ASSERT_EQ(modes.size(), 26U);
    EXPECT_EQ(BlendMode::LinearDodge, BlendMode::Add);

    const auto* linearDodgeAlias = findBlendModeById("linear_dodge");
    ASSERT_NE(linearDodgeAlias, nullptr);
    EXPECT_EQ(linearDodgeAlias->mode, BlendMode::Add);

    const std::vector<Vec3> samples = {
        {0.0f, 0.0f, 0.0f},
        {1.0f, 1.0f, 1.0f},
        {0.5f, 0.5f, 0.5f},
        {0.25f, 0.60f, 0.85f},
        {0.80f, 0.20f, 0.40f},
        {0.0f, 0.50f, 1.0f},
    };

    for (const BlendModeSpec& spec : modes) {
        ASSERT_NE(findBlendModeSpec(spec.mode), nullptr);
        ASSERT_NE(findBlendModeById(spec.id), nullptr);
        EXPECT_FALSE(spec.badgeLabel.empty());
        EXPECT_FALSE(spec.category.empty());

        for (const Vec3& s : samples) {
            for (const Vec3& d : samples) {
                const Vec3 out = evaluateBlendMode(spec.mode, s, d);
                EXPECT_TRUE(std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z))
                    << "Non-finite blend in mode " << spec.id;
                EXPECT_GE(out.x, 0.0f);
                EXPECT_LE(out.x, 1.0f);
                EXPECT_GE(out.y, 0.0f);
                EXPECT_LE(out.y, 1.0f);
                EXPECT_GE(out.z, 0.0f);
                EXPECT_LE(out.z, 1.0f);

                const ColorRGBA compHalf = compositePremultipliedBlend(
                    spec.mode,
                    ColorRGBA{s.x * 0.8f, s.y * 0.8f, s.z * 0.8f, 0.8f},
                    ColorRGBA{d.x * 0.6f, d.y * 0.6f, d.z * 0.6f, 0.6f},
                    0.5f);
                EXPECT_TRUE(std::isfinite(compHalf.r) && std::isfinite(compHalf.g) &&
                            std::isfinite(compHalf.b) && std::isfinite(compHalf.a));
                // as = 0.8 * 0.5 = 0.4, ab = 0.6 -> outA = 0.4 + 0.6 * 0.6 = 0.76
                EXPECT_NEAR(compHalf.a, 0.76f, 1e-5f);
            }
        }
    }

    // Spot-check exact W3C/Adobe formulas
    const Vec3 cs{0.4f, 0.8f, 0.2f};
    const Vec3 cb{0.5f, 0.25f, 0.6f};

    const Vec3 mult = evaluateBlendMode(BlendMode::Multiply, cs, cb);
    EXPECT_NEAR(mult.x, 0.20f, 1e-6f);
    EXPECT_NEAR(mult.y, 0.20f, 1e-6f);
    EXPECT_NEAR(mult.z, 0.12f, 1e-6f);

    const Vec3 scr = evaluateBlendMode(BlendMode::Screen, cs, cb);
    EXPECT_NEAR(scr.x, 0.70f, 1e-6f);
    EXPECT_NEAR(scr.y, 0.85f, 1e-6f);
    EXPECT_NEAR(scr.z, 0.68f, 1e-6f);

    const Vec3 linBurn = evaluateBlendMode(BlendMode::LinearBurn, cs, cb);
    EXPECT_NEAR(linBurn.x, 0.0f, 1e-6f);
    EXPECT_NEAR(linBurn.y, 0.05f, 1e-6f);
    EXPECT_NEAR(linBurn.z, 0.0f, 1e-6f);

    const Vec3 linDodge = evaluateBlendMode(BlendMode::LinearDodge, cs, cb);
    EXPECT_NEAR(linDodge.x, 0.90f, 1e-6f);
    EXPECT_NEAR(linDodge.y, 1.00f, 1e-6f);
    EXPECT_NEAR(linDodge.z, 0.80f, 1e-6f);

    const Vec3 sub = evaluateBlendMode(BlendMode::Subtract, cs, cb);
    EXPECT_NEAR(sub.x, 0.10f, 1e-6f);
    EXPECT_NEAR(sub.y, 0.00f, 1e-6f);
    EXPECT_NEAR(sub.z, 0.40f, 1e-6f);

    const Vec3 div = evaluateBlendMode(BlendMode::Divide, cs, cb);
    EXPECT_NEAR(div.x, 1.00f, 1e-6f); // min(1, 0.5 / 0.4)
    EXPECT_NEAR(div.y, 0.3125f, 1e-5f);
    EXPECT_NEAR(div.z, 1.00f, 1e-6f);

    // Component Luminosity: preserves destination chroma/hue while adopting source PDF luma
    const Vec3 lum = evaluateBlendMode(BlendMode::Luminosity, cs, cb);
    const float srcPdfLum = 0.30f * cs.x + 0.59f * cs.y + 0.11f * cs.z;
    const float outPdfLum = 0.30f * lum.x + 0.59f * lum.y + 0.11f * lum.z;
    EXPECT_NEAR(outPdfLum, srcPdfLum, 1e-4f);
}

TEST(NestAdjBlendCoreTest,
     NestClipsCommandRebasesSelectionPreservesTransitionsFiltersGradesKeyframesAndUndoRedo) {
    Project proj;
    Sequence mainSeq;
    mainSeq.id = SequenceId{"seq_main"};
    mainSeq.name = "Main";
    mainSeq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Clip c0;
    c0.id = ClipId{"c0"};
    c0.name = "Intro";
    c0.source = SolidColorSource{ColorRGBA{0.1f, 0.2f, 0.3f, 1.0f}};
    c0.timelineStart = RationalTime{0, kRate30};
    c0.duration = RationalTime{60, kRate30}; // [0s .. 2s)

    Clip c1;
    c1.id = ClipId{"c1"};
    c1.name = "Shot A";
    c1.source = SolidColorSource{ColorRGBA{0.8f, 0.2f, 0.1f, 1.0f}};
    c1.timelineStart = RationalTime{60, kRate30}; // [2s .. 4s)
    c1.duration = RationalTime{60, kRate30};
    c1.linkGroupId = LinkGroupId{"lg_1"};
    c1.blendMode = BlendMode::Screen;
    c1.colorGrade.enabled = true;
    c1.colorGrade.basic.exposure = 0.75f;
    FilterPresetCatalog::setOrUpdateClipFilter(c1, "teal_orange", 0.8f, true);
    c1.opacity.setKeyframes({
        Keyframe<float>{RationalTime{0, kRate30}, 0.4f, InterpolationMode::Linear},
        Keyframe<float>{RationalTime{30, kRate30}, 1.0f, InterpolationMode::Linear},
    });

    Clip c2;
    c2.id = ClipId{"c2"};
    c2.name = "Shot B";
    c2.source = SolidColorSource{ColorRGBA{0.1f, 0.8f, 0.3f, 1.0f}};
    c2.timelineStart = RationalTime{120, kRate30}; // [4s .. 6s)
    c2.duration = RationalTime{60, kRate30};

    Transition tr12;
    tr12.id = TransitionId{"tr_12"};
    tr12.fromClipId = c1.id;
    tr12.toClipId = c2.id;
    tr12.shaderId = "cross_dissolve";
    tr12.duration = RationalTime{15, kRate30};

    v1.clips = {c0, c1, c2};
    v1.transitions = {tr12};

    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "A1";
    a1.type = TrackType::Audio;
    Clip aClip1;
    aClip1.id = ClipId{"a1_c1"};
    aClip1.name = "Shot A Audio";
    aClip1.source = MediaClipSource{AssetId{"asset_aud"}};
    aClip1.timelineStart = RationalTime{60, kRate30};
    aClip1.duration = RationalTime{60, kRate30};
    aClip1.linkGroupId = LinkGroupId{"lg_1"};
    a1.clips = {aClip1};

    mainSeq.tracks = {v1, a1};
    proj.activeSequenceId = mainSeq.id;
    proj.sequences.emplace(mainSeq.id, mainSeq);

    const Project baseline = proj;
    CommandStack stack;

    SequenceId nestedSeqId;
    ClipId nestedVidClipId;
    NestClipsOptions opts;
    opts.nestedSequenceName = "Compound Montage";
    opts.includeLinkedClips = true;

    // Pass only `{c1, c2}` -> `a1_c1` is pulled in automatically via `LinkGroupId{"lg_1"}`!
    ASSERT_TRUE(stack
                    .execute(std::make_unique<NestClipsIntoSequenceCommand>(
                                 SequenceId{"seq_main"},
                                 std::vector<ClipId>{ClipId{"c1"}, ClipId{"c2"}},
                                 opts,
                                 &nestedSeqId,
                                 &nestedVidClipId),
                             proj)
                    .hasValue());

    ASSERT_FALSE(nestedSeqId.empty());
    ASSERT_TRUE(proj.sequences.contains(nestedSeqId));
    EXPECT_TRUE(isSequenceReferencedInProject(proj, nestedSeqId));

    // Parent sequence now has `[c0 (0..60), vNest (60..180)]` on V1 and `[aNest (60..180)]` on A1
    const Sequence& updatedMain = proj.sequences.at(SequenceId{"seq_main"});
    ASSERT_EQ(updatedMain.tracks[0].clips.size(), 2U);
    EXPECT_EQ(updatedMain.tracks[0].clips[0].id, ClipId{"c0"});
    const Clip& vNest = updatedMain.tracks[0].clips[1];
    EXPECT_EQ(vNest.id, nestedVidClipId);
    EXPECT_EQ(vNest.timelineStart, (RationalTime{60, kRate30}));
    EXPECT_EQ(vNest.duration, (RationalTime{120, kRate30}));
    ASSERT_TRUE(std::holds_alternative<SequenceClipSource>(vNest.source));
    EXPECT_EQ(std::get<SequenceClipSource>(vNest.source).sequenceId, nestedSeqId);
    EXPECT_TRUE(vNest.linkGroupId.has_value());

    ASSERT_EQ(updatedMain.tracks[1].clips.size(), 1U);
    EXPECT_EQ(updatedMain.tracks[1].clips[0].linkGroupId, vNest.linkGroupId);

    // Child sequence has `c1` rebased to `[0..60)`, `c2` rebased to `[60..120)`, and `tr_12` intact!
    const Sequence& child = proj.sequences.at(nestedSeqId);
    ASSERT_EQ(child.tracks.size(), 2U);
    ASSERT_EQ(child.tracks[0].clips.size(), 2U);
    EXPECT_EQ(child.tracks[0].clips[0].timelineStart, (RationalTime{0, kRate30}));
    EXPECT_EQ(child.tracks[0].clips[1].timelineStart, (RationalTime{60, kRate30}));
    EXPECT_EQ(child.tracks[0].clips[0].blendMode, BlendMode::Screen);
    EXPECT_FLOAT_EQ(child.tracks[0].clips[0].colorGrade.basic.exposure, 0.75f);
    EXPECT_TRUE(FilterPresetCatalog::evaluateClipFilter(
                    child.tracks[0].clips[0], RationalTime{0, kRate30})
                    .has_value());
    EXPECT_EQ(child.tracks[0].clips[0].opacity.keyframes().size(), 2U);
    ASSERT_EQ(child.tracks[0].transitions.size(), 1U);
    EXPECT_EQ(child.tracks[0].transitions[0].id, TransitionId{"tr_12"});

    const Project afterNest = proj;

    // Single-step Undo restores exact baseline `Project`, Redo reproduces exact nested `Project`!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, baseline);

    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_EQ(proj, afterNest);
}

TEST(NestAdjBlendCoreTest, SequenceDagCycleRejectionAndDeleteSequenceDanglingReferenceGuard) {
    Project proj;

    Sequence seqA;
    seqA.id = SequenceId{"seq_a"};
    seqA.name = "Seq A";
    Track va;
    va.id = TrackId{"va"};
    va.type = TrackType::Video;
    seqA.tracks.push_back(va);

    Sequence seqB;
    seqB.id = SequenceId{"seq_b"};
    seqB.name = "Seq B";
    Track vb;
    vb.id = TrackId{"vb"};
    vb.type = TrackType::Video;
    seqB.tracks.push_back(vb);

    proj.activeSequenceId = seqA.id;
    proj.sequences.emplace(seqA.id, seqA);
    proj.sequences.emplace(seqB.id, seqB);

    // 1. Direct self-nesting `A -> A` is rejected with `CycleDetected`
    Clip selfNest;
    selfNest.id = ClipId{"c_self"};
    selfNest.source = SequenceClipSource{SequenceId{"seq_a"}};
    selfNest.timelineStart = RationalTime{0, kRate30};
    selfNest.duration = RationalTime{30, kRate30};
    const auto selfRes = overwriteClip(proj, SequenceId{"seq_a"}, TrackId{"va"}, selfNest);
    ASSERT_FALSE(selfRes.hasValue());
    EXPECT_EQ(selfRes.error().code, ErrorCode::CycleDetected);

    // 2. Valid `A -> B` succeeds; indirect cycle `B -> A` is rejected with `CycleDetected`!
    Clip aRefB;
    aRefB.id = ClipId{"c_ab"};
    aRefB.source = SequenceClipSource{SequenceId{"seq_b"}};
    aRefB.timelineStart = RationalTime{0, kRate30};
    aRefB.duration = RationalTime{30, kRate30};
    ASSERT_TRUE(overwriteClip(proj, SequenceId{"seq_a"}, TrackId{"va"}, aRefB).hasValue());

    Clip bRefA;
    bRefA.id = ClipId{"c_ba"};
    bRefA.source = SequenceClipSource{SequenceId{"seq_a"}};
    bRefA.timelineStart = RationalTime{0, kRate30};
    bRefA.duration = RationalTime{30, kRate30};
    const auto cycleRes = overwriteClip(proj, SequenceId{"seq_b"}, TrackId{"vb"}, bRefA);
    ASSERT_FALSE(cycleRes.hasValue());
    EXPECT_EQ(cycleRes.error().code, ErrorCode::CycleDetected);

    // 3. `DeleteSequenceCommand` refuses deleting `seq_b` while referenced by `seq_a`!
    CommandStack stack;
    const auto blockedDel =
        stack.execute(std::make_unique<DeleteSequenceCommand>(SequenceId{"seq_b"}), proj);
    ASSERT_FALSE(blockedDel.hasValue());
    EXPECT_EQ(blockedDel.error().code, ErrorCode::InvalidState);
    EXPECT_TRUE(proj.sequences.contains(SequenceId{"seq_b"}));

    // Remove the `SequenceClipSource` reference -> now `DeleteSequenceCommand` succeeds + Undo/Redo!
    ASSERT_TRUE(deleteClip(proj, SequenceId{"seq_a"}, ClipId{"c_ab"}).hasValue());
    ASSERT_TRUE(
        stack.execute(std::make_unique<DeleteSequenceCommand>(SequenceId{"seq_b"}), proj)
            .hasValue());
    EXPECT_FALSE(proj.sequences.contains(SequenceId{"seq_b"}));

    // Cannot delete the last remaining sequence (`seq_a`)
    EXPECT_FALSE(
        stack.execute(std::make_unique<DeleteSequenceCommand>(SequenceId{"seq_a"}), proj)
            .hasValue());

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_TRUE(proj.sequences.contains(SequenceId{"seq_b"}));
}

TEST(NestAdjBlendCoreTest,
     InsertAdjustmentLayerPlacesAbovePrimaryTrackAndRoundTripsJsonAcrossAll26BlendModes) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_adj"};
    seq.name = "Adj Test";
    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;
    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "A1";
    a1.type = TrackType::Audio;
    seq.tracks = {v1, a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const Project before = proj;
    CommandStack stack;
    ClipId adjId;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<InsertAdjustmentLayerCommand>(
                                 seq.id,
                                 RationalTime{15, kRate30},
                                 RationalTime{90, kRate30},
                                 InsertAdjustmentLayerOptions{},
                                 &adjId),
                             proj)
                    .hasValue());

    // `v1` stays at index 0, newly created overlay `v_adj_1` is inserted at index 1 BEFORE `a1`!
    const Sequence& afterSeq = proj.sequences.at(seq.id);
    ASSERT_EQ(afterSeq.tracks.size(), 3U);
    EXPECT_EQ(afterSeq.tracks[0].id, TrackId{"v1"});
    EXPECT_EQ(afterSeq.tracks[1].type, TrackType::Video);
    EXPECT_EQ(afterSeq.tracks[2].id, TrackId{"a1"});
    ASSERT_EQ(afterSeq.tracks[1].clips.size(), 1U);
    EXPECT_EQ(afterSeq.tracks[1].clips[0].id, adjId);
    EXPECT_TRUE(
        std::holds_alternative<AdjustmentLayerSource>(afterSeq.tracks[1].clips[0].source));

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, before);
    ASSERT_TRUE(stack.redo(proj).hasValue());

    // Add 26 clips exercising every `BlendMode` enum value and round-trip JSON!
    Sequence& mutSeq = proj.sequences.at(seq.id);
    std::int64_t startFrame = 0;
    for (const BlendModeSpec& spec : allBlendModes()) {
        Clip c;
        c.id = ClipId{"bm_" + std::string(spec.id)};
        c.name = std::string(spec.displayName);
        c.source = SolidColorSource{ColorRGBA{0.5f, 0.4f, 0.3f, 1.0f}};
        c.timelineStart = RationalTime{startFrame, kRate30};
        c.duration = RationalTime{10, kRate30};
        c.blendMode = spec.mode;
        mutSeq.tracks[0].clips.push_back(std::move(c));
        startFrame += 10;
    }

    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto loaded = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded.value(), proj);
}

} // namespace
} // namespace cutpro::core
