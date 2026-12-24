#include <cutpro/core/commands/clip_animation_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/math/clip_animation_evaluator.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/clip_animation.h>
#include <cutpro/core/model/keyframe_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace cutpro::core {
namespace {

TEST(ClipAnimationAnd3DTest, UniversalAnimationCatalogAndSpringBouncePhysics) {
    const auto& inOutSpecs = ClipAnimationEvaluator::inOutPresets();
    const auto& comboSpecs = ClipAnimationEvaluator::comboPresets();
    EXPECT_EQ(inOutSpecs.size(), 19U);
    EXPECT_EQ(comboSpecs.size(), 14U);

    for (const auto& spec : inOutSpecs) {
        const char* s = ClipAnimationEvaluator::toString(spec.type);
        const auto parsed = ClipAnimationEvaluator::parseInOutType(s);
        ASSERT_TRUE(parsed.has_value()) << spec.id;
        EXPECT_EQ(*parsed, spec.type);
    }
    for (const auto& spec : comboSpecs) {
        const char* s = ClipAnimationEvaluator::toString(spec.type);
        const auto parsed = ClipAnimationEvaluator::parseComboType(s);
        ASSERT_TRUE(parsed.has_value()) << spec.id;
        EXPECT_EQ(*parsed, spec.type);
    }

    // Verify under-damped spring curve `s(0) = 0`, overshoots `> 1.0`, settles `s(1) = 1.0`
    EXPECT_FLOAT_EQ(ClipAnimationEvaluator::evaluateSpringBounce01(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(ClipAnimationEvaluator::evaluateSpringBounce01(1.0f), 1.0f);
    float maxSpring = 0.0f;
    for (int i = 1; i < 100; ++i) {
        maxSpring = std::max(
            maxSpring, ClipAnimationEvaluator::evaluateSpringBounce01(static_cast<float>(i) * 0.01f));
    }
    EXPECT_GT(maxSpring, 1.06f);

    // Evaluate `BounceIn` + `BounceOut` on a 3.0s clip
    ClipAnimationSettings bounceSettings;
    bounceSettings.inAnimation.type = ClipInOutAnimationType::BounceIn;
    bounceSettings.inAnimation.duration = RationalTime{30, kRate30}; // 1.0s
    bounceSettings.outAnimation.type = ClipInOutAnimationType::BounceOut;
    bounceSettings.outAnimation.duration = RationalTime{30, kRate30}; // 1.0s
    const RationalTime clipDur{90, kRate30};

    const auto atStart = ClipAnimationEvaluator::evaluateSettings(
        bounceSettings, RationalTime{0, kRate30}, clipDur);
    EXPECT_LT(atStart.scaleMultiplier, 0.30f);
    EXPECT_LT(atStart.opacityMultiplier, 0.05f);

    float maxBounceInScale = 0.0f;
    for (int f = 1; f < 30; ++f) {
        const auto ev = ClipAnimationEvaluator::evaluateSettings(
            bounceSettings, RationalTime{f, kRate30}, clipDur);
        maxBounceInScale = std::max(maxBounceInScale, ev.scaleMultiplier);
    }
    EXPECT_GT(maxBounceInScale, 1.03f); // Genuine spring overshoot above 1.0x!

    const auto atMid = ClipAnimationEvaluator::evaluateSettings(
        bounceSettings, RationalTime{45, kRate30}, clipDur);
    EXPECT_TRUE(atMid.isIdentity());

    const auto atEnd = ClipAnimationEvaluator::evaluateSettings(
        bounceSettings, RationalTime{89, kRate30}, clipDur);
    EXPECT_LT(atEnd.opacityMultiplier, 0.25f);
    EXPECT_LT(atEnd.scaleMultiplier, 0.55f);

    // Evaluate Camera Movement & 3D Zoom presets for determinism & non-identity motion
    for (const ClipComboAnimationType comboType : {ClipComboAnimationType::BounceLoop,
                                                   ClipComboAnimationType::CameraSway,
                                                   ClipComboAnimationType::WhipPanPulse,
                                                   ClipComboAnimationType::CrashZoom,
                                                   ClipComboAnimationType::DollyZoom,
                                                   ClipComboAnimationType::TiltRollDrift,
                                                   ClipComboAnimationType::Spin3D,
                                                   ClipComboAnimationType::KenBurnsSlow,
                                                   ClipComboAnimationType::Zoom3DIn,
                                                   ClipComboAnimationType::Zoom3DOut}) {
        ClipAnimationSettings cs;
        cs.comboAnimation.type = comboType;
        cs.comboAnimation.cycleDuration = RationalTime{36, kRate30};
        cs.comboAnimation.intensity = 1.0f;

        const auto evA =
            ClipAnimationEvaluator::evaluateSettings(cs, RationalTime{7, kRate30}, clipDur);
        const auto evB =
            ClipAnimationEvaluator::evaluateSettings(cs, RationalTime{7, kRate30}, clipDur);
        EXPECT_FLOAT_EQ(evA.offsetX, evB.offsetX);
        EXPECT_FLOAT_EQ(evA.scaleMultiplier, evB.scaleMultiplier);
        EXPECT_FLOAT_EQ(evA.rotateXDeltaDeg, evB.rotateXDeltaDeg);
        EXPECT_FLOAT_EQ(evA.rotateYDeltaDeg, evB.rotateYDeltaDeg);
        EXPECT_FALSE(evA.isIdentity()) << ClipAnimationEvaluator::toString(comboType);

        if (comboType == ClipComboAnimationType::Zoom3DIn ||
            comboType == ClipComboAnimationType::Zoom3DOut) {
            EXPECT_TRUE(evA.isZoom3DPreset);
        }
    }

    // Legacy `TextClipSource::inAnimation = Typewriter` fallback when `clip.animation` is default
    Clip textClip;
    textClip.id = ClipId{"c_txt"};
    textClip.duration = RationalTime{60, kRate30};
    TextClipSource ts;
    ts.text = "CutPro Studio";
    ts.inAnimation.type = TextInOutAnimationType::Typewriter;
    ts.inAnimation.duration = RationalTime{30, kRate30};
    textClip.source = ts;

    const auto twQuarter =
        ClipAnimationEvaluator::evaluateForClip(textClip, RationalTime{15, kRate30});
    EXPECT_NEAR(twQuarter.visibleCharRatio, 0.5f, 0.02f);
    const auto twDone =
        ClipAnimationEvaluator::evaluateForClip(textClip, RationalTime{40, kRate30});
    EXPECT_FLOAT_EQ(twDone.visibleCharRatio, 1.0f);
}

TEST(ClipAnimationAnd3DTest, Transform3DPerspectiveAndClipAnimationJsonRoundTripAndBackwardCompat) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    Clip defaultClip;
    defaultClip.id = ClipId{"c_default"};
    defaultClip.source = SolidColorSource{};
    defaultClip.duration = RationalTime{60, kRate30};
    v1.clips.push_back(defaultClip);

    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // Default clip omits optional 3D & universal animation keys to keep JSON compact
    const auto compactJsonRes = serializeProjectToJson(proj, -1);
    ASSERT_TRUE(compactJsonRes.hasValue()) << compactJsonRes.error().message;
    EXPECT_EQ(compactJsonRes.value().find("rotateXDegrees"), std::string::npos);
    EXPECT_EQ(compactJsonRes.value().find("perspectiveStrength"), std::string::npos);
    EXPECT_EQ(compactJsonRes.value().find("\"comboAnimation\""), std::string::npos);

    // Legacy JSON loads cleanly with safe defaults
    const auto loadedDefault = deserializeProjectFromJson(compactJsonRes.value());
    ASSERT_TRUE(loadedDefault.hasValue()) << loadedDefault.error().message;
    const Clip& reDefault = loadedDefault.value().sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_TRUE(reDefault.animation.isIdentity());
    EXPECT_FLOAT_EQ(reDefault.transform.perspectiveStrength, 1.0f);
    EXPECT_FALSE(reDefault.transform.has3DPerspective(RationalTime{0, kRate30}));

    // Populate universal animation + keyframed 3D perspective and verify lossless round-trip
    Clip& rich = proj.sequences.at(seq.id).tracks[0].clips[0];
    rich.animation.inAnimation.type = ClipInOutAnimationType::Flip3D;
    rich.animation.inAnimation.duration = RationalTime{20, kRate30};
    rich.animation.inAnimation.intensity = 0.85f;
    rich.animation.outAnimation.type = ClipInOutAnimationType::ZoomOut;
    rich.animation.outAnimation.duration = RationalTime{15, kRate30};
    rich.animation.outAnimation.intensity = 0.70f;
    rich.animation.comboAnimation.type = ClipComboAnimationType::CameraSway;
    rich.animation.comboAnimation.cycleDuration = RationalTime{48, kRate30};
    rich.animation.comboAnimation.intensity = 0.65f;

    rich.transform.perspectiveStrength = 1.45f;
    setChannelValueAtTime(rich, KeyframeChannelId::RotateXDegrees, RationalTime{0, kRate30}, 12.5f);
    (void)toggleChannelKeyframeAtTime(
        rich, KeyframeChannelId::RotateYDegrees, RationalTime{0, kRate30});
    setChannelValueAtTime(
        rich, KeyframeChannelId::RotateYDegrees, RationalTime{30, kRate30}, -28.0f);
    setChannelValueAtTime(rich, KeyframeChannelId::ZDepthOffset, RationalTime{0, kRate30}, -0.22f);

    const auto richJsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(richJsonRes.hasValue()) << richJsonRes.error().message;
    const auto richLoadedRes = deserializeProjectFromJson(richJsonRes.value());
    ASSERT_TRUE(richLoadedRes.hasValue()) << richLoadedRes.error().message;

    const Clip& restored = richLoadedRes.value().sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_EQ(restored.animation, rich.animation);
    EXPECT_FLOAT_EQ(restored.transform.perspectiveStrength, 1.45f);
    EXPECT_FLOAT_EQ(
        evaluateChannelValue(restored, KeyframeChannelId::RotateXDegrees, RationalTime{0, kRate30}),
        12.5f);
    EXPECT_FLOAT_EQ(
        evaluateChannelValue(restored, KeyframeChannelId::RotateYDegrees, RationalTime{30, kRate30}),
        -28.0f);
    EXPECT_FLOAT_EQ(
        evaluateChannelValue(restored, KeyframeChannelId::ZDepthOffset, RationalTime{0, kRate30}),
        -0.22f);
}

TEST(ClipAnimationAnd3DTest,
     CustomSpatialMotionPathWaypointsCurveSamplingAndCoalescedUndo) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_mpath"};
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    Clip clip;
    clip.id = ClipId{"c_path"};
    clip.source = SolidColorSource{};
    clip.duration = RationalTime{60, kRate30};

    const Vec2 p0{-0.35f, -0.20f};
    const Vec2 p1{0.05f, 0.28f};
    const Vec2 p2{0.40f, -0.12f};

    (void)upsertChannelKeyframe(
        clip,
        KeyframeChannelId::PositionX,
        Keyframe<float>{RationalTime{0, kRate30}, p0.x, InterpolationMode::Bezier, TangentMode::Smooth});
    (void)upsertChannelKeyframe(
        clip,
        KeyframeChannelId::PositionY,
        Keyframe<float>{RationalTime{0, kRate30}, p0.y, InterpolationMode::Bezier, TangentMode::Smooth});

    (void)upsertChannelKeyframe(
        clip,
        KeyframeChannelId::PositionX,
        Keyframe<float>{RationalTime{30, kRate30}, p1.x, InterpolationMode::Bezier, TangentMode::Smooth});
    (void)upsertChannelKeyframe(
        clip,
        KeyframeChannelId::PositionY,
        Keyframe<float>{RationalTime{30, kRate30}, p1.y, InterpolationMode::Bezier, TangentMode::Smooth});

    (void)upsertChannelKeyframe(
        clip,
        KeyframeChannelId::PositionX,
        Keyframe<float>{RationalTime{60, kRate30}, p2.x, InterpolationMode::Bezier, TangentMode::Smooth});
    (void)upsertChannelKeyframe(
        clip,
        KeyframeChannelId::PositionY,
        Keyframe<float>{RationalTime{60, kRate30}, p2.y, InterpolationMode::Bezier, TangentMode::Smooth});

    const auto waypoints = collectMotionPathWaypoints(clip);
    ASSERT_EQ(waypoints.size(), 3U);
    EXPECT_NEAR(waypoints[0].position.x, p0.x, 1e-5f);
    EXPECT_NEAR(waypoints[1].position.y, p1.y, 1e-5f);
    EXPECT_NEAR(waypoints[2].position.x, p2.x, 1e-5f);

    const auto curve = sampleMotionPathCurve(clip, 16U);
    ASSERT_EQ(curve.size(), 33U);
    EXPECT_NEAR(curve.front().x, p0.x, 1e-5f);
    EXPECT_NEAR(curve.front().y, p0.y, 1e-5f);
    EXPECT_NEAR(curve.back().x, p2.x, 1e-5f);
    EXPECT_NEAR(curve.back().y, p2.y, 1e-5f);

    // Verify ViewportGizmoMapper anchor <-> position inverse across 16:9 and 9:16 stages
    for (const float aspect : {16.0f / 9.0f, 9.0f / 16.0f}) {
        const RectF stage =
            ViewportGizmoMapper::computeLetterboxedCanvasRect(960.0f, 540.0f, aspect, 16.0f);
        const Vec2 anchor{0.35f, 0.65f};
        const Vec2 baseNorm{0.45f, 0.30f};
        const Vec2 testOffset{-0.22f, 0.31f};
        const Vec2 vpx =
            ViewportGizmoMapper::positionOffsetToAnchorViewport(testOffset, anchor, baseNorm, stage);
        const Vec2 roundTrip =
            ViewportGizmoMapper::anchorViewportToPositionOffset(vpx, anchor, baseNorm, stage);
        EXPECT_NEAR(roundTrip.x, testOffset.x, 1e-5f);
        EXPECT_NEAR(roundTrip.y, testOffset.y, 1e-5f);
    }

    // Verify MoveMotionPathWaypointCommand drag coalescing & single-step Ctrl+Z undo!
    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    CommandStack stack{32};
    for (const Vec2 dragStep : {Vec2{0.10f, 0.30f}, Vec2{0.18f, 0.34f}, Vec2{0.24f, 0.38f}}) {
        ASSERT_TRUE(stack
                        .execute(std::make_unique<MoveMotionPathWaypointCommand>(
                                     seq.id, clip.id, 1U, dragStep, "mpath.drag.1"),
                                 proj)
                        .hasValue());
    }
    EXPECT_EQ(stack.undoCount(), 1U);

    const Clip& moved = proj.sequences.at(seq.id).tracks[0].clips[0];
    const auto movedWps = collectMotionPathWaypoints(moved);
    ASSERT_EQ(movedWps.size(), 3U);
    EXPECT_NEAR(movedWps[1].position.x, 0.24f, 1e-5f);
    EXPECT_NEAR(movedWps[1].position.y, 0.38f, 1e-5f);

    ASSERT_TRUE(stack.undo(proj).hasValue());
    const Clip& undone = proj.sequences.at(seq.id).tracks[0].clips[0];
    const auto undoneWps = collectMotionPathWaypoints(undone);
    ASSERT_EQ(undoneWps.size(), 3U);
    EXPECT_NEAR(undoneWps[1].position.x, p1.x, 1e-5f);
    EXPECT_NEAR(undoneWps[1].position.y, p1.y, 1e-5f);
}

} // namespace
} // namespace cutpro::core
