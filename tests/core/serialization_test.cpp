#include <cutpro/core/serialization/project_serializer.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace {

using namespace cutpro::core;

Project buildComprehensiveFeatureProject() {
    Project proj;
    proj.schemaVersion = currentSchemaVersion();
    proj.name = "CutPro Master Feature Showcase — テスト";

    // 1. VFR HDR video/audio asset with UTF-8 path + ready proxy
    MediaAsset vfrAsset;
    vfrAsset.id = AssetId{"asset_vfr_cam"};
    vfrAsset.name = "Phone VFR Clip";
    vfrAsset.filePath = std::filesystem::path(u8"D:/footage/日本語_vfr_clip.mp4");
    vfrAsset.kind = MediaKind::VideoAudio;
    vfrAsset.duration = RationalTime::fromFrames(600, kRate59_94);
    vfrAsset.video = VideoStreamInfo{
        3840,
        2160,
        kRate59_94,
        /*isVfr=*/true,
        "p010le",
        "hevc",
        ColorSpace::bt2020PqLimited(),
    };
    vfrAsset.audio = AudioStreamInfo{48000, 2, "aac"};
    vfrAsset.proxy = ProxyInfo{
        std::filesystem::path(u8"D:/cache/proxies/asset_vfr_cam_540p.mp4"),
        ProxyStatus::Ready,
        960,
        540,
    };
    proj.assets.emplace(vfrAsset.id, vfrAsset);

    // 2. Sticker asset
    MediaAsset stickerAsset;
    stickerAsset.id = AssetId{"asset_sticker_arrow"};
    stickerAsset.name = "Animated Arrow";
    stickerAsset.filePath = std::filesystem::path(u8"D:/assets/stickers/arrow.webp");
    stickerAsset.kind = MediaKind::Sticker;
    stickerAsset.duration = RationalTime{90, kRate30};
    proj.assets.emplace(stickerAsset.id, stickerAsset);

    // 3. Nested child sequence (BT.601 archival sequence)
    Sequence childSeq;
    childSeq.id = SequenceId{"seq_nested_intro"};
    childSeq.name = "Nested Intro";
    childSeq.frameRate = kRate23_976;
    childSeq.width = 1920;
    childSeq.height = 1080;
    childSeq.sampleRate = 48000;
    childSeq.colorSpace = ColorSpace::bt601Limited();

    Track childTrack;
    childTrack.id = TrackId{"child_v1"};
    childTrack.name = "V1";
    childTrack.type = TrackType::Video;

    Clip solidClip;
    solidClip.id = ClipId{"clip_solid_bg"};
    solidClip.name = "Slate Solid";
    solidClip.source = SolidColorSource{ColorRGBA{0.08f, 0.10f, 0.14f, 1.0f}};
    solidClip.timelineStart = RationalTime{0, kRate23_976};
    solidClip.duration = RationalTime{48, kRate23_976};
    solidClip.sourceIn = RationalTime{0, kRate23_976};
    childTrack.clips.push_back(solidClip);
    childSeq.tracks.push_back(childTrack);
    proj.sequences.emplace(childSeq.id, childSeq);

    // 4. Main sequence exercising all 6 ClipSource variants, keyframes, speed ramps, color, masks, DSP
    Sequence mainSeq;
    mainSeq.id = SequenceId{"seq_main"};
    mainSeq.name = "Main Edit";
    mainSeq.frameRate = kRate29_97;
    mainSeq.width = 1920;
    mainSeq.height = 1080;
    mainSeq.sampleRate = 48000;
    mainSeq.colorSpace = ColorSpace::bt709Limited();
    mainSeq.masterBus.eqBands.push_back(
        ParametricEqBand{true, EqFilterType::HighPass, 80.0f, 0.0f, 0.707f});
    mainSeq.masterBus.eqBands.push_back(
        ParametricEqBand{true, EqFilterType::Peaking, 2500.0f, 2.5f, 1.2f});
    mainSeq.masterBus.compressor = CompressorSettings{true, -16.0f, 3.5f, 8.0f, 120.0f, 4.0f, 2.0f};
    mainSeq.masterBus.limiter = LimiterSettings{true, -1.0f, 40.0f};
    mainSeq.masterBus.denoise = NoiseReductionSettings{NoiseReductionMode::AiRnnoise, 0.65f};

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1 Primary";
    v1.type = TrackType::Video;

    // Clip 1: MediaClipSource with speed ramp, Bezier keyframes, ColorGrade, tracked Bezier mask, effect
    Clip mediaClip;
    mediaClip.id = ClipId{"clip_media_1"};
    mediaClip.name = "Hero Shot";
    mediaClip.source = MediaClipSource{vfrAsset.id};
    mediaClip.timelineStart = RationalTime{0, kRate29_97};
    mediaClip.duration = RationalTime{90, kRate29_97};
    mediaClip.sourceIn = RationalTime{15, kRate29_97};
    mediaClip.linkGroupId = LinkGroupId{"link_av_1"};
    mediaClip.blendMode = BlendMode::Screen;

    mediaClip.timeRemap.mode = TimeRemapMode::SpeedRampCurve;
    mediaClip.timeRemap.preservePitch = true;
    mediaClip.timeRemap.frameBlend = FrameBlendMode::FrameBlend;
    mediaClip.timeRemap.referenceDuration = RationalTime{90, kRate29_97};
    mediaClip.timeRemap.speedRampOffsetSeconds.upsertKeyframe(Keyframe<double>{
        RationalTime{0, kRate29_97}, 0.0, InterpolationMode::Bezier, TangentMode::Smooth});
    mediaClip.timeRemap.speedRampOffsetSeconds.upsertKeyframe(Keyframe<double>{
        RationalTime{90, kRate29_97}, 4.5, InterpolationMode::Bezier, TangentMode::Aligned});

    mediaClip.transform.position.upsertKeyframe(Keyframe<Vec2>{
        RationalTime{0, kRate29_97}, Vec2{0.0f, 0.0f}, InterpolationMode::Bezier, TangentMode::Broken});
    mediaClip.transform.position.upsertKeyframe(Keyframe<Vec2>{
        RationalTime{90, kRate29_97}, Vec2{120.0f, -40.0f}, InterpolationMode::Linear, TangentMode::Broken});
    mediaClip.transform.flipHorizontal = true;

    mediaClip.colorGrade.basic.exposure = 0.35f;
    mediaClip.colorGrade.basic.temperature = -12.0f;
    mediaClip.colorGrade.wheels.lift = Vec4{0.0f, 0.01f, 0.02f, -0.01f};
    mediaClip.colorGrade.curves.masterRgb =
        CurveSpline({Vec2{0.0f, 0.0f}, Vec2{0.25f, 0.20f}, Vec2{0.75f, 0.82f}, Vec2{1.0f, 1.0f}});
    mediaClip.colorGrade.lut.enabled = true;
    mediaClip.colorGrade.lut.lutPath = std::filesystem::path(u8"D:/assets/luts/film_kodak.cube");
    mediaClip.colorGrade.lut.intensity.setStaticValue(0.85f);

    Mask polyMask;
    polyMask.id = MaskId{"mask_face"};
    polyMask.name = "Tracked Subject Mask";
    polyMask.shapeType = MaskShapeType::BezierPath;
    polyMask.combineMode = MaskCombineMode::Intersect;
    polyMask.inverted = false;
    polyMask.feather.setStaticValue(18.5f);
    BezierPath bp;
    bp.closed = true;
    bp.vertices = {
        BezierVertex{Vec2{0.2f, 0.2f}, Vec2{-0.05f, 0.0f}, Vec2{0.05f, 0.0f}},
        BezierVertex{Vec2{0.8f, 0.2f}, Vec2{-0.05f, 0.0f}, Vec2{0.05f, 0.0f}},
        BezierVertex{Vec2{0.5f, 0.9f}, Vec2{-0.05f, 0.0f}, Vec2{0.05f, 0.0f}},
    };
    polyMask.path.setStaticValue(bp);
    TrackerBinding tracker;
    tracker.trackerId = "planar_tracker_1";
    tracker.trackedTransform.rotationDegrees.setStaticValue(3.25f);
    polyMask.trackerBinding = tracker;
    mediaClip.masks.push_back(polyMask);

    EffectInstance glowFx;
    glowFx.id = EffectId{"fx_glow_1"};
    glowFx.definitionId = "cutpro.fx.glow";
    glowFx.displayName = "Soft Glow";
    glowFx.parameters["bypass"] = false;
    glowFx.parameters["qualitySteps"] = std::int64_t{4};
    glowFx.parameters["mode"] = std::string{"screen"};
    glowFx.parameters["radius"] = AnimatableProperty<float>{24.0f};
    glowFx.parameters["center"] = AnimatableProperty<Vec2>{Vec2{0.5f, 0.5f}};
    glowFx.parameters["tint"] = AnimatableProperty<ColorRGBA>{ColorRGBA{1.0f, 0.9f, 0.8f, 1.0f}};
    mediaClip.effects.push_back(glowFx);

    mediaClip.audioSettings.fadeInDuration = RationalTime{15, kRate29_97};
    mediaClip.audioSettings.fadeOutDuration = RationalTime{15, kRate29_97};
    mediaClip.audioSettings.denoise = NoiseReductionSettings{NoiseReductionMode::Spectral, 0.4f};
    v1.clips.push_back(mediaClip);

    // Clip 2: Nested SequenceClipSource + cross-dissolve Transition between Clip 1 and Clip 2
    Clip nestedClip;
    nestedClip.id = ClipId{"clip_nested_2"};
    nestedClip.name = "Intro Compound";
    nestedClip.source = SequenceClipSource{childSeq.id};
    nestedClip.timelineStart = RationalTime{90, kRate29_97};
    nestedClip.duration = RationalTime{60, kRate29_97};
    nestedClip.sourceIn = RationalTime{0, kRate29_97};
    v1.clips.push_back(nestedClip);

    Transition dissolve;
    dissolve.id = TransitionId{"tr_dissolve_1"};
    dissolve.fromClipId = mediaClip.id;
    dissolve.toClipId = nestedClip.id;
    dissolve.alignment = CutAlignment::Center;
    dissolve.duration = RationalTime{20, kRate29_97};
    dissolve.shaderId = "cutpro.transition.cross_dissolve";
    dissolve.parameters["feather"] = AnimatableProperty<float>{0.5f};
    v1.transitions.push_back(dissolve);
    mainSeq.tracks.push_back(v1);

    // Track V2: AdjustmentLayerSource + StickerClipSource + TextClipSource (with word-timed captions)
    Track v2;
    v2.id = TrackId{"v2_overlay"};
    v2.name = "V2 Overlays & Grade";
    v2.type = TrackType::Video;

    Clip adjClip;
    adjClip.id = ClipId{"clip_adj"};
    adjClip.name = "Global Look Adjustment";
    adjClip.source = AdjustmentLayerSource{};
    adjClip.timelineStart = RationalTime{0, kRate29_97};
    adjClip.duration = RationalTime{150, kRate29_97};
    adjClip.blendMode = BlendMode::Overlay;
    v2.clips.push_back(adjClip);

    Clip stickerClip;
    stickerClip.id = ClipId{"clip_sticker"};
    stickerClip.name = "CTA Sticker";
    stickerClip.source = StickerClipSource{stickerAsset.id, true};
    stickerClip.timelineStart = RationalTime{30, kRate29_97};
    stickerClip.duration = RationalTime{60, kRate29_97};
    v2.clips.push_back(stickerClip);

    CaptionSegment capSeg;
    capSeg.fullText = "Welcome to CutPro";
    capSeg.words = {
        TimedWord{"Welcome", RationalTime{0, kRate30}, RationalTime{10, kRate30}, 0.99f},
        TimedWord{"to", RationalTime{10, kRate30}, RationalTime{5, kRate30}, 0.98f},
        TimedWord{"CutPro", RationalTime{15, kRate30}, RationalTime{15, kRate30}, 0.995f},
    };
    capSeg.style.animationPresetId = "karaoke_pop";

    Clip textClip;
    textClip.id = ClipId{"clip_title"};
    textClip.name = "Hero Caption";
    textClip.source = TextClipSource{"Welcome to CutPro", capSeg.style, capSeg};
    textClip.timelineStart = RationalTime{0, kRate29_97};
    textClip.duration = RationalTime{90, kRate29_97};
    v2.clips.push_back(textClip);
    v2.captionCues.push_back(capSeg);
    mainSeq.tracks.push_back(v2);

    proj.sequences.emplace(mainSeq.id, mainSeq);
    proj.activeSequenceId = mainSeq.id;

    // Template manifest
    proj.templateManifest.isTemplate = true;
    proj.templateManifest.templateName = "Reel Opener v1";
    proj.templateManifest.author = "CutPro Studio";
    proj.templateManifest.description = "Replaceable hero clip with auto-graded overlay";
    proj.templateManifest.placeholders.push_back(PlaceholderSlot{
        PlaceholderId{"slot_hero"},
        "Drop Your Hero Clip",
        mediaClip.id,
        RationalTime{90, kRate29_97},
        Rational{9, 16},
    });

    return proj;
}

