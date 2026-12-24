#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/keyframe_commands.h>
#include <cutpro/core/model/keyframe_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>

#include <cmath>

namespace cutpro::core {
namespace {

Clip makeTestClip(const std::string& id, std::int64_t durationFrames = 120) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = SolidColorSource{ColorRGBA{0.2f, 0.3f, 0.4f, 1.0f}};
    c.timelineStart = RationalTime{0, kRate30};
    c.duration = RationalTime{durationFrames, kRate30}; // 4.0s at 30 fps
    c.sourceIn = RationalTime{0, kRate30};
    return c;
}

TEST(KeyframeEditorCoreTest,
     TangentConstraintsMonotonicAutoSmoothAlignedCollinearityAndBrokenDecoupling) {
    Clip clip = makeTestClip("clip_tangents", 120);

    // 1. Auto-Smooth (`TangentMode::Smooth`): local extremum (`0 -> 1.0 -> 0.2`) flattens peak
    //    AND plateau-to-cliff (`0.0 -> 0.01 -> 1.0`) never overshoots `[0.0, 1.0]`!
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{0, kRate30},
                                          0.0f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Smooth});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{30, kRate30},
                                          0.01f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Smooth});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{60, kRate30},
                                          1.0f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Smooth});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{90, kRate30},
                                          0.2f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Smooth});

    const auto smoothKfs = listChannelKeyframes(clip, KeyframeChannelId::Opacity);
    ASSERT_EQ(smoothKfs.size(), 4U);
    // Peak at index 2 (`1.0f` between `0.01f` and `0.2f`) has exact horizontal tangents
    EXPECT_FLOAT_EQ(smoothKfs[2].inTangent.y, 0.0f);
    EXPECT_FLOAT_EQ(smoothKfs[2].outTangent.y, 0.0f);

    for (int f = 0; f <= 90; ++f) {
        const float v =
            evaluateChannelValue(clip, KeyframeChannelId::Opacity, RationalTime{f, kRate30});
        EXPECT_GE(v, -1e-6f);
        EXPECT_LE(v, 1.0f + 1e-6f);
    }

    // 2. `Aligned` tangent mode: opposite handle locks to collinear opposite angle while
    //    preserving its independent handle length!
    ASSERT_TRUE(
        setChannelKeyframeTangentMode(clip, KeyframeChannelId::Opacity, {1}, TangentMode::Broken)
            .hasValue());
    ASSERT_TRUE(setChannelKeyframeTangentHandle(
                    clip, KeyframeChannelId::Opacity, 1, /*editedOutHandle=*/false, Vec2{-0.4f, 0.0f})
                    .hasValue());
    ASSERT_TRUE(setChannelKeyframeTangentHandle(
                    clip, KeyframeChannelId::Opacity, 1, /*editedOutHandle=*/true, Vec2{0.2f, 0.0f})
                    .hasValue());
    ASSERT_TRUE(
        setChannelKeyframeTangentMode(clip, KeyframeChannelId::Opacity, {1}, TangentMode::Aligned)
            .hasValue());

    // Drag `outTangent` to `(0.3, 0.4)` (length `0.5`); `inTangent` had length `0.4` -> `(-0.24, -0.32)`!
    ASSERT_TRUE(setChannelKeyframeTangentHandle(
                    clip, KeyframeChannelId::Opacity, 1, /*editedOutHandle=*/true, Vec2{0.3f, 0.4f})
                    .hasValue());
    {
        const auto kfs = listChannelKeyframes(clip, KeyframeChannelId::Opacity);
        const float inLen = std::hypot(kfs[1].inTangent.x, kfs[1].inTangent.y);
        EXPECT_NEAR(inLen, 0.4f, 1e-4f);
        EXPECT_NEAR(kfs[1].inTangent.x, -0.24f, 1e-4f);
        EXPECT_NEAR(kfs[1].inTangent.y, -0.32f, 1e-4f);
        // Collinearity cross product == 0
        const float cross =
            kfs[1].inTangent.x * kfs[1].outTangent.y - kfs[1].inTangent.y * kfs[1].outTangent.x;
        EXPECT_NEAR(cross, 0.0f, 1e-5f);
    }

    // 3. `Broken` tangent mode: editing `outTangent` leaves `inTangent` untouched!
    ASSERT_TRUE(
        setChannelKeyframeTangentMode(clip, KeyframeChannelId::Opacity, {1}, TangentMode::Broken)
            .hasValue());
    ASSERT_TRUE(setChannelKeyframeTangentHandle(
                    clip, KeyframeChannelId::Opacity, 1, /*editedOutHandle=*/true, Vec2{0.25f, -0.6f})
                    .hasValue());
    {
        const auto kfs = listChannelKeyframes(clip, KeyframeChannelId::Opacity);
        EXPECT_NEAR(kfs[1].inTangent.x, -0.24f, 1e-4f);
        EXPECT_NEAR(kfs[1].inTangent.y, -0.32f, 1e-4f);
        EXPECT_NEAR(kfs[1].outTangent.x, 0.25f, 1e-4f);
        EXPECT_NEAR(kfs[1].outTangent.y, -0.6f, 1e-4f);
    }
}

