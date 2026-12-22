#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/speed_ramp_preset_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/timeline_ops.h>
#include <cutpro/core/timeline/transition_handle_validator.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace cutpro::core;

double referenceSimpsonAverageSpeed(const TimeRemap& remap, int subintervals = 10000) {
    // Composite Simpson's rule over `u in [0, 1]` (`subintervals` must be even)
    const int n = (subintervals % 2 == 0) ? subintervals : (subintervals + 1);
    const double h = 1.0 / static_cast<double>(n);
    double sum = remap.evaluateNormalizedSpeed(0.0) + remap.evaluateNormalizedSpeed(1.0);
    for (int i = 1; i < n; ++i) {
        const double u = static_cast<double>(i) * h;
        sum += ((i % 2 == 1) ? 4.0 : 2.0) * remap.evaluateNormalizedSpeed(u);
    }
    return (h / 3.0) * sum;
}

Project makeSpeedRampTestProject() {
    Project p;
    MediaAsset asset;
    asset.id = AssetId{"asset_ramp_av"};
    asset.name = "SpeedRamp Hero AV";
    asset.filePath = "D:/media/speed_ramp_hero.mp4";
    asset.kind = MediaKind::VideoAudio;
    asset.duration = RationalTime{300, kRate30}; // 10.0s media asset
    asset.video = VideoStreamInfo{
        1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    asset.audio = AudioStreamInfo{48000, 2, "aac"};
    p.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_ramp"};
    seq.name = "Speed Ramp Sequence";
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    v1.magnetic = true;
    v1.syncLock = true;

    Track a1;
    a1.id = TrackId{"a1"};
    a1.type = TrackType::Audio;
    a1.magnetic = true;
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

Clip makeTestMediaClip(const char* id,
                       const char* linkGroup,
                       std::int64_t startFrames,
                       std::int64_t durationFrames,
                       std::int64_t sourceInFrames = 0) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{"asset_ramp_av"}};
    c.timelineStart = RationalTime{startFrames, kRate30};
    c.duration = RationalTime{durationFrames, kRate30};
    c.sourceIn = RationalTime{sourceInFrames, kRate30};
    if (linkGroup != nullptr) {
        c.linkGroupId = LinkGroupId{linkGroup};
    }
    return c;
}

