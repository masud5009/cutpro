#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

namespace cutpro::core {
namespace {

TEST(VfxAndStabilizationCoreTest, ChromaKeyCpuMathSpillSuppressionAndCatalogCrud) {
    ChromaKeySettings ck;
    ck.enabled = true;
    ck.keyColor = ColorRGBA{0.0f, 0.85f, 0.10f, 1.0f};
    ck.similarity = 0.28f;
    ck.smoothness = 0.10f;
    ck.spillSuppression = 0.80f;
    ck.feather = 0.08f;

    // 1. Pure green screen background keys cleanly to 0 alpha
    const ColorRGBA pureGreenOut =
        VfxEffectCatalog::evaluateChromaKeyPixelCpu(ColorRGBA{0.0f, 0.84f, 0.11f, 1.0f}, ck);
    EXPECT_NEAR(pureGreenOut.a, 0.0f, 1e-4f);
    EXPECT_NEAR(pureGreenOut.g, 0.0f, 1e-4f);

    // 2. Warm foreground skin/red subject stays 100% opaque with preserved color
    const ColorRGBA warmSubjectIn{0.86f, 0.42f, 0.34f, 1.0f};
    const ColorRGBA warmSubjectOut =
        VfxEffectCatalog::evaluateChromaKeyPixelCpu(warmSubjectIn, ck);
    EXPECT_NEAR(warmSubjectOut.a, 1.0f, 1e-4f);
    EXPECT_NEAR(warmSubjectOut.r, warmSubjectIn.r, 0.02f);
    EXPECT_NEAR(warmSubjectOut.g, warmSubjectIn.g, 0.02f);
    EXPECT_NEAR(warmSubjectOut.b, warmSubjectIn.b, 0.02f);

    // 3. Green-spilled neutral edge has green fringe suppressed while preserving luma
    ChromaKeySettings spillTest = ck;
    spillTest.similarity = 0.10f;
    spillTest.smoothness = 0.05f;
    spillTest.spillSuppression = 0.90f;
    const ColorRGBA spilledEdgeIn{0.42f, 0.68f, 0.40f, 1.0f};
    const ColorRGBA spilledEdgeOut =
        VfxEffectCatalog::evaluateChromaKeyPixelCpu(spilledEdgeIn, spillTest);
    ASSERT_GT(spilledEdgeOut.a, 0.85f);
    const float straightG = spilledEdgeOut.g / spilledEdgeOut.a;
    const float straightR = spilledEdgeOut.r / spilledEdgeOut.a;
    EXPECT_LT(straightG, spilledEdgeIn.g - 0.10f);
    EXPECT_LE(straightG - straightR, 0.06f);

    // 4. Catalog CRUD on `Clip::effects`
    Clip clip;
    clip.id = ClipId{"c_vfx"};
    clip.duration = RationalTime{90, kRate30};
    EXPECT_FALSE(VfxEffectCatalog::evaluateChromaKey(clip, RationalTime{0, kRate30}).has_value());

    VfxEffectCatalog::setOrUpdateChromaKey(clip, ck);
    const auto evalCk = VfxEffectCatalog::evaluateChromaKey(clip, RationalTime{0, kRate30});
    ASSERT_TRUE(evalCk.has_value());
    EXPECT_TRUE(evalCk->enabled);
    EXPECT_NEAR(evalCk->similarity, 0.28f, 1e-5f);
    EXPECT_NEAR(evalCk->spillSuppression, 0.80f, 1e-5f);

    EXPECT_TRUE(VfxEffectCatalog::removeChromaKey(clip));
    EXPECT_FALSE(VfxEffectCatalog::evaluateChromaKey(clip, RationalTime{0, kRate30}).has_value());
}

TEST(VfxAndStabilizationCoreTest, MotionBlurAnalyticalVelocityTranslationZoomAndRotation) {
    Clip clip;
    clip.id = ClipId{"c_mb"};
    clip.duration = RationalTime{30, kRate30}; // 1.0 second

    // Animate X translation (-0.25 -> +0.25), uniform zoom (1.0 -> 1.5), and rotation (0 -> 90 deg)
    clip.transform.positionX.upsertKeyframe(
        Keyframe<float>{RationalTime{0, kRate30}, -0.25f, InterpolationMode::Linear});
    clip.transform.positionX.upsertKeyframe(
        Keyframe<float>{RationalTime{30, kRate30}, 0.25f, InterpolationMode::Linear});

    clip.transform.scaleX.upsertKeyframe(
        Keyframe<float>{RationalTime{0, kRate30}, 1.0f, InterpolationMode::Linear});
    clip.transform.scaleX.upsertKeyframe(
        Keyframe<float>{RationalTime{30, kRate30}, 1.5f, InterpolationMode::Linear});
    clip.transform.scaleY = clip.transform.scaleX;

    clip.transform.rotationDegrees.upsertKeyframe(
        Keyframe<float>{RationalTime{0, kRate30}, 0.0f, InterpolationMode::Linear});
    clip.transform.rotationDegrees.upsertKeyframe(
        Keyframe<float>{RationalTime{30, kRate30}, 90.0f, InterpolationMode::Linear});

    const RationalTime mid{15, kRate30};
    const auto vel0 = VfxEffectCatalog::computeClipMotionVelocity(clip, mid, kRate30, 0.0f);
    EXPECT_FALSE(vel0.hasNonZeroMotion());

    const auto vel180 = VfxEffectCatalog::computeClipMotionVelocity(clip, mid, kRate30, 180.0f);
    const auto vel360 = VfxEffectCatalog::computeClipMotionVelocity(clip, mid, kRate30, 360.0f);
    EXPECT_TRUE(vel180.hasNonZeroMotion());
    EXPECT_GT(vel180.translationUv.x, 0.002f);
    EXPECT_GT(vel180.radialZoomDelta, 0.002f);
    EXPECT_GT(std::abs(vel180.rotationDeltaRad), 0.01f);

    // 360-degree shutter integrates exactly 2x the displacement of a 180-degree shutter
    EXPECT_NEAR(vel360.translationUv.x, vel180.translationUv.x * 2.0f, 1e-4f);
    EXPECT_NEAR(vel360.radialZoomDelta, vel180.radialZoomDelta * 2.0f, 1e-4f);
    EXPECT_NEAR(vel360.rotationDeltaRad, vel180.rotationDeltaRad * 2.0f, 1e-4f);
}

TEST(VfxAndStabilizationCoreTest,
     StabilizationZeroPhaseGaussianSmoothingAutoZoomAndMirrorOverscan) {
    Clip clip;
    clip.id = ClipId{"c_stab"};
    clip.sourceIn = RationalTime{0, kRate30};
    clip.duration = RationalTime{40, kRate30};
    clip.stabilization.enabled = true;
    clip.stabilization.smoothness = 0.65f;
    clip.stabilization.maxAutoCrop = 0.25f;
    clip.stabilization.edgeMirrorPadding = false;

    double rawRmsSq = 0.0;
    for (int i = 0; i < 40; ++i) {
        const float sign = (i % 2 == 0) ? 1.0f : -1.0f;
        const float shakeX = 0.045f * sign;
        const float shakeY = -0.030f * sign;
        const float shakeRot = 1.6f * sign;
        rawRmsSq += static_cast<double>(shakeX * shakeX + shakeY * shakeY);
        clip.stabilization.samples.push_back(StabilizationSample{
            RationalTime{i, kRate30},
            Vec2{shakeX, shakeY},
            1.0f,
            shakeRot,
            0.98f,
        });
    }

    // Residual camera position after applying `translationOffsetNorm` should be attenuated > 85%
    double residualRmsSq = 0.0;
    float observedScale0 = 0.0f;
    for (int i = 0; i < 40; ++i) {
        const RationalTime pts{i, kRate30};
        const auto st = VfxEffectCatalog::evaluateClipStabilization(clip, pts, 16.0f / 9.0f);
        ASSERT_TRUE(st.active);
        if (i == 0) {
            observedScale0 = st.scaleMultiplier;
            EXPECT_GT(observedScale0, 1.05f);
            EXPECT_LE(observedScale0, 1.0f / (1.0f - clip.stabilization.maxAutoCrop) + 0.02f);
        } else {
            // Non-breathing constant auto-zoom across the clip!
            EXPECT_NEAR(st.scaleMultiplier, observedScale0, 1e-4f);
        }
        const float resX = clip.stabilization.samples[static_cast<std::size_t>(i)].translationNorm.x +
                           st.translationOffsetNorm.x;
        const float resY = clip.stabilization.samples[static_cast<std::size_t>(i)].translationNorm.y +
                           st.translationOffsetNorm.y;
        residualRmsSq += static_cast<double>(resX * resX + resY * resY);
    }
    EXPECT_LT(std::sqrt(residualRmsSq / 40.0), std::sqrt(rawRmsSq / 40.0) * 0.15);

    // Enabling `edgeMirrorPadding` sets `mirrorUvOverscan > 1` so effective optical zoom (`scale / overscan`) stays 1.0x!
    clip.stabilization.edgeMirrorPadding = true;
    const auto mirrorSt =
        VfxEffectCatalog::evaluateClipStabilization(clip, RationalTime{10, kRate30}, 16.0f / 9.0f);
    EXPECT_TRUE(mirrorSt.active);
    EXPECT_TRUE(mirrorSt.edgeMirrorPadding);
    EXPECT_GT(mirrorSt.mirrorUvOverscan, 1.05f);
    EXPECT_NEAR(mirrorSt.scaleMultiplier / mirrorSt.mirrorUvOverscan, 1.0f, 1e-3f);
}

TEST(VfxAndStabilizationCoreTest,
     AutoSplitScenesCommandSetClipStabilizationCommandAndJsonRoundTrip) {
    Project project;
    project.name = "VFX & Scene Split Project";
    MediaAsset asset;
    asset.id = AssetId{"asset_1"};
    asset.name = "MultiScene.mp4";
    asset.filePath = "C:/Videos/MultiScene.mp4";
    asset.duration = RationalTime{300, kRate30};
    VideoStreamInfo vsi;
    vsi.width = 1920;
    vsi.height = 1080;
    vsi.nominalFps = kRate30;
    asset.video = vsi;
    AudioStreamInfo asi;
    asi.sampleRate = 48000;
    asi.channels = 2;
    asset.audio = asi;
    project.assets[asset.id] = asset;

    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.name = "Main";
    seq.frameRate = kRate30;

    Track vTrack;
    vTrack.id = TrackId{"v1"};
    vTrack.name = "V1";
    vTrack.type = TrackType::Video;

    Track aTrack;
    aTrack.id = TrackId{"a1"};
    aTrack.name = "A1";
    aTrack.type = TrackType::Audio;

    Clip vClip;
    vClip.id = ClipId{"clip_v1"};
    vClip.name = "Scene Reel";
    vClip.source = MediaClipSource{asset.id};
    vClip.timelineStart = RationalTime{0, kRate30};
    vClip.duration = RationalTime{120, kRate30};
    vClip.sourceIn = RationalTime{0, kRate30};
    vClip.linkGroupId = LinkGroupId{"lg_av1"};
    vClip.timeRemap.frameBlend = FrameBlendMode::OpticalFlow;

    ChromaKeySettings ck;
    ck.enabled = true;
    ck.similarity = 0.33f;
    VfxEffectCatalog::setOrUpdateChromaKey(vClip, ck);

    MotionBlurSettings mb;
    mb.enabled = true;
    mb.shutterAngleDegrees = 240.0f;
    mb.samples = 12;
    VfxEffectCatalog::setOrUpdateMotionBlur(vClip, mb);

    Clip aClip;
    aClip.id = ClipId{"clip_a1"};
    aClip.name = "Scene Reel Audio";
    aClip.source = MediaClipSource{asset.id};
    aClip.timelineStart = RationalTime{0, kRate30};
    aClip.duration = RationalTime{120, kRate30};
    aClip.sourceIn = RationalTime{0, kRate30};
    aClip.linkGroupId = LinkGroupId{"lg_av1"};

    vTrack.clips.push_back(vClip);
    aTrack.clips.push_back(aClip);
    seq.tracks.push_back(vTrack);
    seq.tracks.push_back(aTrack);
    project.sequences[seq.id] = seq;
    project.activeSequenceId = seq.id;

    CommandStack stack;

    // 1. `SetClipStabilizationCommand` with drag coalescing (`mergeKey`)
    StabilizationSettings stab1;
    stab1.enabled = true;
    stab1.smoothness = 0.35f;
    stab1.maxAutoCrop = 0.18f;
    stab1.edgeMirrorPadding = true;
    stab1.sourceFileSizeSnapshot = 987654ULL;
    stab1.sourceLastWriteTicksSnapshot = 123456789LL;
    stab1.samples = {
        StabilizationSample{RationalTime{0, kRate30}, Vec2{0.0f, 0.0f}, 1.0f, 0.0f, 1.0f},
        StabilizationSample{RationalTime{30, kRate30}, Vec2{0.03f, -0.02f}, 1.02f, 1.2f, 0.95f},
    };
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipStabilizationCommand>(
            seq.id, ClipId{"clip_v1"}, stab1, "stab.drag.1"),
        project).hasValue());