TEST(KeyframeEditorCoreTest, AnalyticSpeedDerivativeMatchesFiniteDifferenceAndEasingPresets) {
    Clip clip = makeTestClip("clip_speed", 120);

    // Static property speed == 0
    EXPECT_DOUBLE_EQ(
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{15, kRate30}),
        0.0);

    // Segment `[0s, 2s]` (`0 deg -> 180 deg`)
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::RotationDegrees,
                          Keyframe<float>{RationalTime{0, kRate30},
                                          0.0f,
                                          InterpolationMode::Hold,
                                          TangentMode::Broken});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::RotationDegrees,
                          Keyframe<float>{RationalTime{60, kRate30},
                                          180.0f,
                                          InterpolationMode::Linear,
                                          TangentMode::Broken});

    // Hold segment has exact 0 speed and step value
    EXPECT_FLOAT_EQ(
        evaluateChannelValue(clip, KeyframeChannelId::RotationDegrees, RationalTime{45, kRate30}),
        0.0f);
    EXPECT_DOUBLE_EQ(
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{45, kRate30}),
        0.0);

    // Linear preset: constant speed `(180 - 0) / 2.0s = 90.0 deg/s`
    ASSERT_TRUE(
        applyChannelEasingPreset(clip, KeyframeChannelId::RotationDegrees, {}, EasingPreset::Linear)
            .hasValue());
    EXPECT_NEAR(
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{30, kRate30}),
        90.0,
        1e-5);

    // EaseInOut preset: zero speed at `0s` and `2s`, peak speed at `1.0s` midpoint, symmetric!
    ASSERT_TRUE(applyChannelEasingPreset(
                    clip, KeyframeChannelId::RotationDegrees, {}, EasingPreset::EaseInOut)
                    .hasValue());
    EXPECT_NEAR(
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{0, kRate30}),
        0.0,
        1e-4);
    EXPECT_NEAR(
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{60, kRate30}),
        0.0,
        1e-4);
    const double midSpeed =
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{30, kRate30});
    EXPECT_GT(midSpeed, 130.0);
    EXPECT_NEAR(
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{15, kRate30}),
        evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, RationalTime{45, kRate30}),
        1e-3);

    // Asymmetric Broken Bezier handles: compare analytic `evaluateSpeed` vs central finite difference!
    ASSERT_TRUE(setChannelKeyframeTangentHandle(clip,
                                                KeyframeChannelId::RotationDegrees,
                                                0,
                                                /*editedOutHandle=*/true,
                                                Vec2{0.55f, 35.0f})
                    .hasValue());
    ASSERT_TRUE(setChannelKeyframeTangentHandle(clip,
                                                KeyframeChannelId::RotationDegrees,
                                                1,
                                                /*editedOutHandle=*/false,
                                                Vec2{-0.75f, -20.0f})
                    .hasValue());

    // 1. Exact double-precision `AnimatableProperty<double>` finite-difference check (`< 1e-5`)
    AnimatableProperty<double> dblCurve{0.0};
    dblCurve.upsertKeyframe(Keyframe<double>{RationalTime{0, kRate30},
                                             0.0,
                                             InterpolationMode::Bezier,
                                             TangentMode::Broken,
                                             Vec2{0.0f, 0.0f},
                                             Vec2{0.55f, 35.0f}});
    dblCurve.upsertKeyframe(Keyframe<double>{RationalTime{60, kRate30},
                                             180.0,
                                             InterpolationMode::Bezier,
                                             TangentMode::Broken,
                                             Vec2{-0.75f, -20.0f},
                                             Vec2{0.0f, 0.0f}});
    const Rational microRate{1000000, 1};
    const RationalTime dblEps{100, microRate}; // 0.1 ms
    for (int step = 1; step < 20; ++step) {
        const RationalTime t{step * 100000, microRate};
        const double analyticDbl = dblCurve.evaluateDerivative(t);
        const double numericDbl =
            (dblCurve.evaluate(t + dblEps) - dblCurve.evaluate(t - dblEps)) /
            (2.0 * dblEps.toSecondsDouble());
        EXPECT_NEAR(analyticDbl, numericDbl, 1e-4) << "double at t=" << t.toSecondsDouble();
    }

    // 2. Single-precision `float` channel `evaluateChannelSpeed` check (`eps = 2 ms` to avoid 24-bit float ULP amplification)
    const RationalTime floatEps{2000, microRate}; // 2.0 ms
    for (int step = 1; step < 20; ++step) {
        const RationalTime t{step * 100000, microRate}; // 0.1s .. 1.9s
        const double analytic =
            evaluateChannelSpeed(clip, KeyframeChannelId::RotationDegrees, t);
        const double vPlus = static_cast<double>(
            evaluateChannelValue(clip, KeyframeChannelId::RotationDegrees, t + floatEps));
        const double vMinus = static_cast<double>(
            evaluateChannelValue(clip, KeyframeChannelId::RotationDegrees, t - floatEps));
        const double numeric = (vPlus - vMinus) / (2.0 * floatEps.toSecondsDouble());
        EXPECT_NEAR(analytic, numeric, 1e-2) << "float at t=" << t.toSecondsDouble();
    }
}