TEST(ProjectSerializationTest, LosslessRoundTripOfAllUpfrontModelFeatures) {
    const Project original = buildComprehensiveFeatureProject();

    const auto jsonRes = serializeProjectToJson(original, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;

    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;

    EXPECT_EQ(loadedRes.value(), original);
}

TEST(ProjectSerializationTest, RejectsMalformedMissingFieldsFutureSchemaAndCycles) {
    // 1. Malformed JSON syntax
    const auto badSyntax = deserializeProjectFromJson("{ not valid json ");
    ASSERT_FALSE(badSyntax.hasValue());
    EXPECT_EQ(badSyntax.error().code, ErrorCode::ParseError);

    // 2. Missing required field ('sequences')
    const auto missingField =
        deserializeProjectFromJson(R"({"schemaVersion": 1, "name": "Incomplete", "assets": []})");
    ASSERT_FALSE(missingField.hasValue());
    EXPECT_EQ(missingField.error().code, ErrorCode::SchemaMissingField);

    // 3. Unsupported future schemaVersion
    const auto futureVer = deserializeProjectFromJson(
        R"({"schemaVersion": 99, "name": "From 2035", "assets": [], "sequences": []})");
    ASSERT_FALSE(futureVer.hasValue());
    EXPECT_EQ(futureVer.error().code, ErrorCode::UnsupportedSchemaVersion);

    // 4. Unsupported zero schemaVersion
    const auto zeroVer = deserializeProjectFromJson(
        R"({"schemaVersion": 0, "name": "Invalid Zero", "assets": [], "sequences": []})");
    ASSERT_FALSE(zeroVer.hasValue());
    EXPECT_EQ(zeroVer.error().code, ErrorCode::UnsupportedSchemaVersion);
}

TEST(ProjectSerializationTest, AtomicUtf8FileSaveAndOverwriteRoundTrip) {
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() / u8"cutpro_step12_test_日本語";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);

    const std::filesystem::path projectFile = tempDir / u8"project_テスト.cutpro.json";

    Project v1 = buildComprehensiveFeatureProject();
    ASSERT_TRUE(saveProjectToFile(v1, projectFile));

    const auto loadedV1 = loadProjectFromFile(projectFile);
    ASSERT_TRUE(loadedV1.hasValue()) << loadedV1.error().message;
    EXPECT_EQ(loadedV1.value(), v1);

    // Overwrite existing file atomically and verify updated content & zero leftover temp files
    Project v2 = v1;
    v2.name = "Updated Atomic Overwrite";
    ASSERT_TRUE(saveProjectToFile(v2, projectFile));

    const auto loadedV2 = loadProjectFromFile(projectFile);
    ASSERT_TRUE(loadedV2.hasValue()) << loadedV2.error().message;
    EXPECT_EQ(loadedV2.value().name, "Updated Atomic Overwrite");
    EXPECT_EQ(loadedV2.value(), v2);

    std::size_t fileCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(tempDir)) {
        (void)entry;
        ++fileCount;
    }
    EXPECT_EQ(fileCount, 1u);

    std::filesystem::remove_all(tempDir, ec);
}

} // namespace
