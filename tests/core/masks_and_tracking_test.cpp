#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/mask_commands.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::core {
namespace {

TEST(MasksAndTrackingCoreTest,
     JsonAndTemplateRoundTripPreservesRectEllipseBezierAnimatedKeyframesTrackerBindingAndEffectMasks) {
    Project proj;
    proj.name = "Masks & Tracking Schema Test";

    MediaAsset vidAsset;
    vidAsset.id = AssetId{"asset_v1"};
    vidAsset.name = "subject.mp4";
    vidAsset.filePath = "C:/Users/LocalSecret/Videos/subject.mp4";
    vidAsset.duration = RationalTime{120, kRate30};
    VideoStreamInfo vInfo;
    vInfo.width = 1920;
    vInfo.height = 1080;
    vInfo.nominalFps = kRate30;
    vInfo.pixelFormat = "nv12";
    vInfo.colorSpace = ColorSpace::bt709Limited();
    vidAsset.video = vInfo;
    proj.assets.emplace(vidAsset.id, vidAsset);

    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.name = "Main";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;

    Clip mediaClip;
    mediaClip.id = ClipId{"c_vid"};
    mediaClip.name = "Subject";
    mediaClip.source = MediaClipSource{vidAsset.id};
    mediaClip.timelineStart = RationalTime{0, kRate30};
    mediaClip.duration = RationalTime{90, kRate30};

    // 1. Rectangle mask with custom feather, negative expansion, invert, opacity
    Mask mRect = makeDefaultRectMask(MaskId{"m_rect"}, "Vignette Box", RectF{0.15f, 0.10f, 0.70f, 0.80f});
    mRect.combineMode = MaskCombineMode::Add;
    mRect.inverted = true;
    mRect.feather.setStaticValue(42.5f);
    mRect.expansion.setStaticValue(-14.0f);
    mRect.opacity.setStaticValue(0.85f);

    // 2. Subtract Ellipse mask
    Mask mEll = makeDefaultEllipseMask(MaskId{"m_ell"}, "Center Cutout", RectF{0.35f, 0.30f, 0.30f, 0.40f});
    mEll.combineMode = MaskCombineMode::Subtract;

    // 3. Closed animated Bezier mask + TrackerBinding (`PositionScaleRotation`, ROI, offset, range)
    Mask mBezClosed = makeDefaultPolygonBezierMask(MaskId{"m_bez_closed"}, "Tracked Face");
    mBezClosed.combineMode = MaskCombineMode::Intersect;
    const BezierPath bpStart = mBezClosed.path.staticValue();
    BezierPath bpEnd = bpStart;
    translateBezierPath(bpEnd, Vec2{0.18f, -0.06f});
    mBezClosed.path.upsertKeyframe(
        Keyframe<BezierPath>{RationalTime{0, kRate30}, bpStart, InterpolationMode::Linear});
    mBezClosed.path.upsertKeyframe(
        Keyframe<BezierPath>{RationalTime{30, kRate30}, bpEnd, InterpolationMode::Linear});
    mBezClosed.feather.upsertKeyframe(
        Keyframe<float>{RationalTime{0, kRate30}, 12.0f, InterpolationMode::Linear});
    mBezClosed.feather.upsertKeyframe(
        Keyframe<float>{RationalTime{30, kRate30}, 36.0f, InterpolationMode::Linear});

    TrackerBinding binding;
    binding.trackerId = "trk_01";
    binding.mode = TrackerBindingMode::PositionScaleRotation;
    binding.syncFlagsFromMode();
    binding.referenceOffset = Vec2{0.025f, -0.015f};
    binding.roiRect = RectF{0.28f, 0.22f, 0.24f, 0.30f};
    binding.keyframeRange = TimeRange{RationalTime{0, kRate30}, RationalTime{30, kRate30}};
    Transform2D trkXf;
    trkXf.positionX.upsertKeyframe(Keyframe<float>{RationalTime{30, kRate30}, 0.36f});
    binding.trackedTransform = trkXf;
    mBezClosed.trackerBinding = binding;

    // 4. Open Bezier stroke mask (`closed == false`)
    Mask mBezOpen;
    mBezOpen.id = MaskId{"m_bez_open"};
    mBezOpen.name = "Open Stroke";
    mBezOpen.shapeType = MaskShapeType::BezierPath;
    BezierPath openPath;
    openPath.closed = false;
    appendBezierVertex(openPath, Vec2{0.1f, 0.2f}, Vec2{0.05f, 0.0f});
    appendBezierVertex(openPath, Vec2{0.8f, 0.7f}, Vec2{0.0f, 0.05f});
    mBezOpen.path.setStaticValue(openPath);

    mediaClip.masks = {mRect, mEll, mBezClosed, mBezOpen};

    // 5. EffectInstance carrying its own selective mask!
    EffectInstance fx;
    fx.id = EffectId{"fx_blur_spot"};
    fx.definitionId = "cutpro.filter";
    fx.masks.push_back(makeDefaultEllipseMask(MaskId{"m_fx_1"}, "Effect Spot"));
    mediaClip.effects.push_back(fx);

    v1.clips.push_back(mediaClip);

    // 6. Adjustment Layer track carrying a selective grading mask!
    Track v2;
    v2.id = TrackId{"v2"};
    v2.type = TrackType::Video;
    Clip adjClip;
    adjClip.id = ClipId{"c_adj"};
    adjClip.source = AdjustmentLayerSource{};
    adjClip.timelineStart = RationalTime{0, kRate30};
    adjClip.duration = RationalTime{90, kRate30};
    adjClip.masks.push_back(makeDefaultPolygonBezierMask(MaskId{"m_adj"}, "Selective Grade Window"));
    v2.clips.push_back(adjClip);

    seq.tracks = {v1, v2};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    // Full Project JSON round-trip
    const auto jsonRes = serializeProjectToJson(proj);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;

    const Project& loaded = loadedRes.value();
    const Sequence& lSeq = loaded.sequences.at(seq.id);
    const Clip& lClip = lSeq.tracks[0].clips[0];
    ASSERT_EQ(lClip.masks.size(), 4U);
    EXPECT_EQ(lClip.masks[0], mRect);
    EXPECT_EQ(lClip.masks[1], mEll);
    EXPECT_EQ(lClip.masks[2], mBezClosed);
    EXPECT_EQ(lClip.masks[3], mBezOpen);
    EXPECT_FALSE(lClip.masks[3].path.staticValue().closed);
    ASSERT_TRUE(lClip.masks[2].trackerBinding.has_value());
    EXPECT_EQ(lClip.masks[2].trackerBinding->mode, TrackerBindingMode::PositionScaleRotation);
    EXPECT_NEAR(lClip.masks[2].trackerBinding->roiRect.x, 0.28f, 1e-5f);
    EXPECT_NEAR(lClip.masks[2].trackerBinding->referenceOffset.x, 0.025f, 1e-5f);
    ASSERT_TRUE(lClip.masks[2].trackerBinding->keyframeRange.has_value());
    EXPECT_EQ(lClip.masks[2].trackerBinding->keyframeRange->duration(), RationalTime(30, kRate30));

    // Interpolated Bezier path at midpoint `t = 15/30s` (`u = 0.5`)
    const BezierPath midPath = lClip.masks[2].path.evaluate(RationalTime{15, kRate30});
    ASSERT_EQ(midPath.vertices.size(), bpStart.vertices.size());
    EXPECT_NEAR(midPath.vertices[0].position.x, bpStart.vertices[0].position.x + 0.09f, 1e-4f);
    EXPECT_NEAR(lClip.masks[2].feather.evaluate(RationalTime{15, kRate30}), 24.0f, 1e-3f);

    ASSERT_EQ(lClip.effects.size(), 1U);
    ASSERT_EQ(lClip.effects[0].masks.size(), 1U);
    EXPECT_EQ(lClip.effects[0].masks[0].name, "Effect Spot");
    ASSERT_EQ(lSeq.tracks[1].clips[0].masks.size(), 1U);
    EXPECT_EQ(lSeq.tracks[1].clips[0].masks[0].name, "Selective Grade Window");

    // `.cptpl` Template export -> JSON -> instantiate round-trip (strips local C:/Users path!)
    TemplateManifest manifest;
    manifest.isTemplate = true;
    manifest.templateId = "tpl_masked_hero";
    manifest.templateName = "Masked Hero";
    PlaceholderSlot slot;
    slot.id = PlaceholderId{"slot_1"};
    slot.label = "Main Clip";
    slot.boundClipId = mediaClip.id;
    slot.expectedMediaType = PlaceholderMediaType::Video;
    slot.targetDuration = mediaClip.duration;
    manifest.placeholders = {slot};

    const auto tplPkgRes = exportProjectToTemplate(proj, manifest);
    ASSERT_TRUE(tplPkgRes.hasValue()) << tplPkgRes.error().message;
    const auto tplJsonRes = serializeTemplateToJson(tplPkgRes.value());
    ASSERT_TRUE(tplJsonRes.hasValue()) << tplJsonRes.error().message;
    EXPECT_EQ(tplJsonRes.value().find("LocalSecret"), std::string::npos);

    const auto tplLoaded = deserializeTemplateFromJson(tplJsonRes.value());
    ASSERT_TRUE(tplLoaded.hasValue()) << tplLoaded.error().message;
    const auto instProj = instantiateTemplate(tplLoaded.value());
    ASSERT_TRUE(instProj.hasValue()) << instProj.error().message;

    const Clip& instClip = instProj.value().sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_EQ(instClip.masks.size(), 4U);
    EXPECT_EQ(instClip.effects[0].masks.size(), 1U);
    EXPECT_EQ(instProj.value().sequences.at(seq.id).tracks[1].clips[0].masks.size(), 1U);
}

TEST(MasksAndTrackingCoreTest,
     MaskOpsVertexHandlesSmoothCornerBoundsAndSimilarityTrackingBake) {
    Mask poly;
    poly.id = MaskId{"m_poly"};
    poly.name = "Poly";
    poly.shapeType = MaskShapeType::BezierPath;
    poly.path.setStaticValue(convertRectMaskToBezierPath(RectF{0.20f, 0.30f, 0.40f, 0.20f}, false));

    BezierPath bp = poly.path.staticValue();
    ASSERT_EQ(bp.vertices.size(), 4U);
    EXPECT_TRUE(bp.closed);

    const RectF bounds = computeBezierPathBounds(bp);
    EXPECT_NEAR(bounds.x, 0.20f, 1e-5f);
    EXPECT_NEAR(bounds.y, 0.30f, 1e-5f);
    EXPECT_NEAR(bounds.width, 0.40f, 1e-5f);
    EXPECT_NEAR(bounds.height, 0.20f, 1e-5f);

    const Vec2 center = computeBezierPathCentroid(bp);
    EXPECT_NEAR(center.x, 0.40f, 1e-5f);
    EXPECT_NEAR(center.y, 0.40f, 1e-5f);

    // Smooth handle drag mirrors opposite tangent (`mirrorOppositeSmooth = true`)
    ASSERT_TRUE(setBezierVertexHandle(bp, 0, /*isOutHandle=*/true, Vec2{0.08f, -0.04f}, true));
    EXPECT_NEAR(bp.vertices[0].outTangent.x, 0.08f, 1e-5f);
    EXPECT_NEAR(bp.vertices[0].inTangent.x, -0.08f, 1e-5f);
    EXPECT_NEAR(bp.vertices[0].inTangent.y, 0.04f, 1e-5f);

    // Broken handle drag (`Alt`, `mirrorOppositeSmooth = false`) leaves opposite tangent untouched
    ASSERT_TRUE(setBezierVertexHandle(bp, 0, /*isOutHandle=*/true, Vec2{0.02f, 0.09f}, false));
    EXPECT_NEAR(bp.vertices[0].outTangent.x, 0.02f, 1e-5f);
    EXPECT_NEAR(bp.vertices[0].inTangent.x, -0.08f, 1e-5f);

    // Double-click smooth/corner toggle collapses handles to crisp corner, then restores smooth handles
    ASSERT_TRUE(toggleBezierVertexSmoothCorner(bp, 0));
    EXPECT_NEAR(bp.vertices[0].inTangent.x, 0.0f, 1e-6f);
    EXPECT_NEAR(bp.vertices[0].outTangent.x, 0.0f, 1e-6f);
    ASSERT_TRUE(toggleBezierVertexSmoothCorner(bp, 0));
    EXPECT_GT(std::hypot(bp.vertices[0].outTangent.x, bp.vertices[0].outTangent.y), 0.01f);

    // Bake similarity motion samples into Bezier mask & attached Clip Transform2D
    const std::vector<SimilarityDelta2D> samples = {
        SimilarityDelta2D{RationalTime{0, kRate30}, Vec2{0.0f, 0.0f}, 1.0f, 0.0f, 1.0f, false},
        SimilarityDelta2D{RationalTime{10, kRate30}, Vec2{0.25f, -0.10f}, 1.20f, 15.0f, 0.96f, false},
    };

    bakeTrackedKeyframesIntoMask(poly,
                                 RationalTime{0, kRate30},
                                 Vec2{0.40f, 0.40f},
                                 RectF{0.25f, 0.25f, 0.30f, 0.30f},
                                 samples,
                                 TrackerBindingMode::PositionScaleRotation,
                                 16.0f / 9.0f);
    EXPECT_TRUE(poly.path.isAnimated());
    const BezierPath trackedAt10 = poly.path.evaluate(RationalTime{10, kRate30});
    const Vec2 trackedCenter10 = computeBezierPathCentroid(trackedAt10);
    EXPECT_NEAR(trackedCenter10.x, 0.65f, 1e-4f);
    EXPECT_NEAR(trackedCenter10.y, 0.30f, 1e-4f);

    Clip trackedSrcClip;
    trackedSrcClip.id = ClipId{"c_src"};
    trackedSrcClip.timelineStart = RationalTime{0, kRate30};
    trackedSrcClip.duration = RationalTime{60, kRate30};

    Clip stickerClip;
    stickerClip.id = ClipId{"c_sticker"};
    stickerClip.timelineStart = RationalTime{0, kRate30};
    stickerClip.duration = RationalTime{60, kRate30};
    stickerClip.transform.position.setStaticValue(Vec2{0.10f, -0.20f});
    stickerClip.transform.scale.setStaticValue(Vec2{0.50f, 0.50f});
    stickerClip.transform.rotationDegrees.setStaticValue(5.0f);

    bakeTrackedKeyframesIntoClipTransform(stickerClip,
                                          trackedSrcClip,
                                          RationalTime{0, kRate30},
                                          samples,
                                          TrackerBindingMode::PositionScaleRotation);
    const Vec2 evalPos = stickerClip.transform.evaluatePosition(RationalTime{10, kRate30});
    const Vec2 evalScale = stickerClip.transform.evaluateScale(RationalTime{10, kRate30});
    const float evalRot = stickerClip.transform.rotationDegrees.evaluate(RationalTime{10, kRate30});
    // UV delta `(0.25, -0.10)` maps 1:1 to `Transform2D::position` canvas units (`compositor.vert`)!
    EXPECT_NEAR(evalPos.x, 0.10f + 0.25f, 1e-4f);
    EXPECT_NEAR(evalPos.y, -0.20f - 0.10f, 1e-4f);
    EXPECT_NEAR(evalScale.x, 0.50f * 1.20f, 1e-4f);
    EXPECT_NEAR(evalRot, 5.0f + 15.0f, 1e-4f);
}

TEST(MasksAndTrackingCoreTest,
     EditClipMasksCommandSupportsUndoRedoDragMergeAndAtomicAttachedTransform) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_1"};

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    Clip baseClip;
    baseClip.id = ClipId{"c_base"};
    baseClip.duration = RationalTime{60, kRate30};
    EffectInstance fx;
    fx.id = EffectId{"fx_1"};
    fx.definitionId = "cutpro.filter";
    baseClip.effects.push_back(fx);
    v1.clips.push_back(baseClip);