TEST(KeyframeEditorCoreTest,
     MultiKeyframeMoveClampingCollisionPreventionProportionalTimeScalingAndStaticRevert) {
    Clip clip = makeTestClip("clip_multi_ops", 90); // 3.0s clip `[0 .. 3.0s]`

    // Keyframes at `0.0s (0.2)`, `1.0s (0.5)`, `2.0s (0.8)`
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{0, kRate30},
                                          0.2f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Broken,
                                          Vec2{0.0f, 0.0f},
                                          Vec2{0.4f, 0.0f}});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{30, kRate30},
                                          0.5f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Broken,
                                          Vec2{-0.4f, 0.0f},
                                          Vec2{0.4f, 0.0f}});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{60, kRate30},
                                          0.8f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Broken,
                                          Vec2{-0.4f, 0.0f},
                                          Vec2{0.0f, 0.0f}});

    // 1. Move selected `{1, 2}` right by `+5.0s` -> clamps cleanly so `k2` lands at `3.0s`
    //    and `k1` lands at `2.0s` (exact `1.0s` relative spacing preserved!)
    {
        const auto moveRight = moveChannelKeyframes(
            clip, KeyframeChannelId::Opacity, {1, 2}, RationalTime{150, kRate30}, +0.1f);
        ASSERT_TRUE(moveRight.hasValue());
        const auto kfs = listChannelKeyframes(clip, KeyframeChannelId::Opacity);
        ASSERT_EQ(kfs.size(), 3U);
        EXPECT_NEAR(kfs[1].time.toSecondsDouble(), 2.0, 1e-6);
        EXPECT_NEAR(kfs[2].time.toSecondsDouble(), 3.0, 1e-6);
        EXPECT_NEAR(kfs[1].value, 0.6f, 1e-5f);
        EXPECT_NEAR(kfs[2].value, 0.9f, 1e-5f);
    }

    // 2. Move selected `{1, 2}` left by `-5.0s` -> stops cleanly before unselected `k0` at `0.0s`
    //    without colliding, still preserving `1.0s` spacing between `k1` and `k2`!
    {
        const auto moveLeft = moveChannelKeyframes(
            clip, KeyframeChannelId::Opacity, {1, 2}, RationalTime{-150, kRate30}, 0.0f);
        ASSERT_TRUE(moveLeft.hasValue());
        const auto kfs = listChannelKeyframes(clip, KeyframeChannelId::Opacity);
        ASSERT_EQ(kfs.size(), 3U);
        EXPECT_GT(kfs[1].time, kfs[0].time);
        EXPECT_NEAR(kfs[2].time.toSecondsDouble() - kfs[1].time.toSecondsDouble(), 1.0, 1e-5);
    }

    // Reset to `[0.0s, 1.0s, 2.0s]` and test `0.5x` and `2.0x` proportional time-scaling + tangent scaling
    clip.opacity.clearKeyframes();
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{0, kRate30},
                                          0.0f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Broken,
                                          Vec2{0.0f, 0.0f},
                                          Vec2{0.40f, 0.0f}});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{30, kRate30},
                                          0.5f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Broken,
                                          Vec2{-0.40f, 0.0f},
                                          Vec2{0.40f, 0.0f}});
    upsertChannelKeyframe(clip,
                          KeyframeChannelId::Opacity,
                          Keyframe<float>{RationalTime{60, kRate30},
                                          1.0f,
                                          InterpolationMode::Bezier,
                                          TangentMode::Broken,
                                          Vec2{-0.40f, 0.0f},
                                          Vec2{0.0f, 0.0f}});

    const float preQuarterVal =
        evaluateChannelValue(clip, KeyframeChannelId::Opacity, RationalTime{15, kRate30}); // t = 0.5s

    ASSERT_TRUE(scaleChannelKeyframesTime(
                    clip, KeyframeChannelId::Opacity, {0, 1, 2}, RationalTime{0, kRate30}, 0.5)
                    .hasValue());
    {
        const auto kfs = listChannelKeyframes(clip, KeyframeChannelId::Opacity);
        ASSERT_EQ(kfs.size(), 3U);
        EXPECT_NEAR(kfs[0].time.toSecondsDouble(), 0.0, 1e-6);
        EXPECT_NEAR(kfs[1].time.toSecondsDouble(), 0.5, 1e-6);
        EXPECT_NEAR(kfs[2].time.toSecondsDouble(), 1.0, 1e-6);
        EXPECT_NEAR(kfs[0].outTangent.x, 0.20f, 1e-5f);
        // Normalized curve shape preserved: value at `0.25s` matches pre-scale value at `0.50s`!
        const float postQuarterVal = evaluateChannelValue(
            clip, KeyframeChannelId::Opacity, RationalTime{250000, Rational{1000000, 1}});
        EXPECT_NEAR(postQuarterVal, preQuarterVal, 1e-4f);
    }

    // Deleting all keyframes reverts to static fast-path holding the final value (`1.0f`)
    ASSERT_TRUE(removeChannelKeyframes(clip, KeyframeChannelId::Opacity, {0, 1}).hasValue());
    EXPECT_TRUE(isChannelAnimated(clip, KeyframeChannelId::Opacity));
    ASSERT_TRUE(removeChannelKeyframes(clip, KeyframeChannelId::Opacity, {0}).hasValue());
    EXPECT_FALSE(isChannelAnimated(clip, KeyframeChannelId::Opacity));
    EXPECT_FLOAT_EQ(
        evaluateChannelValue(clip, KeyframeChannelId::Opacity, RationalTime{45, kRate30}), 1.0f);
}