TEST(SpeedRampCoreTest, PresetCatalogMonotonicQuadratureExactEndpointsAndRoundTripInversion) {
    const auto presets = SpeedRampPresetCatalog::allPresets();
    ASSERT_EQ(presets.size(), 7u);

    // Verify PascalCase aliases & error reporting for unknown preset IDs
    for (const char* alias :
         {"Montage", "Hero", "Bullet", "JumpCut", "FlashIn", "FlashOut", "EaseInOut"}) {
        EXPECT_NE(SpeedRampPresetCatalog::findPreset(alias), nullptr) << alias;
        EXPECT_TRUE(SpeedRampPresetCatalog::buildSpeedCurve(alias).hasValue()) << alias;
    }
    EXPECT_FALSE(SpeedRampPresetCatalog::buildSpeedCurve("nonexistent_ramp").hasValue());

    const Rational microRate{1000000, 1};
    const RationalTime sourceIn{500000, microRate};   // 0.50s
    const RationalTime sourceSpan{3000000, microRate}; // 3.00s

    double globalWorstInversionErrSec = 0.0;

    for (const SpeedRampPresetSpec& spec : presets) {
        const auto curveRes = SpeedRampPresetCatalog::buildSpeedCurve(spec.id);
        ASSERT_TRUE(curveRes.hasValue()) << spec.id;

        TimeRemap remap;
        remap.mode = TimeRemapMode::SpeedRampCurve;
        remap.constantSourceSpan = sourceSpan;
        remap.speedCurve = curveRes.value();

        // 1. Compare 256-bin 5-pt Gauss-Legendre average speed against 10,000-step Simpson reference
        const double avgLut = remap.averageNormalizedSpeed();
        const double avgRef = referenceSimpsonAverageSpeed(remap, 10000);
        EXPECT_NEAR(avgLut, avgRef, 1e-5) << "Preset: " << spec.id;

        const RationalTime syncDur =
            remap.computeSynchronizedTimelineDuration(sourceSpan, microRate);
        remap.referenceDuration = syncDur;
        EXPECT_NEAR(syncDur.toSecondsDouble(), sourceSpan.toSecondsDouble() / avgRef, 2e-5)
            << "Preset: " << spec.id;

        // 2. Exact endpoint identities (`t = 0 -> sourceIn`, `t = syncDur -> sourceIn + sourceSpan`)
        const RationalTime startMapped =
            remap.mapToSourceTime(RationalTime{0, microRate}, sourceIn, syncDur);
        const RationalTime endMapped = remap.mapToSourceTime(syncDur, sourceIn, syncDur);
        EXPECT_EQ(startMapped, sourceIn) << "Preset: " << spec.id;
        EXPECT_EQ(endMapped, sourceIn + sourceSpan) << "Preset: " << spec.id;

        // 3. Dense 500-step monotonicity, speed bounds `[0.1x..10.0x]`, and `O(log N)` inversion accuracy
        constexpr int kSamples = 500;
        RationalTime prevSource = startMapped;
        double presetMaxErrSec = 0.0;

        for (int i = 0; i <= kSamples; ++i) {
            const auto ticks = static_cast<std::int64_t>(std::llround(
                (static_cast<double>(i) / static_cast<double>(kSamples)) *
                static_cast<double>(syncDur.value())));
            const RationalTime localT{ticks, microRate};

            const double instSpeed = remap.evaluateInstantaneousSpeed(localT, syncDur);
            EXPECT_GE(instSpeed, TimeRemap::kMinRampSpeed - 1e-9);
            EXPECT_LE(instSpeed, TimeRemap::kMaxRampSpeed + 1e-9);

            const RationalTime mappedSrc = remap.mapToSourceTime(localT, sourceIn, syncDur);
            if (i > 0) {
                EXPECT_GT(mappedSrc, prevSource)
                    << "Non-monotonic forward mapping on preset " << spec.id << " at i=" << i;
            }
            prevSource = mappedSrc;

            const RationalTime srcOffset = mappedSrc - sourceIn;
            const RationalTime recoveredT = remap.mapSourceTimeToClipTime(srcOffset, syncDur);
            const double errSec =
                std::abs(recoveredT.toSecondsDouble() - localT.toSecondsDouble());
            presetMaxErrSec = std::max(presetMaxErrSec, errSec);
            EXPECT_LT(errSec, 1e-4)
                << "Inversion error exceeded 0.1ms on preset " << spec.id << " at i=" << i;
        }
        globalWorstInversionErrSec = std::max(globalWorstInversionErrSec, presetMaxErrSec);
    }

    std::cout << "[SpeedRamp Quadrature & Inversion] Tested all " << presets.size()
              << " presets across 500 points each | maxRoundTripInversionErrorSec="
              << globalWorstInversionErrSec << " s (" << (globalWorstInversionErrSec * 1e6)
              << " us)\n";

    // 4. Verify `reverse == true` + `SpeedRampCurve` (`t=0 -> sourceEnd`, `t=dur -> sourceIn`, strictly decreasing)
    Clip revClip = makeTestMediaClip("c_rev_ramp", nullptr, 0, 90, 15);
    revClip.timeRemap.mode = TimeRemapMode::SpeedRampCurve;
    revClip.timeRemap.reverse = true;
    revClip.timeRemap.constantSourceSpan = RationalTime{90, kRate30}; // 3.0s
    revClip.timeRemap.speedCurve = SpeedRampPresetCatalog::buildSpeedCurve("hero").value();
    revClip.duration = revClip.timeRemap.computeSynchronizedTimelineDuration(
        RationalTime{90, kRate30}, microRate);

    const RationalTime revAtStart = revClip.mapToSourceTime(RationalTime{0, microRate});
    const RationalTime revAtEnd = revClip.mapToSourceTime(revClip.duration);
    EXPECT_NEAR(revAtStart.toSecondsDouble(), 3.5, 1e-5); // sourceIn(0.5s) + span(3.0s)
    EXPECT_NEAR(revAtEnd.toSecondsDouble(), 0.5, 1e-5);   // sourceIn(0.5s)

    RationalTime prevRev = revAtStart;
    for (int i = 1; i <= 200; ++i) {
        const auto ticks = static_cast<std::int64_t>(
            std::llround((static_cast<double>(i) / 200.0) *
                         static_cast<double>(revClip.duration.value())));
        const RationalTime localT{ticks, microRate};
        const RationalTime curRev = revClip.mapToSourceTime(localT);
        EXPECT_LT(curRev, prevRev);
        prevRev = curRev;

        const RationalTime invLocal = revClip.mapSourceTimeToClipTime(curRev);
        EXPECT_NEAR(invLocal.toSecondsDouble(), localT.toSecondsDouble(), 1e-4);
    }

    // 5. Out-of-bounds speed values (`-5.0x` .. `50.0x`) clamp strictly to `[0.1x .. 10.0x]` without singularity
    TimeRemap extremeRemap;
    extremeRemap.mode = TimeRemapMode::SpeedRampCurve;
    extremeRemap.constantSourceSpan = sourceSpan;
    extremeRemap.speedCurve.setKeyframes({
        Keyframe<double>{RationalTime{0, microRate}, -5.0, InterpolationMode::Bezier, TangentMode::Smooth},
        Keyframe<double>{RationalTime{500000, microRate}, 50.0, InterpolationMode::Bezier, TangentMode::Smooth},
        Keyframe<double>{RationalTime{1000000, microRate}, 0.0, InterpolationMode::Bezier, TangentMode::Smooth},
    });
    const RationalTime extremeDur =
        extremeRemap.computeSynchronizedTimelineDuration(sourceSpan, microRate);
    EXPECT_GT(extremeDur.toSecondsDouble(), 0.29);
    EXPECT_LT(extremeDur.toSecondsDouble(), 30.1);
    for (int i = 0; i <= 50; ++i) {
        const double u = static_cast<double>(i) / 50.0;
        const double s = extremeRemap.evaluateNormalizedSpeed(u);
        EXPECT_GE(s, TimeRemap::kMinRampSpeed);
        EXPECT_LE(s, TimeRemap::kMaxRampSpeed);
    }
}