    Track v2;
    v2.id = TrackId{"v2"};
    v2.type = TrackType::Video;
    Clip stickerClip;
    stickerClip.id = ClipId{"c_sticker"};
    stickerClip.duration = RationalTime{60, kRate30};
    v2.clips.push_back(stickerClip);

    seq.tracks = {v1, v2};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    CommandStack stack{32};

    // 1. Coalesced slider drag (`mergeKey = "mask.feather.1"`) collapses 3 steps into 1 Undo entry!
    for (float fVal : {10.0f, 25.0f, 48.0f}) {
        Mask m = makeDefaultRectMask(MaskId{"m1"}, "Mask 1");
        m.feather.setStaticValue(fVal);
        ASSERT_TRUE(stack
                        .execute(std::make_unique<EditClipMasksCommand>(
                                     seq.id, baseClip.id, MaskList{m}, "mask.feather.1", "Drag Feather"),
                                 proj)
                        .hasValue());
    }
    EXPECT_EQ(stack.undoCount(), 1U);
    EXPECT_NEAR(proj.sequences.at(seq.id).tracks[0].clips[0].masks[0].feather.staticValue(), 48.0f, 1e-4f);

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[0].clips[0].masks.empty());
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_EQ(proj.sequences.at(seq.id).tracks[0].clips[0].masks.size(), 1U);

    // 2. Effect-level mask command undo/redo
    Mask fxMask = makeDefaultEllipseMask(MaskId{"m_fx"}, "FX Ellipse");
    ASSERT_TRUE(stack
                    .execute(std::make_unique<EditClipMasksCommand>(
                                 seq.id, baseClip.id, MaskList{fxMask}, "", "Set Effect Mask", fx.id),
                             proj)
                    .hasValue());
    EXPECT_EQ(proj.sequences.at(seq.id).tracks[0].clips[0].effects[0].masks.size(), 1U);
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[0].clips[0].effects[0].masks.empty());

    // 3. Atomic tracked mask + attached Sticker Transform2D undo/redo in ONE step!
    Mask trackedMask = proj.sequences.at(seq.id).tracks[0].clips[0].masks[0];
    TrackerBinding tb;
    tb.trackerId = "trk";
    tb.mode = TrackerBindingMode::Position;
    tb.syncFlagsFromMode();
    trackedMask.trackerBinding = tb;
    Transform2D trackedStickerXf;
    trackedStickerXf.positionX.upsertKeyframe(Keyframe<float>{RationalTime{15, kRate30}, 0.42f});

    ASSERT_TRUE(stack
                    .execute(std::make_unique<EditClipMasksCommand>(seq.id,
                                                                    baseClip.id,
                                                                    MaskList{trackedMask},
                                                                    "",
                                                                    "Track Mask + Sticker",
                                                                    EffectId{},
                                                                    stickerClip.id,
                                                                    trackedStickerXf),
                             proj)
                    .hasValue());
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[0].clips[0].masks[0].trackerBinding.has_value());
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[1].clips[0].transform.positionX.isAnimated());

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_FALSE(proj.sequences.at(seq.id).tracks[0].clips[0].masks[0].trackerBinding.has_value());
    EXPECT_FALSE(proj.sequences.at(seq.id).tracks[1].clips[0].transform.positionX.isAnimated());
}

} // namespace
} // namespace cutpro::core