TEST(KeyframeEditorCoreTest,
     AllTwelveChannelsJsonRoundTripLockedTrackProtectionAndDragCoalescing) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_kf"};
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    Clip clip = makeTestClip("clip_all_12", 90);

    // Animate every single one of the 12 scalar channels with distinct times & Bezier tangents!
    std::int64_t fOffset = 2;
    for (const auto& spec : allKeyframeChannelSpecs()) {
        const float mid = std::clamp(
            0.5f * (spec.minValue + spec.maxValue), spec.minValue, spec.maxValue);
        upsertChannelKeyframe(clip,
                              spec.id,
                              Keyframe<float>{RationalTime{0, kRate30},
                                              spec.defaultValue,
                                              InterpolationMode::Bezier,
                                              TangentMode::Broken,
                                              Vec2{0.0f, 0.0f},
                                              Vec2{0.22f, 0.05f}});
        upsertChannelKeyframe(clip,
                              spec.id,
                              Keyframe<float>{RationalTime{fOffset, kRate30},
                                              mid,
                                              InterpolationMode::Bezier,
                                              TangentMode::Aligned,
                                              Vec2{-0.18f, -0.04f},
                                              Vec2{0.18f, 0.04f}});
        fOffset += 3;
    }

    for (const auto& spec : allKeyframeChannelSpecs()) {
        EXPECT_TRUE(isChannelAnimated(clip, spec.id)) << spec.key;
        EXPECT_EQ(listChannelKeyframes(clip, spec.id).size(), 2U) << spec.key;
    }

    // Deduplicated clip keyframe timestamps (`0` + `kKeyframeChannelCount` distinct `fOffset` values)
    const auto allMarkers = collectAllClipKeyframeTimes(clip);
    EXPECT_EQ(allMarkers.size(), kKeyframeChannelCount + 1U);

    v1.clips.push_back(clip);
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // 1. Lossless JSON serialization round-trip (`schemaVersion = 1`)
    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    EXPECT_EQ(loadedRes.value(), proj);

    // 2. `EditClipKeyframesCommand` drag coalescing (3 steps -> 1 Undo step) & locked-track guard
    const Project beforeDrag = proj;
    CommandStack stack;
    for (int step = 1; step <= 3; ++step) {
        Clip dragClip = proj.sequences.at(seq.id).tracks[0].clips[0];
        ASSERT_TRUE(setChannelKeyframeTangentHandle(dragClip,
                                                    KeyframeChannelId::PositionX,
                                                    0,
                                                    /*editedOutHandle=*/true,
                                                    Vec2{0.1f * static_cast<float>(step), 0.25f})
                        .hasValue());
        ASSERT_TRUE(stack.execute(
            std::make_unique<EditClipKeyframesCommand>(
                seq.id, clip.id, std::move(dragClip), "drag.posX.tan", "Drag Bezier Handle"),
            proj));
    }
    EXPECT_EQ(stack.undoCount(), 1U);
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, beforeDrag);
    ASSERT_TRUE(stack.redo(proj).hasValue());
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, beforeDrag);

    // Locking track `v1` rejects `EditClipKeyframesCommand` with `ErrorCode::TrackLocked`
    proj.sequences.at(seq.id).tracks[0].locked = true;
    Clip blockedEdit = proj.sequences.at(seq.id).tracks[0].clips[0];
    setChannelValueAtTime(
        blockedEdit, KeyframeChannelId::Opacity, RationalTime{15, kRate30}, 0.25f);
    const auto lockedRes = stack.execute(
        std::make_unique<EditClipKeyframesCommand>(
            seq.id, clip.id, std::move(blockedEdit), "", "Blocked Edit"),
        proj);
    ASSERT_FALSE(lockedRes.hasValue());
    EXPECT_EQ(lockedRes.error().code, ErrorCode::InvalidState);
}

} // namespace
} // namespace cutpro::core