TEST(SpeedRampCoreTest, CommandUndoRedoCoalescingMagneticSyncLockSplitAndJsonRoundTrip) {
    Project proj = makeSpeedRampTestProject();
    const SequenceId seqId{"seq_ramp"};
    auto& seq = proj.sequences.at(seqId);

    // V1 + A1 linked clip `[0..90)` (3.0s) followed by downstream clip `[90..150)` on V1, A1, and sync-locked V2
    seq.tracks[0].clips.push_back(makeTestMediaClip("v_hero", "lg_hero", 0, 90, 30));
    seq.tracks[0].clips.push_back(makeTestMediaClip("v_tail", "lg_tail", 90, 60, 120));

    seq.tracks[1].clips.push_back(makeTestMediaClip("a_hero", "lg_hero", 0, 90, 30));
    seq.tracks[1].clips.push_back(makeTestMediaClip("a_tail", "lg_tail", 90, 60, 120));

    seq.tracks[2].clips.push_back(makeTestMediaClip("v2_sync_marker", nullptr, 90, 30, 0));

    // Attach a cross-dissolve between `v_hero` and `v_tail` so transition sanitization is exercised
    Transition cross;
    cross.id = TransitionId{"tr_1"};
    cross.fromClipId = ClipId{"v_hero"};
    cross.toClipId = ClipId{"v_tail"};
    cross.shaderId = "cross_dissolve";
    cross.duration = RationalTime{12, kRate30};
    seq.tracks[0].transitions.push_back(cross);

    const Project originalSnapshot = proj;
    CommandStack stack;

    // 1. Locked track rejection check
    seq.tracks[0].locked = true;
    {
        TimeRemap bulletRemap;
        bulletRemap.mode = TimeRemapMode::SpeedRampCurve;
        bulletRemap.speedCurve = SpeedRampPresetCatalog::buildSpeedCurve("bullet").value();
        auto lockedCmd = std::make_unique<SetTimeRemapRampCommand>(
            seqId, ClipId{"v_hero"}, bulletRemap);
        const auto lockedRes = stack.execute(std::move(lockedCmd), proj);
        ASSERT_FALSE(lockedRes.hasValue());
        EXPECT_EQ(lockedRes.error().code, ErrorCode::InvalidState);
    }
    seq.tracks[0].locked = false;

    // 2. Apply `Bullet` slow-mo dip (`avgSpeed < 1.0` -> expands clip > 90 frames, shifting V1, A1, AND sync-locked V2!)
    TimeRemap bulletRemap;
    bulletRemap.mode = TimeRemapMode::SpeedRampCurve;
    bulletRemap.speedCurve = SpeedRampPresetCatalog::buildSpeedCurve("bullet").value();
    RationalTime appliedBulletDur{0, kRate30};
    {
        auto cmd = std::make_unique<SetTimeRemapRampCommand>(
            seqId, ClipId{"v_hero"}, bulletRemap, SetTimeRemapOptions{}, "", &appliedBulletDur);
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
    }

    EXPECT_GT(appliedBulletDur.value(), 90);
    const std::int64_t deltaFrames = appliedBulletDur.value() - 90;
    EXPECT_EQ(seq.tracks[0].clips[0].duration, appliedBulletDur);
    EXPECT_EQ(seq.tracks[1].clips[0].duration, appliedBulletDur); // Linked A1 matched!
    EXPECT_TRUE(seq.tracks[0].clips[0].timeRemap.isSpeedRamp());
    EXPECT_TRUE(seq.tracks[1].clips[0].timeRemap.isSpeedRamp());
    EXPECT_EQ(seq.tracks[0].clips[1].timelineStart.value(), 90 + deltaFrames);
    EXPECT_EQ(seq.tracks[1].clips[1].timelineStart.value(), 90 + deltaFrames);
    EXPECT_EQ(seq.tracks[2].clips[0].timelineStart.value(), 90 + deltaFrames); // SyncLock V2 shifted!

    // Exact Undo / Redo structural equality
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, originalSnapshot);
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_EQ(seq.tracks[0].clips[0].duration, appliedBulletDur);
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, originalSnapshot);

    // 3. Multi-step `mergeKey` interactive node drag coalescing -> single `Ctrl+Z` step!
    stack.clear();
    const Rational microRate{1000000, 1};
    const double dragPeaks[] = {1.4, 2.1, 3.0, 2.5};
    RationalTime finalCoalescedDur{0, kRate30};
    for (double peak : dragPeaks) {
        TimeRemap dragRemap;
        dragRemap.mode = TimeRemapMode::SpeedRampCurve;
        dragRemap.speedCurve.setKeyframes({
            Keyframe<double>{RationalTime{0, microRate}, 0.8, InterpolationMode::Bezier, TangentMode::Smooth},
            Keyframe<double>{RationalTime{500000, microRate}, peak, InterpolationMode::Bezier, TangentMode::Smooth},
            Keyframe<double>{RationalTime{1000000, microRate}, 0.8, InterpolationMode::Bezier, TangentMode::Smooth},
        });
        dragRemap.speedCurve.recomputeSmoothTangents();
        auto cmd = std::make_unique<SetTimeRemapRampCommand>(
            seqId,
            ClipId{"v_hero"},
            dragRemap,
            SetTimeRemapOptions{},
            "drag_ramp_node_1",
            &finalCoalescedDur);
        ASSERT_TRUE(stack.execute(std::move(cmd), proj).hasValue());
    }
    EXPECT_EQ(stack.undoCount(), 1u);
    EXPECT_EQ(seq.tracks[0].clips[0].duration, finalCoalescedDur);
    EXPECT_EQ(seq.tracks[1].clips[0].duration, finalCoalescedDur);

    // Verify lossless JSON round-trip with active `SpeedRampCurve`
    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto roundTripRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(roundTripRes.hasValue()) << roundTripRes.error().message;
    EXPECT_EQ(roundTripRes.value(), proj);

    // Verify TransitionHandleValidator works cleanly on speed-ramped adjacent clips
    const auto handleCheck = TransitionHandleValidator::validate(
        seq.tracks[0], proj.assets, seq.tracks[0].transitions[0], kRate30);
    EXPECT_TRUE(handleCheck.valid);

    // Single Undo reverts all 4 coalesced drag updates back to `originalSnapshot`!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, originalSnapshot);

    // 4. `splitClip` on an active `Hero` speed-ramped clip preserves continuity of source mapping & durations
    {
        TimeRemap heroRemap;
        heroRemap.mode = TimeRemapMode::SpeedRampCurve;
        heroRemap.speedCurve = SpeedRampPresetCatalog::buildSpeedCurve("hero").value();
        ASSERT_TRUE(setClipTimeRemap(proj, seqId, ClipId{"v_hero"}, heroRemap).hasValue());
    }
    const Clip preSplitClip = seq.tracks[0].clips[0];
    const RationalTime splitTime{preSplitClip.duration.value() / 2, kRate30};
    const RationalTime expectedMidSource = preSplitClip.mapToSourceTime(splitTime);
    const double expectedMidSpeed =
        preSplitClip.timeRemap.evaluateInstantaneousSpeed(splitTime, preSplitClip.duration);

    const auto splitRes = splitClip(proj, seqId, ClipId{"v_hero"}, splitTime);
    ASSERT_TRUE(splitRes.hasValue()) << splitRes.error().message;
    ASSERT_GE(seq.tracks[0].clips.size(), 3u);

    const Clip& leftHalf = seq.tracks[0].clips[0];
    const Clip& rightHalf = seq.tracks[0].clips[1];
    EXPECT_EQ(leftHalf.duration + rightHalf.duration, preSplitClip.duration);
    // `splitClip` snaps `sourceIn` / `constantSourceSpan` to sequence frame boundaries (`1/30s` -> <= 0.5 frame = 16.7ms)
    EXPECT_NEAR(leftHalf.mapToSourceTime(leftHalf.duration).toSecondsDouble(),
                expectedMidSource.toSecondsDouble(),
                0.018);
    EXPECT_NEAR(rightHalf.sourceIn.toSecondsDouble(),
                expectedMidSource.toSecondsDouble(),
                0.018);
    EXPECT_EQ(leftHalf.mapToSourceTime(leftHalf.duration).rescaledTo(kRate30, RoundingMode::Nearest),
              rightHalf.sourceIn.rescaledTo(kRate30, RoundingMode::Nearest));
    EXPECT_NEAR(rightHalf.timeRemap.evaluateInstantaneousSpeed(
                    RationalTime{0, kRate30}, rightHalf.duration),
                expectedMidSpeed,
                0.08);
}

} // namespace
