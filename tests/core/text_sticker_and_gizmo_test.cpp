#include <cutpro/core/math/text_animation_evaluator.h>
#include <cutpro/core/math/viewport_gizmo_mapper.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <string>

namespace cutpro::core {
namespace {

TEST(TextStickerAndGizmoCoreTest, BanglaEmojiRichTextAndStickerJsonRoundTrip) {
    Project proj;
    proj.schemaVersion = 1;
    proj.name = "Step 2.1 Creative Project";

    Sequence seq;
    seq.id = SequenceId{"seq_1"};
    seq.name = "Main";
    seq.frameRate = kRate30;
    seq.width = 1920;
    seq.height = 1080;

    Track v2;
    v2.id = TrackId{"v2"};
    v2.name = "V2 Titles & Stickers";
    v2.type = TrackType::Video;

    // 1. Rich UTF-8 Bangla + Emoji TextClipSource with stroke, shadow, box, and In/Out/Loop animations
    TextClipSource richTitle;
    richTitle.text = reinterpret_cast<const char*>(u8"স্বাগতম কাটপ্রো স্টুডিওতে! 🎬✨\nদ্বিতীয় লাইন");
    richTitle.style.fontFamily = "Nirmala UI";
    richTitle.style.fontSize = 74.0f;
    richTitle.style.bold = true;
    richTitle.style.italic = true;
    richTitle.style.alignment = TextAlignment::Right;
    richTitle.style.letterSpacing = 2.25f;
    richTitle.style.lineHeight = 1.35f;
    richTitle.style.fillColor = ColorRGBA{1.0f, 0.92f, 0.25f, 1.0f};
    richTitle.style.strokeEnabled = true;
    richTitle.style.strokeColor = ColorRGBA{0.05f, 0.05f, 0.1f, 1.0f};
    richTitle.style.strokeWidth = 4.5f;
    richTitle.style.shadow = TextShadowStyle{
        true, ColorRGBA{0.0f, 0.0f, 0.0f, 0.75f}, 5.0f, 6.0f, 9.0f};
    richTitle.style.backgroundBox = TextBoxStyle{
        true, ColorRGBA{0.1f, 0.15f, 0.35f, 0.8f}, 24.0f, 14.0f, 16.0f};
    richTitle.inAnimation = TextInOutAnimation{
        TextInOutAnimationType::PopZoom, RationalTime{18, kRate30}};
    richTitle.outAnimation = TextInOutAnimation{
        TextInOutAnimationType::SlideLeft, RationalTime{12, kRate30}};
    richTitle.loopAnimation = TextLoopAnimation{
        TextLoopAnimationType::Pulse, RationalTime{45, kRate30}};

    Clip titleClip;
    titleClip.id = ClipId{"clip_bangla_title"};
    titleClip.name = "Bangla Title";
    titleClip.source = richTitle;
    titleClip.timelineStart = RationalTime{0, kRate30};
    titleClip.duration = RationalTime{90, kRate30};
    v2.clips.push_back(titleClip);

    // 2. StickerClipSource with UTF-8 path, custom playbackRate, and non-looping flag
    StickerClipSource stickerSrc;
    stickerSrc.stickerAssetId = AssetId{"asset_stk_1"};
    stickerSrc.loopAnimation = false;
    stickerSrc.stickerId = "builtin:pulse_ring";
    stickerSrc.filePath = std::filesystem::path(u8"D:/stickers/বাংলা_স্টিকার.gif");
    stickerSrc.playbackRate = 1.75;

    Clip stickerClip;
    stickerClip.id = ClipId{"clip_sticker_1"};
    stickerClip.name = "Pulse Sticker";
    stickerClip.source = stickerSrc;
    stickerClip.timelineStart = RationalTime{90, kRate30};
    stickerClip.duration = RationalTime{60, kRate30};
    v2.clips.push_back(stickerClip);

    seq.tracks.push_back(v2);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto jsonRes = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(jsonRes.hasValue()) << jsonRes.error().message;

    const auto loadedRes = deserializeProjectFromJson(jsonRes.value());
    ASSERT_TRUE(loadedRes.hasValue()) << loadedRes.error().message;
    EXPECT_EQ(loadedRes.value(), proj);
}

TEST(TextStickerAndGizmoCoreTest, BackwardCompatibleDeserializationOfLegacyV1TextAndStickerJson) {
    Project proj;
    proj.schemaVersion = 1;
    proj.name = "Legacy Phase 1 Schema Check";

    Sequence seq;
    seq.id = SequenceId{"seq_legacy"};
    seq.name = "Main";
    seq.frameRate = kRate30;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Clip tClip;
    tClip.id = ClipId{"c_txt"};
    tClip.name = "Legacy Title";
    tClip.source = TextClipSource{"Hello Phase 1", CaptionStyle{}, std::nullopt};
    tClip.duration = RationalTime{60, kRate30};
    v1.clips.push_back(tClip);

    Clip sClip;
    sClip.id = ClipId{"c_stk"};
    sClip.name = "Legacy Sticker";
    sClip.source = StickerClipSource{AssetId{"stk_old"}, true};
    sClip.timelineStart = RationalTime{60, kRate30};
    sClip.duration = RationalTime{30, kRate30};
    v1.clips.push_back(sClip);

    seq.tracks.push_back(v1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto fullJsonStr = serializeProjectToJson(proj, 2);
    ASSERT_TRUE(fullJsonStr.hasValue());

    // Strip all newly introduced Step 2.1 keys to simulate a Phase 1 `.cutpro` file on disk
    auto root = nlohmann::json::parse(fullJsonStr.value());
    auto& clipsArr = root["sequences"][0]["tracks"][0]["clips"];
    auto& txtSourceJson = clipsArr[0]["source"];
    txtSourceJson.erase("inAnimation");
    txtSourceJson.erase("outAnimation");
    txtSourceJson.erase("loopAnimation");
    auto& styleJson = txtSourceJson["style"];
    styleJson.erase("bold");
    styleJson.erase("italic");
    styleJson.erase("alignment");
    styleJson.erase("letterSpacing");
    styleJson.erase("lineHeight");
    styleJson.erase("strokeEnabled");
    styleJson.erase("shadow");
    styleJson.erase("backgroundBox");

    auto& stkSourceJson = clipsArr[1]["source"];
    stkSourceJson.erase("stickerId");
    stkSourceJson.erase("filePath");
    stkSourceJson.erase("playbackRate");

    const auto loaded = deserializeProjectFromJson(root.dump(2));
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;

    const auto& loadedClips = loaded->sequences.at(SequenceId{"seq_legacy"}).tracks[0].clips;
    ASSERT_EQ(loadedClips.size(), 2u);

    const auto* loadedText = std::get_if<TextClipSource>(&loadedClips[0].source);
    ASSERT_NE(loadedText, nullptr);
    EXPECT_EQ(loadedText->text, "Hello Phase 1");
    EXPECT_EQ(loadedText->style.alignment, TextAlignment::Center);
    EXPECT_FLOAT_EQ(loadedText->style.lineHeight, 1.2f);
    EXPECT_EQ(loadedText->inAnimation.type, TextInOutAnimationType::None);
    EXPECT_EQ(loadedText->outAnimation.type, TextInOutAnimationType::None);
    EXPECT_EQ(loadedText->loopAnimation.type, TextLoopAnimationType::None);

    const auto* loadedSticker = std::get_if<StickerClipSource>(&loadedClips[1].source);
    ASSERT_NE(loadedSticker, nullptr);
    EXPECT_EQ(loadedSticker->stickerAssetId, AssetId{"stk_old"});
    EXPECT_TRUE(loadedSticker->loopAnimation);
    EXPECT_TRUE(loadedSticker->stickerId.empty());
    EXPECT_TRUE(loadedSticker->filePath.empty());
    EXPECT_DOUBLE_EQ(loadedSticker->playbackRate, 1.0);
}

TEST(TextStickerAndGizmoCoreTest, TextAnimationEvaluatorPresetsAndClamping) {
    TextClipSource src;
    src.text = "Animated Headline";
    src.inAnimation = TextInOutAnimation{
        TextInOutAnimationType::Typewriter, RationalTime{30, kRate30}}; // 1.0s
    src.outAnimation = TextInOutAnimation{
        TextInOutAnimationType::Fade, RationalTime{30, kRate30}}; // 1.0s
    src.loopAnimation = TextLoopAnimation{
        TextLoopAnimationType::Pulse, RationalTime{60, kRate30}}; // 2.0s cycle

    const RationalTime dur{120, kRate30}; // 4.0s clip

    // At t = 0: Typewriter reveals 0%
    const auto atStart = TextAnimationEvaluator::evaluate(src, RationalTime{0, kRate30}, dur);
    EXPECT_NEAR(atStart.visibleCharRatio, 0.0f, 1e-4f);

    // At t = 0.5s: Typewriter reveals 50%, Pulse at quarter-cycle (sin(pi/2) = +1) -> 1.06x scale
    const auto atHalfIn = TextAnimationEvaluator::evaluate(src, RationalTime{15, kRate30}, dur);
    EXPECT_NEAR(atHalfIn.visibleCharRatio, 0.5f, 1e-3f);
    EXPECT_NEAR(atHalfIn.scaleMultiplier, 1.06f, 1e-3f);

    // At t = 2.0s (interior): full visibility, full opacity
    const auto atMid = TextAnimationEvaluator::evaluate(src, RationalTime{60, kRate30}, dur);
    EXPECT_FLOAT_EQ(atMid.visibleCharRatio, 1.0f);
    EXPECT_FLOAT_EQ(atMid.opacityMultiplier, 1.0f);

    // At t = 4.0s (end of Fade Out): opacity reaches 0
    const auto atEnd = TextAnimationEvaluator::evaluate(src, RationalTime{120, kRate30}, dur);
    EXPECT_NEAR(atEnd.opacityMultiplier, 0.0f, 1e-4f);

    // PopZoom overshoot check + short-clip proportional clamping (in=1s + out=1s on a 1s clip)
    src.inAnimation.type = TextInOutAnimationType::PopZoom;
    src.loopAnimation.type = TextLoopAnimationType::None;
    const RationalTime shortDur{30, kRate30}; // 1.0s total -> clamped to 0.5s In + 0.5s Out
    const auto popMidIn =
        TextAnimationEvaluator::evaluate(src, RationalTime{10, kRate30}, shortDur);
    // Back-out curve overshoots > 1.0 near 2/3 of entry!
    EXPECT_GT(popMidIn.scaleMultiplier, 1.0f);
}

TEST(TextStickerAndGizmoCoreTest, ViewportGizmoMapperLetterboxTransformsHitTestAndSolvers) {
    // 16:9 sequence inside a taller 1000x800 viewport with 20px margin -> available 960x760 -> 960x540 centered!
    const RectF stage =
        ViewportGizmoMapper::computeLetterboxedCanvasRect(1000.0f, 800.0f, 16.0f / 9.0f, 20.0f);
    EXPECT_NEAR(stage.width, 960.0f, 1e-3f);
    EXPECT_NEAR(stage.height, 540.0f, 1e-3f);
    EXPECT_NEAR(stage.x, 20.0f, 1e-3f);
    EXPECT_NEAR(stage.y, 130.0f, 1e-3f);

    // Round-trip canvas normalized <-> viewport px
    const Vec2 vpCenter = ViewportGizmoMapper::canvasNormalizedToViewport(Vec2{0.5f, 0.5f}, stage);
    EXPECT_NEAR(vpCenter.x, 500.0f, 1e-3f);
    EXPECT_NEAR(vpCenter.y, 400.0f, 1e-3f);
    const Vec2 normBack = ViewportGizmoMapper::viewportToCanvasNormalized(vpCenter, stage);
    EXPECT_NEAR(normBack.x, 0.5f, 1e-4f);
    EXPECT_NEAR(normBack.y, 0.5f, 1e-4f);

    // 90-degree rotated overlay box hit-testing
    GizmoTransformInput xf;
    xf.position = Vec2{0.1f, -0.1f};
    xf.scale = Vec2{1.5f, 1.5f};
    xf.rotationDegrees = 90.0f;
    xf.anchor = Vec2{0.5f, 0.5f};

    const GizmoBoxGeometry geo =
        ViewportGizmoMapper::computeGizmoGeometry(xf, Vec2{0.25f, 0.15f}, stage, 25.0f);

    EXPECT_EQ(ViewportGizmoMapper::hitTest(geo.rotateHandleViewportPx, geo, 9.0f),
              GizmoHandle::Rotate);
    EXPECT_EQ(ViewportGizmoMapper::hitTest(geo.cornersViewportPx[0], geo, 9.0f),
              GizmoHandle::TopLeft);
    EXPECT_EQ(ViewportGizmoMapper::hitTest(geo.cornersViewportPx[2], geo, 9.0f),
              GizmoHandle::BottomRight);
    EXPECT_EQ(ViewportGizmoMapper::hitTest(geo.anchorViewportPx, geo, 9.0f),
              GizmoHandle::Body);
    EXPECT_EQ(ViewportGizmoMapper::hitTest(Vec2{5.0f, 5.0f}, geo, 9.0f),
              GizmoHandle::None);

    // Drag solvers: translation, 2x corner scale, and +90 deg rotation
    const Vec2 movedPos = ViewportGizmoMapper::solveTranslatedPosition(
        Vec2{0.0f, 0.0f}, Vec2{100.0f, 200.0f}, Vec2{340.0f, 335.0f}, stage);
    EXPECT_NEAR(movedPos.x, 240.0f / 960.0f, 1e-4f);
    EXPECT_NEAR(movedPos.y, 135.0f / 540.0f, 1e-4f);

    const float doubledScale = ViewportGizmoMapper::solveUniformScaleFromDrag(
        1.0f, Vec2{500.0f, 400.0f}, Vec2{550.0f, 400.0f}, Vec2{600.0f, 400.0f});
    EXPECT_NEAR(doubledScale, 2.0f, 1e-4f);

    const float rotated90 = ViewportGizmoMapper::solveRotationDegreesFromDrag(
        0.0f, Vec2{500.0f, 400.0f}, Vec2{500.0f, 300.0f}, Vec2{600.0f, 400.0f});
    EXPECT_NEAR(rotated90, 90.0f, 1e-3f);
}

} // namespace
} // namespace cutpro::core