    StabilizationSettings stab2 = stab1;
    stab2.smoothness = 0.80f;
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetClipStabilizationCommand>(
            seq.id, ClipId{"clip_v1"}, stab2, "stab.drag.1"),
        project).hasValue());
    EXPECT_EQ(stack.undoCount(), 1U);
    EXPECT_NEAR(project.sequences.at(seq.id).tracks[0].clips[0].stabilization.smoothness, 0.80f, 1e-5f);

    // 2. Lossless JSON serialization round-trip (`OpticalFlow`, `ChromaKey`, `MotionBlur`, `Stabilization`)
    const auto jsonRes = serializeProjectToJson(project);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    const Clip& loadedClip = loadedRes->sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_EQ(loadedClip.timeRemap.frameBlend, FrameBlendMode::OpticalFlow);
    EXPECT_EQ(loadedClip.stabilization, stab2);
    ASSERT_TRUE(VfxEffectCatalog::evaluateChromaKey(loadedClip, RationalTime{0, kRate30}).has_value());
    ASSERT_TRUE(VfxEffectCatalog::evaluateMotionBlur(loadedClip, RationalTime{0, kRate30}).has_value());

    // Template `.cptpl` export strips local file size / mtime snapshots
    TemplateManifest manifest;
    manifest.templateId = "tpl_vfx";
    manifest.templateName = "VFX Template";
    const auto tplPkgRes = exportProjectToTemplate(project, manifest, {ClipId{"clip_v1"}});
    ASSERT_TRUE(tplPkgRes.hasValue()) << tplPkgRes.error().message;
    const Clip& tplClip = tplPkgRes->templateProject.sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_EQ(tplClip.stabilization.sourceFileSizeSnapshot, 0U);
    EXPECT_EQ(tplClip.stabilization.sourceLastWriteTicksSnapshot, 0);

    // 3. `AutoSplitScenesCommand` splits linked V1 + A1 across 3 scene boundaries in 1 undoable step!
    const Project beforeSceneSplit = project;
    std::size_t appliedCuts = 0;
    const std::vector<RationalTime> cuts = {
        RationalTime{90, kRate30},
        RationalTime{30, kRate30},
        RationalTime{60, kRate30},
        RationalTime{30, kRate30}, // Duplicate timestamp safely deduplicated
    };
    ASSERT_TRUE(stack.execute(
        std::make_unique<AutoSplitScenesCommand>(
            seq.id, ClipId{"clip_v1"}, cuts, /*splitLinkedClips=*/true, &appliedCuts),
        project).hasValue());
    EXPECT_EQ(appliedCuts, 3U);
    EXPECT_EQ(project.sequences.at(seq.id).tracks[0].clips.size(), 4U);
    EXPECT_EQ(project.sequences.at(seq.id).tracks[1].clips.size(), 4U);

    // Single `Ctrl+Z` restores exact 1-clip linked timeline!
    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project.sequences.at(seq.id).tracks, beforeSceneSplit.sequences.at(seq.id).tracks);
    ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_EQ(project.sequences.at(seq.id).tracks[0].clips.size(), 4U);
}

TEST(VfxAndStabilizationCoreTest, TimeRemapOpticalFlowEnumAndMicrosecondSubframeMapping) {
    TimeRemap tr;
    tr.mode = TimeRemapMode::Constant;
    tr.rate = 0.5; // Half-speed slow motion
    tr.frameBlend = FrameBlendMode::OpticalFlow;

    const RationalTime srcIn{0, kRate30};
    const RationalTime clipDur{60, kRate30};
    const RationalTime localFrame1{1, kRate30}; // 1/30 s into clip -> 0.5/30 s in source!

    const RationalTime exactPts = tr.mapToExactSourceTime(localFrame1, srcIn, clipDur);
    EXPECT_EQ(exactPts.rate(), (Rational{1000000, 1}));
    EXPECT_NEAR(exactPts.toSecondsDouble(), 0.5 / 30.0, 2e-6);
}

} // namespace
} // namespace cutpro::core
