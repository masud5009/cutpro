#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/time_remap.h>

#include <gtest/gtest.h>

#include <cmath>

namespace {

using cutpro::core::AnimatableProperty;
using cutpro::core::BezierPath;
using cutpro::core::BezierVertex;
using cutpro::core::Clip;
using cutpro::core::ClipId;
using cutpro::core::ErrorCode;
using cutpro::core::InterpolationMode;
using cutpro::core::Keyframe;
using cutpro::core::Project;
using cutpro::core::Rational;
using cutpro::core::RationalTime;
using cutpro::core::Sequence;
using cutpro::core::SequenceClipSource;
using cutpro::core::SequenceId;
using cutpro::core::TangentMode;
using cutpro::core::TimeRemap;
using cutpro::core::TimeRemapMode;
using cutpro::core::Track;
using cutpro::core::TrackId;
using cutpro::core::Vec2;

TEST(AnimatablePropertyTest, StaticHoldLinearBezierAndTangentModes) {
    const Rational fps{30, 1};

    // 1. Static fast-path
    AnimatableProperty<float> opacity{0.75f};
    EXPECT_FALSE(opacity.isAnimated());
    EXPECT_FLOAT_EQ(opacity.evaluate(RationalTime{100, fps}), 0.75f);

    // 2. Hold -> Linear -> Bezier segments + boundary clamping
    opacity.upsertKeyframe(Keyframe<float>{
        RationalTime{10, fps}, 0.0f, InterpolationMode::Hold, TangentMode::Broken});
    opacity.upsertKeyframe(Keyframe<float>{
        RationalTime{20, fps}, 0.2f, InterpolationMode::Linear, TangentMode::Broken});
    opacity.upsertKeyframe(Keyframe<float>{
        RationalTime{50, fps},
        0.8f,
        InterpolationMode::Bezier,
        TangentMode::Broken,
        Vec2{-0.3f, 0.0f},
        Vec2{0.5f, 0.0f}});
    opacity.upsertKeyframe(Keyframe<float>{
        RationalTime{80, fps},
        1.0f,
        InterpolationMode::Linear,
        TangentMode::Broken,
        Vec2{-0.5f, 0.0f},
        Vec2{0.3f, 0.0f}});

    EXPECT_TRUE(opacity.isAnimated());
    EXPECT_FLOAT_EQ(opacity.evaluate(RationalTime{0, fps}), 0.0f);   // Clamped left
    EXPECT_FLOAT_EQ(opacity.evaluate(RationalTime{19, fps}), 0.0f);  // Hold segment
    EXPECT_NEAR(opacity.evaluate(RationalTime{35, fps}), 0.5f, 1e-5f); // Linear midpoint
    EXPECT_NEAR(opacity.evaluate(RationalTime{65, fps}), 0.9f, 1e-4f); // Symmetric Bezier midpoint
    EXPECT_FLOAT_EQ(opacity.evaluate(RationalTime{120, fps}), 1.0f); // Clamped right

    // 3. Aligned tangent mode enforces collinearity while preserving opposite handle length
    AnimatableProperty<float> alignedProp{0.0f};
    alignedProp.upsertKeyframe(Keyframe<float>{
        RationalTime{0, fps},
        10.0f,
        InterpolationMode::Bezier,
        TangentMode::Aligned,
        Vec2{-2.0f, 0.0f},
        Vec2{1.0f, 0.0f}});
    alignedProp.setKeyframeTangents(0, Vec2{-2.0f, 0.0f}, Vec2{3.0f, 4.0f}, /*editedOutHandle=*/true);
    const auto& kf0 = alignedProp.keyframes().front();
    // outTangent = (3, 4) length 5; inTangent had length 2 -> should become (-1.2, -1.6)
    EXPECT_NEAR(kf0.inTangent.x, -1.2f, 1e-4f);
    EXPECT_NEAR(kf0.inTangent.y, -1.6f, 1e-4f);

    // 4. Smooth tangent mode auto-flattens local extrema
    AnimatableProperty<float> smoothProp{0.0f};
    smoothProp.upsertKeyframe(
        Keyframe<float>{RationalTime{0, fps}, 0.0f, InterpolationMode::Bezier, TangentMode::Smooth});
    smoothProp.upsertKeyframe(
        Keyframe<float>{RationalTime{30, fps}, 10.0f, InterpolationMode::Bezier, TangentMode::Smooth});
    smoothProp.upsertKeyframe(
        Keyframe<float>{RationalTime{60, fps}, 2.0f, InterpolationMode::Bezier, TangentMode::Smooth});
    smoothProp.recomputeSmoothTangents();
    EXPECT_FLOAT_EQ(smoothProp.keyframes()[1].inTangent.y, 0.0f);
    EXPECT_FLOAT_EQ(smoothProp.keyframes()[1].outTangent.y, 0.0f);

    // 5. BezierPath shape animation
    BezierPath pA{{{BezierVertex{Vec2{0.0f, 0.0f}, {}, {}}}, {BezierVertex{Vec2{1.0f, 0.0f}, {}, {}}}}, true};
    BezierPath pB{{{BezierVertex{Vec2{0.0f, 1.0f}, {}, {}}}, {BezierVertex{Vec2{1.0f, 1.0f}, {}, {}}}}, true};
    AnimatableProperty<BezierPath> maskAnim{pA};
    maskAnim.upsertKeyframe(Keyframe<BezierPath>{RationalTime{0, fps}, pA, InterpolationMode::Linear});
    maskAnim.upsertKeyframe(Keyframe<BezierPath>{RationalTime{30, fps}, pB, InterpolationMode::Linear});
    const BezierPath midPath = maskAnim.evaluate(RationalTime{15, fps});
    ASSERT_EQ(midPath.vertices.size(), 2u);
    EXPECT_NEAR(midPath.vertices[0].position.y, 0.5f, 1e-5f);
}

TEST(TimeRemapTest, ConstantForwardReverseSlowMoAndPiecewiseSpeedRamp) {
    const Rational fps{60, 1};

    // Constant 0.5x slow-mo with sourceIn = 10s (600 frames), clip duration = 4s (240 frames) -> covers [600..720]
    Clip slowClip;
    slowClip.id = ClipId{"clip_slow"};
    slowClip.sourceIn = RationalTime{600, fps};
    slowClip.duration = RationalTime{240, fps};
    slowClip.timeRemap.mode = TimeRemapMode::Constant;
    slowClip.timeRemap.rate = 0.5;
    slowClip.timeRemap.reverse = false;

    EXPECT_EQ(slowClip.mapToSourceTime(RationalTime{0, fps}), RationalTime(600, fps));
    EXPECT_EQ(slowClip.mapToSourceTime(RationalTime{120, fps}), RationalTime(660, fps));
    EXPECT_EQ(slowClip.mapToSourceTime(RationalTime{240, fps}), RationalTime(720, fps));

    // Constant 2.0x reverse: clip duration = 2s (120 frames), sourceIn = 60 frames -> covers 240 source frames [300 -> 60]
    Clip revFastClip = slowClip;
    revFastClip.sourceIn = RationalTime{60, fps};
    revFastClip.duration = RationalTime{120, fps};
    revFastClip.timeRemap.rate = 2.0;
    revFastClip.timeRemap.reverse = true;

    EXPECT_EQ(revFastClip.mapToSourceTime(RationalTime{0, fps}), RationalTime(300, fps));
    EXPECT_EQ(revFastClip.mapToSourceTime(RationalTime{30, fps}), RationalTime(240, fps));
    EXPECT_EQ(revFastClip.mapToSourceTime(RationalTime{120, fps}), RationalTime(60, fps));

    // Piecewise Bezier speed ramp: 0s->0s, 1s->0.5s (slow-mo), 2s->3.5s (3x ramp!)
    TimeRemap ramp;
    ramp.mode = TimeRemapMode::SpeedRampCurve;
    ramp.speedRampOffsetSeconds.upsertKeyframe(Keyframe<double>{
        RationalTime{0, fps}, 0.0, InterpolationMode::Bezier, TangentMode::Broken, Vec2{-0.3f, 0.0f}, Vec2{0.33f, 0.0f}});
    ramp.speedRampOffsetSeconds.upsertKeyframe(Keyframe<double>{
        RationalTime{60, fps}, 0.5, InterpolationMode::Bezier, TangentMode::Broken, Vec2{-0.33f, 0.0f}, Vec2{0.33f, 0.5f}});
    ramp.speedRampOffsetSeconds.upsertKeyframe(Keyframe<double>{
        RationalTime{120, fps}, 3.5, InterpolationMode::Linear, TangentMode::Broken, Vec2{-0.33f, -1.0f}, Vec2{0.33f, 0.0f}});

    EXPECT_EQ(ramp.mapToSourceTime(RationalTime{0, fps}), RationalTime(0, fps));
    EXPECT_EQ(ramp.mapToSourceTime(RationalTime{60, fps}), RationalTime(30, fps));  // 0.5s * 60 = 30
    EXPECT_EQ(ramp.mapToSourceTime(RationalTime{120, fps}), RationalTime(210, fps)); // 3.5s * 60 = 210
    const RationalTime midFast = ramp.mapToSourceTime(RationalTime{90, fps});
    EXPECT_GT(midFast, RationalTime(30, fps));
    EXPECT_LT(midFast, RationalTime(210, fps));
}

TEST(NestedSequenceDagTest, DetectsSelfTwoNodeAndThreeNodeCyclesWhileAllowingDiamondDag) {
    Project proj;

    auto addSeq = [&](const char* idStr) {
        Sequence seq;
        seq.id = SequenceId{idStr};
        seq.name = idStr;
        Track v1;
        v1.id = TrackId{"v1"};
        seq.tracks.push_back(v1);
        proj.sequences.emplace(seq.id, seq);
    };

    auto nestSeq = [&](const char* hostId, const char* childId, const char* clipId) {
        Clip c;
        c.id = ClipId{clipId};
        c.source = SequenceClipSource{SequenceId{childId}};
        proj.sequences.at(SequenceId{hostId}).tracks[0].clips.push_back(c);
    };

    addSeq("root");
    addSeq("branch_a");
    addSeq("branch_b");
    addSeq("shared_leaf");

    // Diamond DAG: root -> branch_a -> shared_leaf AND root -> branch_b -> shared_leaf
    nestSeq("root", "branch_a", "c1");
    nestSeq("root", "branch_b", "c2");
    nestSeq("branch_a", "shared_leaf", "c3");
    nestSeq("branch_b", "shared_leaf", "c4");

    EXPECT_TRUE(proj.validateSequenceGraph().hasValue());

    // Self-cycle check
    EXPECT_TRUE(proj.wouldCreateCycle(SequenceId{"root"}, SequenceId{"root"}));
    // 2-node cycle check (branch_a -> root when root -> branch_a)
    EXPECT_TRUE(proj.wouldCreateCycle(SequenceId{"branch_a"}, SequenceId{"root"}));
    // 3-node indirect cycle check (shared_leaf -> root when root -> branch_a -> shared_leaf)
    EXPECT_TRUE(proj.wouldCreateCycle(SequenceId{"shared_leaf"}, SequenceId{"root"}));
    // Valid non-cycle check
    EXPECT_FALSE(proj.wouldCreateCycle(SequenceId{"root"}, SequenceId{"shared_leaf"}));

    // Introduce actual 3-node cycle: shared_leaf -> root
    nestSeq("shared_leaf", "root", "c_cycle");
    const auto invalidGraph = proj.validateSequenceGraph();
    ASSERT_FALSE(invalidGraph.hasValue());
    EXPECT_EQ(invalidGraph.error().code, ErrorCode::CycleDetected);
}

} // namespace
