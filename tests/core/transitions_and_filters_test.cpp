#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/project_commands.h>
#include <cutpro/core/commands/timeline_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/transition_handle_validator.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <set>
#include <string>

namespace {

using namespace cutpro::core;

MediaAsset makeVideoAsset(const char* id, int durationFrames, Rational fps = kRate30) {
    MediaAsset a;
    a.id = AssetId{id};
    a.name = id;
    a.filePath = "D:/media/test_clip.mp4";
    a.kind = MediaKind::Video;
    a.duration = RationalTime{durationFrames, fps};
    a.video = VideoStreamInfo{1920, 1080, fps, false, "nv12", "h264", ColorSpace::bt709Limited()};
    return a;
}

Clip makeMediaClip(const char* clipId,
                   const char* assetId,
                   int timelineStartFrame,
                   int durationFrames,
                   int sourceInFrame,
                   Rational fps = kRate30) {
    Clip c;
    c.id = ClipId{clipId};
    c.name = clipId;
    c.source = MediaClipSource{AssetId{assetId}};
    c.timelineStart = RationalTime{timelineStartFrame, fps};
    c.duration = RationalTime{durationFrames, fps};
    c.sourceIn = RationalTime{sourceInFrame, fps};
    return c;
}

TEST(TransitionsAndFiltersCoreTest, TransitionAndFilterCatalogIntegrityAndParameterRoundTrip) {
    // 1. Transition Catalog: 33 built-in specs (`0..32`), the original eleven at modes `0..10`
    const auto& transitions = TransitionCatalog::builtInTransitions();
    ASSERT_EQ(transitions.size(), 33u);

    std::set<std::string> seenIds;
    std::set<std::string> seenCanonicalIds;
    std::set<int> seenModes;
    for (const auto& spec : transitions) {
        EXPECT_FALSE(spec.id.empty());
        EXPECT_FALSE(spec.canonicalId.empty());
        EXPECT_FALSE(spec.displayName.empty());
        EXPECT_FALSE(TransitionCatalog::categoryName(spec.category).empty());
        EXPECT_GT(spec.defaultDuration.value(), 0);
        EXPECT_GE(spec.shaderMode, 0);
        EXPECT_LE(spec.shaderMode, TransitionCatalog::kLastShaderMode);

        EXPECT_TRUE(seenIds.insert(spec.id).second) << "Duplicate transition id: " << spec.id;
        EXPECT_TRUE(seenCanonicalIds.insert(spec.canonicalId).second)
            << "Duplicate canonicalId: " << spec.canonicalId;
        EXPECT_TRUE(seenModes.insert(spec.shaderMode).second)
            << "Duplicate shaderMode: " << spec.shaderMode;

        EXPECT_EQ(TransitionCatalog::findTransition(spec.id), &spec);
        EXPECT_EQ(TransitionCatalog::findTransition(spec.canonicalId), &spec);
    }

    EXPECT_NE(TransitionCatalog::findTransition("cross_dissolve"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("dip_to_black"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("dip_to_white"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("wipe_left"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("wipe_right"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("wipe_up"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("wipe_down"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("slide_left"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("slide_right"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("zoom_in"), nullptr);
    EXPECT_NE(TransitionCatalog::findTransition("blur_dissolve"), nullptr);
    EXPECT_EQ(TransitionCatalog::findTransition("non_existent_transition"), nullptr);

    Transition tr;
    const auto* wipeSpec = TransitionCatalog::findTransition("wipe_left");
    ASSERT_NE(wipeSpec, nullptr);
    TransitionCatalog::applyDefaultParameters(tr, *wipeSpec);
    EXPECT_NEAR(TransitionCatalog::readSoftness(tr), wipeSpec->defaultSoftness, 1e-5f);
    TransitionCatalog::writeSoftness(tr, 0.22f);
    EXPECT_NEAR(TransitionCatalog::readSoftness(tr), 0.22f, 1e-5f);

    // 2. Filter Preset Catalog: 33 categorized presets
    const auto& presets = FilterPresetCatalog::builtInPresets();
    ASSERT_EQ(presets.size(), 33u);

    std::set<std::string> seenFilterIds;
    std::set<FilterCategory> seenCategories;
    for (const auto& preset : presets) {
        EXPECT_FALSE(preset.id.empty());
        EXPECT_FALSE(preset.displayName.empty());
        EXPECT_FALSE(FilterPresetCatalog::categoryName(preset.category).empty());
        EXPECT_TRUE(seenFilterIds.insert(preset.id).second) << "Duplicate filter id: " << preset.id;
        seenCategories.insert(preset.category);
        EXPECT_EQ(FilterPresetCatalog::findPreset(preset.id), &preset);
    }
    EXPECT_EQ(seenCategories.size(), 7u);
    EXPECT_EQ(FilterPresetCatalog::findPreset("unknown_filter"), nullptr);

    // Attach, update, evaluate, and remove 1-click filter on `Clip`
    Clip clip = makeMediaClip("c1", "a1", 0, 60, 0);
    EXPECT_FALSE(FilterPresetCatalog::evaluateClipFilter(clip, RationalTime{0, kRate30}).has_value());

    ASSERT_TRUE(FilterPresetCatalog::setOrUpdateClipFilter(clip, "noir_bw", 0.75f, true));
    const auto eval1 = FilterPresetCatalog::evaluateClipFilter(clip, RationalTime{15, kRate30});
    ASSERT_TRUE(eval1.has_value());
    EXPECT_EQ(eval1->presetId, "noir_bw");
    EXPECT_TRUE(eval1->enabled);
    EXPECT_NEAR(eval1->intensity, 0.75f, 1e-5f);
    EXPECT_NEAR(eval1->look.saturation, 0.0f, 1e-5f);

    // Updating replaces in-place rather than duplicating `EffectInstance`
    ASSERT_TRUE(FilterPresetCatalog::setOrUpdateClipFilter(clip, "golden_hour", 0.40f, false));
    EXPECT_EQ(clip.effects.size(), 1u);
    const auto eval2 = FilterPresetCatalog::evaluateClipFilter(clip, RationalTime{15, kRate30});
    ASSERT_TRUE(eval2.has_value());
    EXPECT_EQ(eval2->presetId, "golden_hour");
    EXPECT_FALSE(eval2->enabled);
    EXPECT_NEAR(eval2->intensity, 0.40f, 1e-5f);

    ASSERT_TRUE(FilterPresetCatalog::removeClipFilter(clip));
    EXPECT_FALSE(FilterPresetCatalog::evaluateClipFilter(clip, RationalTime{0, kRate30}).has_value());
    EXPECT_FALSE(FilterPresetCatalog::removeClipFilter(clip));
}

TEST(TransitionsAndFiltersCoreTest, TransitionHandleValidatorMatrixAndHandleSafePtsMapping) {
    AssetLibrary assets;
    // 4.0s (120 frames at 30fps) assets
    assets.emplace(AssetId{"asset_a"}, makeVideoAsset("asset_a", 120));
    assets.emplace(AssetId{"asset_b"}, makeVideoAsset("asset_b", 120));

    // Case 1: Full handles on both clips!
    // Clip A: timeline [0, 60), source [0, 60) -> 60 frames (2.0s) tail handle!
    // Clip B: timeline [60, 120), source [30, 90) -> 30 frames (1.0s) head handle!
    Track track;
    track.id = TrackId{"v1"};
    track.type = TrackType::Video;
    track.clips.push_back(makeMediaClip("c_a", "asset_a", 0, 60, 0));
    track.clips.push_back(makeMediaClip("c_b", "asset_b", 60, 60, 30));

    Transition tr;
    tr.id = TransitionId{"tr_1"};
    tr.fromClipId = ClipId{"c_a"};
    tr.toClipId = ClipId{"c_b"};
    tr.alignment = CutAlignment::Center;
    tr.duration = RationalTime{30, kRate30}; // 1.0s centered ([45, 75))
    tr.shaderId = "cutpro.transition.cross_dissolve";

    const auto fullVal = TransitionHandleValidator::validate(track, assets, tr, kRate30);
    ASSERT_TRUE(fullVal.valid) << fullVal.reason;
    EXPECT_FALSE(fullVal.usedInsufficientHandlesFallback);
    EXPECT_EQ(fullVal.clampedDuration, (RationalTime{30, kRate30}));
    EXPECT_EQ(fullVal.maxClipBoundDuration, (RationalTime{60, kRate30}));
    // Center handle limit = 2 * min(tailA = 60, headB = 30) = 60 frames (clamped to clip bound 60)
    EXPECT_EQ(fullVal.maxHandleSafeDuration, (RationalTime{60, kRate30}));
    EXPECT_EQ(fullVal.activeWindow.start(), (RationalTime{45, kRate30}));
    EXPECT_EQ(fullVal.activeWindow.end(), (RationalTime{75, kRate30}));

    // Case 2: Zero outgoing tail handle (`Clip A` uses [60, 120) up to exact end of `asset_a` = 120f)
    track.clips[0] = makeMediaClip("c_a", "asset_a", 0, 60, 60);
    const auto zeroOutCenter = TransitionHandleValidator::validate(track, assets, tr, kRate30);
    ASSERT_TRUE(zeroOutCenter.valid);
    EXPECT_TRUE(zeroOutCenter.usedInsufficientHandlesFallback);
    EXPECT_EQ(zeroOutCenter.maxHandleSafeDuration, (RationalTime{0, kRate30}));

    // Switching alignment to `CutAlignment::In` (End at Cut `[30, 60)`): outgoing needs 0 tail handle,
    // incoming needs `30f` head handle (`sourceIn = 30f`) -> 100% handle-safe!
    Transition trEndAtCut = tr;
    trEndAtCut.alignment = CutAlignment::In;
    const auto zeroOutButEndAtCut =
        TransitionHandleValidator::validate(track, assets, trEndAtCut, kRate30);
    ASSERT_TRUE(zeroOutButEndAtCut.valid);
    EXPECT_FALSE(zeroOutButEndAtCut.usedInsufficientHandlesFallback);
    EXPECT_EQ(zeroOutButEndAtCut.maxHandleSafeDuration, (RationalTime{30, kRate30}));

    // Case 3: Zero incoming head handle (`Clip B` starts at `sourceIn = 0`)
    track.clips[0] = makeMediaClip("c_a", "asset_a", 0, 60, 0);  // 60f tail handle
    track.clips[1] = makeMediaClip("c_b", "asset_b", 60, 60, 0); // 0f head handle!
    const auto zeroInCenter = TransitionHandleValidator::validate(track, assets, tr, kRate30);
    ASSERT_TRUE(zeroInCenter.valid);
    EXPECT_TRUE(zeroInCenter.usedInsufficientHandlesFallback);
    EXPECT_EQ(zeroInCenter.maxHandleSafeDuration, (RationalTime{0, kRate30}));

    // Switching alignment to `CutAlignment::Out` (Start at Cut `[60, 90)`): incoming needs 0 head handle,
    // outgoing has 60f tail handle -> 100% handle-safe!
    Transition trStartAtCut = tr;
    trStartAtCut.alignment = CutAlignment::Out;
    const auto zeroInButStartAtCut =
        TransitionHandleValidator::validate(track, assets, trStartAtCut, kRate30);
    ASSERT_TRUE(zeroInButStartAtCut.valid);
    EXPECT_FALSE(zeroInButStartAtCut.usedInsufficientHandlesFallback);
    EXPECT_EQ(zeroInButStartAtCut.maxHandleSafeDuration, (RationalTime{60, kRate30}));

    // Case 4: Clip shorter than requested transition duration -> clamps cleanly!
    track.clips[0] = makeMediaClip("c_a", "asset_a", 0, 12, 0);
    track.clips[1] = makeMediaClip("c_b", "asset_b", 12, 40, 30);
    const auto shortClipVal = TransitionHandleValidator::validate(track, assets, tr, kRate30);
    ASSERT_TRUE(shortClipVal.valid);
    EXPECT_EQ(shortClipVal.maxClipBoundDuration, (RationalTime{12, kRate30}));
    EXPECT_EQ(shortClipVal.clampedDuration, (RationalTime{12, kRate30}));

    // Case 5: Constant-speed `2.0x` clip handle scaling & `mapTimelineToHandleSafeSourceTime`
    // Clip A at 2.0x speed: duration = 45f on timeline consumes 90f of source `[0, 90)`, leaving 30f source tail
    // which equals `15f` (`0.5s`) of timeline tail handle!
    Clip fastA = makeMediaClip("c_a", "asset_a", 0, 45, 0);
    fastA.timeRemap.rate = 2.0;
    Clip normB = makeMediaClip("c_b", "asset_b", 45, 60, 30);
    track.clips = {fastA, normB};
    tr.duration = RationalTime{24, kRate30}; // Center [33, 57): needs 12f tail on A (<= 15f!) & 12f head on B (<= 30f!)
    const auto speedOkVal = TransitionHandleValidator::validate(track, assets, tr, kRate30);
    ASSERT_TRUE(speedOkVal.valid);
    EXPECT_FALSE(speedOkVal.usedInsufficientHandlesFallback);
    EXPECT_EQ(speedOkVal.maxHandleSafeDuration, (RationalTime{30, kRate30})); // 2 * 15f = 30f

    // Verify unclamped handle PTS lookup during transition:
    // Post-cut at timeline frame 50 (5 frames past A's end 45): A at 2.0x maps to source frame `90 + 10 = 100`!
    const RationalTime postCutPtsA = TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
        fastA, RationalTime{50, kRate30}, RationalTime{120, kRate30});
    EXPECT_NEAR(postCutPtsA.toSecondsDouble(), 100.0 / 30.0, 1e-5);

    // Pre-cut at timeline frame 39 (6 frames BEFORE B's start 45): B (`sourceIn = 30`) maps to source frame `30 - 6 = 24`!
    const RationalTime preCutPtsB = TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
        normB, RationalTime{39, kRate30}, RationalTime{120, kRate30});
    EXPECT_NEAR(preCutPtsB.toSecondsDouble(), 24.0 / 30.0, 1e-5);

    // Clamping safety when handles run out: pre-cut way before start clamps to 0; post-cut way past end clamps < 120f
    const RationalTime clampedZero = TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
        normB, RationalTime{0, kRate30}, RationalTime{120, kRate30});
    EXPECT_DOUBLE_EQ(clampedZero.toSecondsDouble(), 0.0);

    const RationalTime clampedUpper = TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
        fastA, RationalTime{90, kRate30}, RationalTime{120, kRate30});
    EXPECT_EQ(clampedUpper, (RationalTime{119, kRate30}));

    // Case 6: Single-clip In & Out transitions + `findActiveTransitionAt`
    Transition singleIn;
    singleIn.id = TransitionId{"tr_in"};
    singleIn.toClipId = ClipId{"c_a"};
    singleIn.duration = RationalTime{10, kRate30};
    singleIn.shaderId = "cutpro.transition.cross_dissolve";
    const auto inVal = TransitionHandleValidator::validate(track, assets, singleIn, kRate30);
    ASSERT_TRUE(inVal.valid);
    EXPECT_FALSE(inVal.usedInsufficientHandlesFallback);
    EXPECT_EQ(inVal.activeWindow,
              (TimeRange{RationalTime{0, kRate30}, RationalTime{10, kRate30}}));

    track.transitions = {singleIn};
    const auto evalMid = TransitionHandleValidator::findActiveTransitionAt(
        track.clips, track.transitions, RationalTime{5, kRate30});
    ASSERT_TRUE(evalMid.has_value());
    EXPECT_EQ(evalMid->outgoingClip, nullptr);
    EXPECT_NE(evalMid->incomingClip, nullptr);
    EXPECT_NEAR(evalMid->progress01, 0.5f, 1e-5f);
}

TEST(TransitionsAndFiltersCoreTest, UndoRedoCommandsCoalescingAndJsonRoundTrip) {
    Project proj;
    proj.assets.emplace(AssetId{"a1"}, makeVideoAsset("a1", 120));

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Main";
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    v1.clips.push_back(makeMediaClip("c1", "a1", 0, 45, 0));
    v1.clips.push_back(makeMediaClip("c2", "a1", 45, 45, 30));
    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    CommandStack stack;

    // 1. SetTransitionCommand + slider coalescing via `mergeKey`
    Transition tr;
    tr.id = TransitionId{"tr_cut"};
    tr.fromClipId = ClipId{"c1"};
    tr.toClipId = ClipId{"c2"};
    tr.alignment = CutAlignment::Center;
    tr.duration = RationalTime{12, kRate30};
    tr.shaderId = "cutpro.transition.wipe_left";
    TransitionCatalog::writeSoftness(tr, 0.08f);

    ASSERT_TRUE(stack.execute(
        std::make_unique<SetTransitionCommand>(seq.id, TrackId{"v1"}, tr, "dur:tr_cut"), proj));
    EXPECT_EQ(proj.sequences.at(seq.id).tracks[0].transitions.size(), 1u);

    Transition trLonger = tr;
    trLonger.duration = RationalTime{20, kRate30};
    ASSERT_TRUE(stack.execute(
        std::make_unique<SetTransitionCommand>(seq.id, TrackId{"v1"}, trLonger, "dur:tr_cut"), proj));
    // Merged into a single undo entry!
    EXPECT_EQ(proj.sequences.at(seq.id).tracks[0].transitions[0].duration,
              (RationalTime{20, kRate30}));
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[0].transitions.empty());
    ASSERT_TRUE(stack.redo(proj));
    ASSERT_EQ(proj.sequences.at(seq.id).tracks[0].transitions.size(), 1u);
    EXPECT_EQ(proj.sequences.at(seq.id).tracks[0].transitions[0].duration,
              (RationalTime{20, kRate30}));

    // 2. Attach 1-click filter via `ModifyClipPropertiesCommand`
    Clip updatedC1 = proj.sequences.at(seq.id).tracks[0].clips[0];
    ASSERT_TRUE(FilterPresetCatalog::setOrUpdateClipFilter(updatedC1, "teal_orange", 0.85f, true));
    ASSERT_TRUE(stack.execute(std::make_unique<ModifyClipPropertiesCommand>(
                                  seq.id, ClipId{"c1"}, updatedC1, "flt:c1", "Apply Filter"),
                              proj));

    // 3. Lossless JSON serialization round-trip (`schemaVersion = 1`)
    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;

    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    EXPECT_EQ(loadedRes.value(), proj);

    const auto& loadedV1 = loadedRes->sequences.at(seq.id).tracks[0];
    ASSERT_EQ(loadedV1.transitions.size(), 1u);
    EXPECT_EQ(loadedV1.transitions[0].shaderId, "cutpro.transition.wipe_left");
    EXPECT_NEAR(TransitionCatalog::readSoftness(loadedV1.transitions[0]), 0.08f, 1e-5f);

    const auto loadedFilter =
        FilterPresetCatalog::evaluateClipFilter(loadedV1.clips[0], RationalTime{0, kRate30});
    ASSERT_TRUE(loadedFilter.has_value());
    EXPECT_EQ(loadedFilter->presetId, "teal_orange");
    EXPECT_NEAR(loadedFilter->intensity, 0.85f, 1e-5f);

    // 4. Backward compatibility when `transitions` / `effects` arrays are absent in older v1 JSON
    nlohmann::json stripped = nlohmann::json::parse(jsonRes.value());
    stripped["sequences"][0]["tracks"][0].erase("transitions");
    stripped["sequences"][0]["tracks"][0]["clips"][0].erase("effects");
    const auto compatRes = deserializeProjectFromJson(stripped.dump());
    ASSERT_TRUE(compatRes.hasValue()) << compatRes.error().message;
    EXPECT_TRUE(compatRes->sequences.at(seq.id).tracks[0].transitions.empty());
    EXPECT_TRUE(compatRes->sequences.at(seq.id).tracks[0].clips[0].effects.empty());

    // 5. RemoveTransitionCommand undo/redo
    ASSERT_TRUE(stack.execute(
        std::make_unique<RemoveTransitionCommand>(seq.id, TrackId{"v1"}, TransitionId{"tr_cut"}),
        proj));
    EXPECT_TRUE(proj.sequences.at(seq.id).tracks[0].transitions.empty());
    ASSERT_TRUE(stack.undo(proj));
    EXPECT_EQ(proj.sequences.at(seq.id).tracks[0].transitions.size(), 1u);
}

} // namespace
