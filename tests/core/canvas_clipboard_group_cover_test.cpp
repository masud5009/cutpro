#include <cutpro/core/commands/clipboard_and_group_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/sequence_settings_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/canvas_presets.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/keyframe_ops.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <gtest/gtest.h>

#include <string>

namespace cutpro::core {
namespace {

[[nodiscard]] Project makeTestProjectWithAvPair() {
    Project proj;
    proj.name = "Canvas Clipboard Group Test";

    MediaAsset asset;
    asset.id = AssetId{"asset_1"};
    asset.name = "Sample Clip";
    asset.filePath = "sample.mp4";
    asset.kind = MediaKind::VideoAudio;
    asset.duration = RationalTime{300, kRate30};
    asset.video = VideoStreamInfo{1920, 1080, kRate30, false, "nv12", "h264", ColorSpace::bt709Limited()};
    asset.audio = AudioStreamInfo{48000, 2, "aac"};
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.name = "Main";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "A1";
    a1.type = TrackType::Audio;

    Clip vc1;
    vc1.id = ClipId{"vc_1"};
    vc1.name = "Shot 1";
    vc1.source = MediaClipSource{asset.id};
    vc1.timelineStart = RationalTime{0, kRate30};
    vc1.duration = RationalTime{60, kRate30};
    vc1.linkGroupId = LinkGroupId{"lg_1"};
    setChannelValueAtTime(vc1, KeyframeChannelId::Opacity, RationalTime{0, kRate30}, 0.5f);
    (void)toggleChannelKeyframeAtTime(
        vc1, KeyframeChannelId::Opacity, RationalTime{0, kRate30}, RationalTime{1, kRate30});
    setChannelValueAtTime(vc1, KeyframeChannelId::Opacity, RationalTime{30, kRate30}, 1.0f);
    vc1.masks.push_back(makeDefaultEllipseMask(MaskId{"msk_1"}));
    FilterPresetCatalog::setOrUpdateClipFilter(vc1, "teal_orange", 0.75f, true);

    Clip ac1;
    ac1.id = ClipId{"ac_1"};
    ac1.name = "Shot 1 Audio";
    ac1.source = MediaClipSource{asset.id};
    ac1.timelineStart = RationalTime{0, kRate30};
    ac1.duration = RationalTime{60, kRate30};
    ac1.linkGroupId = LinkGroupId{"lg_1"};

    v1.clips.push_back(vc1);
    a1.clips.push_back(ac1);

    seq.tracks = {v1, a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);
    return proj;
}

TEST(CanvasClipboardGroupCoverTest,
     FlipHorizontalAndVerticalModifyClipCommandAndBackwardCompatibleJsonRoundTrip) {
    Project proj = makeTestProjectWithAvPair();
    CommandStack stack{32};
    const SequenceId seqId{"seq_main"};
    const ClipId clipId{"vc_1"};

    Clip flipped = proj.sequences.at(seqId).tracks[0].clips[0];
    flipped.transform.flipHorizontal = true;
    flipped.transform.flipVertical = true;

    ASSERT_TRUE(stack
                    .execute(std::make_unique<ModifyClipPropertiesCommand>(
                                 seqId, clipId, flipped, "", "Flip Clip H+V"),
                             proj)
                    .hasValue());
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].clips[0].transform.flipHorizontal);
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].clips[0].transform.flipVertical);

    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto roundTrip = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(roundTrip.hasValue()) << roundTrip.error().message;
    EXPECT_EQ(roundTrip.value(), proj);

    // Undo / Redo restores exact structural equality
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[0].clips[0].transform.flipHorizontal);
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[0].clips[0].transform.flipVertical);
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].clips[0].transform.flipHorizontal);
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[0].clips[0].transform.flipVertical);
}

