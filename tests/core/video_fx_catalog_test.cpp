#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/video_fx_commands.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>

#include <gtest/gtest.h>

#include <array>
#include <set>
#include <string>
#include <string_view>

namespace cutpro::core {
namespace {

TEST(VideoFxCatalogTest, BuiltInCatalogContainsExact30UniqueEffectsAndCategories) {
    const auto& all = VideoFxCatalog::builtInEffects();
    ASSERT_EQ(all.size(), 30U);

    constexpr std::array<std::string_view, 30> kExpectedIds = {
        "rgb_split",
        "chromatic_aberration",
        "digital_glitch",
        "vhs_tape",
        "rgb_barrel_distortion",
        "gaussian_blur",
        "radial_zoom_blur",
        "tilt_shift_blur",
        "soft_glow",
        "neon_edge",
        "light_leak",
        "lens_flare",
        "anamorphic_flare",
        "drop_shadow",
        "camera_shake",
        "bass_shake",
        "strobe_flash",
        "wave_ripple",
        "fisheye",
        "swirl",
        "film_grain_scratches",
        "analog_vhs_glitch",
        "cinematic_halation",
        "dreamy_halation",
        "snow_dust_bokeh",
        "sparks",
        "lightning_bolt",
        "ember_glow",
        "fire_flames",
        "smoke_mist",
    };

    std::set<std::string> uniqueIds;
    std::set<int> stylizeModes;
    std::set<int> overlayModes;
    for (const VideoFxSpec& spec : all) {
        EXPECT_FALSE(spec.id.empty());
        EXPECT_FALSE(spec.displayName.empty());
        EXPECT_FALSE(spec.paramALabel.empty());
        EXPECT_FALSE(spec.paramBLabel.empty());
        EXPECT_GT(spec.defaultIntensity, 0.0f);
        EXPECT_LE(spec.defaultIntensity, 1.0f);
        EXPECT_GE(spec.defaultSpeed, 0.0f);
        EXPECT_LE(spec.defaultSpeed, 3.0f);
        EXPECT_TRUE(uniqueIds.insert(spec.id).second) << "Duplicate ID: " << spec.id;

        if (spec.shaderPass == VideoFxShaderPass::Stylize) {
            EXPECT_GE(spec.shaderMode, 0);
            EXPECT_LE(spec.shaderMode, 17);
            EXPECT_TRUE(stylizeModes.insert(spec.shaderMode).second);
        } else {
            EXPECT_GE(spec.shaderMode, 0);
            EXPECT_LE(spec.shaderMode, 11);
            EXPECT_TRUE(overlayModes.insert(spec.shaderMode).second);
        }
    }
    EXPECT_EQ(stylizeModes.size(), 18U);
    EXPECT_EQ(overlayModes.size(), 12U);

    for (std::string_view expectedId : kExpectedIds) {
        EXPECT_NE(VideoFxCatalog::findEffect(expectedId), nullptr)
            << "Missing required Video FX: " << expectedId;
    }

    // Category & Trending filtering without duplicate IDs
    EXPECT_EQ(VideoFxCatalog::filterEffects("All").size(), 30U);
    const auto trending = VideoFxCatalog::filterEffects("Trending");
    EXPECT_GE(trending.size(), 10U);
    EXPECT_LT(trending.size(), 30U);
    std::set<std::string> trendingIds;
    for (const VideoFxSpec* s : trending) {
        ASSERT_NE(s, nullptr);
        EXPECT_TRUE(s->isTrending);
        EXPECT_TRUE(trendingIds.insert(s->id).second);
    }

    EXPECT_EQ(VideoFxCatalog::filterEffects("Glitch").size(), 5U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Blur").size(), 3U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Glow").size(), 6U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Motion").size(), 3U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Distort").size(), 3U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Retro").size(), 2U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Particles").size(), 6U);
    EXPECT_EQ(VideoFxCatalog::filterEffects("Cinematic").size(), 2U);

    // Keyword, multi-token, and category search
    const auto searchAnalogVhs = VideoFxCatalog::filterEffects("All", "analog vhs");
    ASSERT_EQ(searchAnalogVhs.size(), 1U);
    EXPECT_EQ(searchAnalogVhs[0]->id, "analog_vhs_glitch");

    const auto searchInferno = VideoFxCatalog::filterEffects("All", "inferno");
    ASSERT_EQ(searchInferno.size(), 1U);
    EXPECT_EQ(searchInferno[0]->id, "fire_flames");

    const auto searchFog = VideoFxCatalog::filterEffects("All", "fog");
    ASSERT_EQ(searchFog.size(), 1U);
    EXPECT_EQ(searchFog[0]->id, "smoke_mist");

    const auto searchProMist = VideoFxCatalog::filterEffects("Cinematic", "pro-mist");
    ASSERT_EQ(searchProMist.size(), 1U);
    EXPECT_EQ(searchProMist[0]->id, "dreamy_halation");
}