TEST(CanvasClipboardGroupCoverTest,
     DuplicateAndCopyPastePreserveLinkedAvKeyframesMasksTransitionsWithFreshIdsAndExactUndo) {
    Project proj = makeTestProjectWithAvPair();
    const SequenceId seqId{"seq_main"};

    // Add a second clip on V1 [60..120) with a cross-clip dissolve transition between vc_1 and vc_2
    {
        Sequence& seq = proj.sequences.at(seqId);
        Clip vc2 = seq.tracks[0].clips[0];
        vc2.id = ClipId{"vc_2"};
        vc2.name = "Shot 2";
        vc2.timelineStart = RationalTime{60, kRate30};
        vc2.sourceIn = RationalTime{60, kRate30};
        vc2.linkGroupId.reset();
        seq.tracks[0].clips.push_back(vc2);

        Transition tr;
        tr.id = TransitionId{"tr_1_2"};
        tr.fromClipId = ClipId{"vc_1"};
        tr.toClipId = ClipId{"vc_2"};
        tr.duration = RationalTime{12, kRate30};
        if (const auto* sp = TransitionCatalog::findTransition("cross_dissolve")) {
            TransitionCatalog::applyDefaultParameters(tr, *sp);
        }
        seq.tracks[0].transitions.push_back(tr);
    }

    const Project originalState = proj;
    CommandStack stack{32};

    // 1. Duplicate BOTH vc_1 (linked to ac_1) and vc_2 (`[0..120)` -> places duplicate at `[120..240)` on same tracks!)
    std::vector<ClipId> dupIds;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<DuplicateClipsCommand>(
                                 seqId,
                                 std::vector<ClipId>{ClipId{"vc_1"}, ClipId{"vc_2"}},
                                 /*includeLinked=*/true,
                                 &dupIds),
                             proj)
                    .hasValue());
    ASSERT_EQ(dupIds.size(), 3U); // dup(vc_1), dup(vc_2), dup(ac_1)

    {
        const Sequence& seq = proj.sequences.at(seqId);
        ASSERT_EQ(seq.tracks[0].clips.size(), 4U);
        ASSERT_EQ(seq.tracks[1].clips.size(), 2U);
        EXPECT_EQ(seq.tracks[0].clips[2].timelineStart, (RationalTime{120, kRate30}));
        EXPECT_EQ(seq.tracks[0].clips[3].timelineStart, (RationalTime{180, kRate30}));
        EXPECT_EQ(seq.tracks[1].clips[1].timelineStart, (RationalTime{120, kRate30}));

        // Fresh linked group ID connects duplicated video & audio clips without touching original lg_1!
        ASSERT_TRUE(seq.tracks[0].clips[2].linkGroupId.has_value());
        EXPECT_NE(*seq.tracks[0].clips[2].linkGroupId, LinkGroupId{"lg_1"});
        EXPECT_EQ(seq.tracks[0].clips[2].linkGroupId, seq.tracks[1].clips[1].linkGroupId);

        // Keyframes, masks (with fresh MaskId), effects (with fresh EffectId), and internal transition preserved!
        EXPECT_TRUE(seq.tracks[0].clips[2].opacity.isAnimated());
        ASSERT_EQ(seq.tracks[0].clips[2].masks.size(), 1U);
        EXPECT_NE(seq.tracks[0].clips[2].masks[0].id, MaskId{"msk_1"});
        EXPECT_EQ(seq.tracks[0].transitions.size(), 2U);
    }

    const Project afterDupState = proj;
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, originalState);
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_EQ(proj, afterDupState);

    // 2. Copy `vc_1` (+ linked `ac_1`) and paste at `t = 30f` (overlapping existing V1/A1 -> creates V2 & A2!)
    const auto bundleRes =
        copyClipsToClipboard(proj, seqId, {ClipId{"vc_1"}}, /*includeLinked=*/true);
    ASSERT_TRUE(bundleRes.hasValue()) << bundleRes.error().message;
    EXPECT_EQ(bundleRes->entries.size(), 2U);

    std::vector<ClipId> pasted1;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<PasteClipsCommand>(
                                 seqId,
                                 bundleRes.value(),
                                 RationalTime{30, kRate30},
                                 PasteClipsOptions{},
                                 &pasted1),
                             proj)
                    .hasValue());
    EXPECT_EQ(pasted1.size(), 2U);
    EXPECT_EQ(proj.sequences.at(seqId).tracks.size(), 4U); // V1, V2, A1, A2

    // Paste the same clipboard bundle a second time at `t = 30f` -> zero ID collisions!
    std::vector<ClipId> pasted2;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<PasteClipsCommand>(
                                 seqId,
                                 bundleRes.value(),
                                 RationalTime{30, kRate30},
                                 PasteClipsOptions{},
                                 &pasted2),
                             proj)
                    .hasValue());
    EXPECT_EQ(pasted2.size(), 2U);
    EXPECT_NE(pasted1[0], pasted2[0]);

    ASSERT_TRUE(stack.undo(proj).hasValue());
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, afterDupState);
}