TEST(VideoFxCatalogTest, StackOperationsCommandsCoalescingJsonAndTemplateRoundTrip) {
    Project proj;
    proj.name = "Video FX Core Test";

    MediaAsset asset;
    asset.id = AssetId{"asset_v1"};
    asset.filePath = "C:/SecretLocalUserFolder/footage.mp4";
    asset.kind = MediaKind::Video;
    asset.duration = RationalTime{150, kRate30};
    proj.assets.emplace(asset.id, asset);

    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.name = "Main";
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Clip clip;
    clip.id = ClipId{"c_hero"};
    clip.name = "Hero";
    clip.source = MediaClipSource{asset.id};
    clip.timelineStart = RationalTime{0, kRate30};
    clip.duration = RationalTime{90, kRate30};
    clip.timeRemap.rate = 2.0; // 2x speed -> FX time advances at 2x!
    ASSERT_TRUE(FilterPresetCatalog::setOrUpdateClipFilter(clip, "teal_orange", 0.8f, true));
    v1.clips.push_back(clip);

    Track v2;
    v2.id = TrackId{"v2"};
    v2.name = "V2 Adj";
    v2.type = TrackType::Video;
    Clip adjClip;
    adjClip.id = ClipId{"c_adj"};
    adjClip.name = "FX Adjustment Layer";
    adjClip.source = AdjustmentLayerSource{};
    adjClip.timelineStart = RationalTime{0, kRate30};
    adjClip.duration = RationalTime{90, kRate30};
    v2.clips.push_back(adjClip);

    seq.tracks.push_back(v1);
    seq.tracks.push_back(v2);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const Project initialProj = proj;
    CommandStack stack;

    // 1. Stack 3 procedural FX onto `c_hero` and 1 onto `c_adj`
    EffectId idVhs;
    EffectId idRgb;
    EffectId idLeak;
    EffectId idAdjGlow;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<AddVideoFxCommand>(
                                 seq.id, ClipId{"c_hero"}, "vhs_tape", &idVhs),
                             proj)
                    .hasValue());
    ASSERT_TRUE(stack
                    .execute(std::make_unique<AddVideoFxCommand>(
                                 seq.id, ClipId{"c_hero"}, "rgb_split", &idRgb),
                             proj)
                    .hasValue());
    ASSERT_TRUE(stack
                    .execute(std::make_unique<AddVideoFxCommand>(
                                 seq.id, ClipId{"c_hero"}, "light_leak", &idLeak),
                             proj)
                    .hasValue());
    ASSERT_TRUE(stack
                    .execute(std::make_unique<AddVideoFxCommand>(
                                 seq.id, ClipId{"c_adj"}, "soft_glow", &idAdjGlow),
                             proj)
                    .hasValue());

    const Clip& heroAfterAdd = proj.sequences.at(seq.id).tracks[0].clips[0];
    const auto listed = VideoFxCatalog::listClipVideoFx(heroAfterAdd);
    ASSERT_EQ(listed.size(), 3U);
    EXPECT_EQ(listed[0].fxId, "vhs_tape");
    EXPECT_EQ(listed[1].fxId, "rgb_split");
    EXPECT_EQ(listed[2].fxId, "light_leak");

    // Verify 2.0x TimeRemap scales `timeSeconds` deterministically (`1.5s local -> 3.0s FX time`)
    const auto evalStack =
        VideoFxCatalog::evaluateClipVideoFxStack(heroAfterAdd, RationalTime{45, kRate30});
    ASSERT_EQ(evalStack.size(), 3U);
    EXPECT_NEAR(evalStack[0].timeSeconds, 3.0f, 1e-4f);

    // 2. Coalesced `mergeKey` slider updates collapse into a single undo step
    VideoFxInstanceSettings upd = listed[1];
    upd.intensity = 0.35f;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<UpdateVideoFxCommand>(
                                 seq.id, ClipId{"c_hero"}, upd, "drag_rgb_int"),
                             proj)
                    .hasValue());
    upd.intensity = 0.92f;
    upd.paramB = 0.84f;
    ASSERT_TRUE(stack
                    .execute(std::make_unique<UpdateVideoFxCommand>(
                                 seq.id, ClipId{"c_hero"}, upd, "drag_rgb_int"),
                             proj)
                    .hasValue());
    EXPECT_NEAR(
        VideoFxCatalog::listClipVideoFx(proj.sequences.at(seq.id).tracks[0].clips[0])[1].intensity,
        0.92f,
        1e-5f);

    ASSERT_TRUE(stack.undo(proj).hasValue()); // Reverts entire coalesced drag in 1 step!
    EXPECT_NEAR(
        VideoFxCatalog::listClipVideoFx(proj.sequences.at(seq.id).tracks[0].clips[0])[1].intensity,
        0.65f,
        1e-5f);
    ASSERT_TRUE(stack.redo(proj).hasValue());

    // 3. Reorder `[vhs_tape, rgb_split, light_leak]` -> `[light_leak, vhs_tape, rgb_split]`
    //    while preserving `teal_orange` 1-click filter
    ASSERT_TRUE(
        stack.execute(std::make_unique<ReorderVideoFxCommand>(seq.id, ClipId{"c_hero"}, idLeak, 0U),
                      proj)
            .hasValue());
    {
        const Clip& c = proj.sequences.at(seq.id).tracks[0].clips[0];
        const auto reordered = VideoFxCatalog::listClipVideoFx(c);
        ASSERT_EQ(reordered.size(), 3U);
        EXPECT_EQ(reordered[0].fxId, "light_leak");
        EXPECT_EQ(reordered[1].fxId, "vhs_tape");
        EXPECT_EQ(reordered[2].fxId, "rgb_split");
        EXPECT_TRUE(FilterPresetCatalog::evaluateClipFilter(c, RationalTime{0, kRate30}).has_value());
    }

    // 4. Attach an elliptical mask to `light_leak` and verify lossless JSON & `.cptpl` round-trip
    {
        Clip& mutHero = proj.sequences.at(seq.id).tracks[0].clips[0];
        for (EffectInstance& inst : mutHero.effects) {
            if (inst.id == idLeak) {
                inst.masks.push_back(makeDefaultEllipseMask(
                    MaskId{"m_fx_1"}, "FX Mask", RectF{0.30f, 0.30f, 0.40f, 0.40f}));
            }
        }
    }

    const auto jsonRes = serializeProjectToJson(proj);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;
    const auto parsedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(parsedRes.hasValue()) << parsedRes.error().message;
    EXPECT_EQ(parsedRes.value(), proj);

    TemplateManifest manifest;
    manifest.templateId = "tpl_vfx";
    manifest.templateName = "Glitch Opener";

    const auto tplRes = exportProjectToTemplate(proj, manifest, {ClipId{"c_hero"}});
    ASSERT_TRUE(tplRes.hasValue()) << tplRes.error().message;
    const auto instProjRes = instantiateTemplate(tplRes.value());
    ASSERT_TRUE(instProjRes.hasValue()) << instProjRes.error().message;
    const Clip& tplHero = instProjRes->sequences.at(seq.id).tracks[0].clips[0];
    EXPECT_EQ(VideoFxCatalog::listClipVideoFx(tplHero).size(), 3U);

    // 5. Locked track rejects Video FX commands cleanly
    proj.sequences.at(seq.id).tracks[0].locked = true;
    const auto lockedErr =
        AddVideoFxCommand(seq.id, ClipId{"c_hero"}, "sparks").execute(proj);
    EXPECT_FALSE(lockedErr.hasValue());
    EXPECT_EQ(lockedErr.error().code, ErrorCode::InvalidState);
    proj.sequences.at(seq.id).tracks[0].locked = false;

    // Remove & Undo/Redo back to clean initial state
    for (EffectInstance& inst : proj.sequences.at(seq.id).tracks[0].clips[0].effects) {
        inst.masks.clear();
    }
    ASSERT_TRUE(
        stack.execute(std::make_unique<RemoveVideoFxCommand>(seq.id, ClipId{"c_hero"}, idVhs), proj)
            .hasValue());
    EXPECT_EQ(VideoFxCatalog::listClipVideoFx(proj.sequences.at(seq.id).tracks[0].clips[0]).size(),
              2U);

    while (stack.canUndo()) {
        ASSERT_TRUE(stack.undo(proj).hasValue());
    }
    EXPECT_EQ(proj, initialProj);
}

} // namespace
} // namespace cutpro::core