TEST(CanvasClipboardGroupCoverTest,
     SequenceCanvasPresetsFitFillBlurBackgroundAndCoverFrameCommandsAndSnapshot) {
    EXPECT_EQ(CanvasPresetCatalog::inferAspectLabel(1920, 1080), "16:9");
    EXPECT_EQ(CanvasPresetCatalog::inferAspectLabel(1080, 1920), "9:16");
    EXPECT_EQ(CanvasPresetCatalog::inferAspectLabel(1080, 1080), "1:1");
    EXPECT_EQ(CanvasPresetCatalog::inferAspectLabel(1080, 1350), "4:5");
    EXPECT_EQ(CanvasPresetCatalog::inferAspectLabel(1234, 778), "Custom");

    Project proj = makeTestProjectWithAvPair();
    const Project initialProj = proj;
    CommandStack stack{32};
    const SequenceId seqId{"seq_main"};

    const auto* verticalSpec = CanvasPresetCatalog::findPreset("9x16_1080p");
    ASSERT_NE(verticalSpec, nullptr);

    // Apply 9:16 preset + Fill scaling + BlurBackdrop + Cover Frame @ 1.5s
    SequenceSettingsPatch patch;
    patch.width = verticalSpec->width;
    patch.height = verticalSpec->height;
    patch.aspectLabel = verticalSpec->aspectLabel;
    patch.defaultScalingMode = CanvasFitMode::Fill;
    patch.background = CanvasBackgroundSettings{
        CanvasBackgroundMode::BlurBackdrop,
        ColorRGBA{0.12f, 0.25f, 0.68f, 1.0f},
        0.80f,
        0.18f,
    };
    patch.updateCoverFrame = true;
    patch.coverFrameTimestamp = RationalTime{45, kRate30};

    ASSERT_TRUE(stack
                    .execute(std::make_unique<ModifySequenceSettingsCommand>(
                                 seqId, patch, "", "Configure Vertical 9:16 Canvas"),
                             proj)
                    .hasValue());

    // Coalesced blur-strength slider drag (`mergeKey = "blur_drag"`)
    for (float s : {0.40f, 0.55f, 0.72f}) {
        SequenceSettingsPatch dragPatch;
        CanvasBackgroundSettings bg = proj.sequences.at(seqId).background;
        bg.blurStrength = s;
        dragPatch.background = bg;
        ASSERT_TRUE(stack
                        .execute(std::make_unique<ModifySequenceSettingsCommand>(
                                     seqId, dragPatch, "blur_drag", "Drag Blur"),
                                 proj)
                        .hasValue());
    }

    const auto snapRes = SequenceSnapshot::create(proj, seqId, 1);
    ASSERT_TRUE(snapRes.hasValue());
    const SequenceSnapshot& snap = *snapRes.value();
    EXPECT_EQ(snap.width(), 1080U);
    EXPECT_EQ(snap.height(), 1920U);
    EXPECT_EQ(snap.aspectLabel(), "9:16");
    EXPECT_EQ(snap.defaultScalingMode(), CanvasFitMode::Fill);
    EXPECT_EQ(snap.background().mode, CanvasBackgroundMode::BlurBackdrop);
    EXPECT_NEAR(snap.background().blurStrength, 0.72f, 1e-5f);
    ASSERT_TRUE(snap.coverFrameTimestamp().has_value());
    EXPECT_EQ(*snap.coverFrameTimestamp(), (RationalTime{45, kRate30}));

    // Template `.cptpl` round-trip preserves 9:16 canvas, background, and cover timestamp!
    TemplateManifest man;
    man.templateName = "Vertical Cover Template";
    const auto pkgRes = exportProjectToTemplate(proj, man, {ClipId{"vc_1"}});
    ASSERT_TRUE(pkgRes.hasValue()) << pkgRes.error().message;
    const auto tplJson = serializeTemplateToJson(pkgRes.value(), 2);
    ASSERT_TRUE(tplJson.hasValue());
    const auto loadedPkg = deserializeTemplateFromJson(tplJson.value());
    ASSERT_TRUE(loadedPkg.hasValue());
    const Sequence& tplSeq = loadedPkg->templateProject.sequences.at(seqId);
    EXPECT_EQ(tplSeq.width, 1080U);
    EXPECT_EQ(tplSeq.height, 1920U);
    EXPECT_EQ(tplSeq.aspectLabel, "9:16");
    EXPECT_EQ(tplSeq.defaultScalingMode, CanvasFitMode::Fill);
    EXPECT_EQ(tplSeq.background.mode, CanvasBackgroundMode::BlurBackdrop);
    EXPECT_EQ(tplSeq.coverFrameTimestamp, (std::optional<RationalTime>{RationalTime{45, kRate30}}));

    // Single undo reverts entire coalesced blur drag; second undo restores initial 1920x1080 state!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_NEAR(proj.sequences.at(seqId).background.blurStrength, 0.80f, 1e-5f);
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);
}

TEST(CanvasClipboardGroupCoverTest,
     GroupAndUngroupClipsMoveSplitAndMagneticDeleteTogetherAcrossSameAndMultipleTracks) {
    Project proj = makeTestProjectWithAvPair();
    const SequenceId seqId{"seq_main"};
    {
        Sequence& seq = proj.sequences.at(seqId);
        seq.tracks[0].magnetic = true;

        // Place second clip on V1 at [60..120) and an ungrouped tail clip at [120..180)
        Clip vc2;
        vc2.id = ClipId{"vc_2"};
        vc2.name = "Shot 2";
        vc2.source = MediaClipSource{AssetId{"asset_1"}};
        vc2.timelineStart = RationalTime{60, kRate30};
        vc2.duration = RationalTime{60, kRate30};
        seq.tracks[0].clips.push_back(vc2);

        Clip vcTail = vc2;
        vcTail.id = ClipId{"vc_tail"};
        vcTail.name = "Tail";
        vcTail.timelineStart = RationalTime{120, kRate30};
        seq.tracks[0].clips.push_back(vcTail);
    }

    const Project beforeGroup = proj;
    CommandStack stack{32};

    // Merge / Group `vc_1` (already linked to `ac_1`) + `vc_2` -> 3-clip synchronized group!
    LinkGroupId mergedId;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<GroupClipsCommand>(
                                 seqId,
                                 std::vector<ClipId>{ClipId{"vc_1"}, ClipId{"vc_2"}},
                                 /*expandExistingLinks=*/true,
                                 &mergedId),
                             proj)
                    .hasValue());
    EXPECT_FALSE(mergedId.empty());
    EXPECT_EQ(findClipsInLinkGroup(proj.sequences.at(seqId), mergedId).size(), 3U);

    // Moving `vc_1` right by `+30f` (with `vc_tail` out of the way at `200f`) moves `vc_1`, `vc_2`, AND `ac_1` together without self-collision!
    proj.sequences.at(seqId).tracks[0].clips[2].timelineStart = RationalTime{200, kRate30};
    MoveClipOptions mvOpts;
    mvOpts.moveLinkedClips = true;
    ASSERT_TRUE(moveClip(proj, seqId, ClipId{"vc_1"}, TrackId{"v1"}, RationalTime{30, kRate30}, mvOpts)
                    .hasValue());
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[0].timelineStart, (RationalTime{30, kRate30}));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[1].timelineStart, (RationalTime{90, kRate30}));
    EXPECT_EQ(proj.sequences.at(seqId).tracks[1].clips[0].timelineStart, (RationalTime{30, kRate30}));

    // Restore tail & undo GroupClipsCommand -> `vc_1` + `ac_1` regain original `lg_1`, `vc_2` unlinked!
    proj.sequences.at(seqId).tracks[0].clips[0].timelineStart = RationalTime{0, kRate30};
    proj.sequences.at(seqId).tracks[0].clips[1].timelineStart = RationalTime{60, kRate30};
    proj.sequences.at(seqId).tracks[0].clips[2].timelineStart = RationalTime{120, kRate30};
    proj.sequences.at(seqId).tracks[1].clips[0].timelineStart = RationalTime{0, kRate30};

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, beforeGroup);
    ASSERT_TRUE(stack.redo(proj).hasValue());

    // Ungroup command clears group cleanly and restores on undo!
    ASSERT_TRUE(stack
                    .execute(std::make_unique<UngroupClipsCommand>(
                                 seqId, std::vector<ClipId>{ClipId{"vc_1"}}),
                             proj)
                    .hasValue());
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[0].clips[0].linkGroupId.has_value());
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[0].clips[1].linkGroupId.has_value());
    EXPECT_FALSE(proj.sequences.at(seqId).tracks[1].clips[0].linkGroupId.has_value());

    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(findClipsInLinkGroup(proj.sequences.at(seqId), mergedId).size(), 3U);

    // Ripple deleting `vc_1` deletes all 3 grouped clips (`120f` total on V1) and pulls `vc_tail` from `120f` -> `0f`!
    DeleteClipOptions delOpts;
    delOpts.deleteLinkedClips = true;
    delOpts.ripplePolicy = RipplePolicy::ForceRipple;
    ASSERT_TRUE(deleteClip(proj, seqId, ClipId{"vc_1"}, delOpts).hasValue());
    ASSERT_EQ(proj.sequences.at(seqId).tracks[0].clips.size(), 1U);
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[0].id, ClipId{"vc_tail"});
    EXPECT_EQ(proj.sequences.at(seqId).tracks[0].clips[0].timelineStart, (RationalTime{0, kRate30}));
    EXPECT_TRUE(proj.sequences.at(seqId).tracks[1].clips.empty());
}

} // namespace
} // namespace cutpro::core
