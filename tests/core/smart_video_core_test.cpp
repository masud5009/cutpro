#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/vfx_and_scene_commands.h>
#include <cutpro/core/model/clip_placement.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/template_serializer.h>
#include <cutpro/core/timeline/clip_edit_ops.h>
#include <cutpro/core/timeline/follow_ops.h>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::core {
namespace {

const Rational kFps = kRate30;
constexpr Vec2 kWide{1920.0f, 1080.0f};
constexpr Vec2 kTall{1080.0f, 1920.0f};

[[nodiscard]] RationalTime frame(std::int64_t n) {
    return RationalTime{n, kFps};
}

[[nodiscard]] ReframeSettings cameraOn(std::vector<ReframeSample> samples) {
    ReframeSettings r;
    r.enabled = true;
    r.samples = std::move(samples);
    return r;
}

[[nodiscard]] Clip videoClip(std::int64_t length = 90) {
    Clip c;
    c.id = ClipId("video");
    c.name = "video";
    c.source = MediaClipSource{AssetId("asset")};
    c.duration = frame(length);
    return c;
}

void expectNear(Vec2 a, Vec2 b, float tolerance = 1e-4f) {
    EXPECT_NEAR(a.x, b.x, tolerance);
    EXPECT_NEAR(a.y, b.y, tolerance);
}

[[nodiscard]] std::shared_ptr<const FlickerCurve> curveOf(int frames, const std::function<double(int)>& level, int cutAt = -1) {
    auto curve = std::make_shared<FlickerCurve>();
    for (int i = 0; i < frames; ++i) {
        FlickerCurve::Sample s;
        s.sourcePts = frame(i);
        s.cut = i == cutAt;
        s.level.fill(static_cast<std::int16_t>(std::lround(level(i) / FlickerCurve::kUnit)));
        curve->samples.push_back(s);
    }
    return curve;
}

[[nodiscard]] Project projectWith(Clip clip) {
    Project p;
    p.name = "p";
    MediaAsset a;
    a.id = AssetId("asset");
    a.name = "a.mp4";
    a.filePath = "D:/media/a.mp4";
    a.duration = frame(900);
    a.video = VideoStreamInfo{1920, 1080};
    p.assets.emplace(a.id, a);
    MediaAsset b = a;
    b.id = AssetId("other");
    b.name = "b.mp4";
    p.assets.emplace(b.id, b);
    Sequence s;
    s.id = SequenceId("s");
    s.name = "s";
    Track t;
    t.id = TrackId("v1");
    t.name = "V1";
    t.type = TrackType::Video;
    t.clips.push_back(std::move(clip));
    s.tracks.push_back(std::move(t));
    p.sequences.emplace(s.id, s);
    p.activeSequenceId = s.id;
    return p;
}

[[nodiscard]] Clip& firstClip(Project& p) {
    return p.sequences.at(SequenceId("s")).tracks[0].clips[0];
}

TEST(ReframeTest, ShowsTheSubjectWithoutLeavingThePicture) {
    const Vec2 cover = pictureBaseSize(kWide, kTall, CanvasFitMode::Fill);
    EXPECT_NEAR(cover.y, 1.0f, 1e-5f);
    EXPECT_NEAR(cover.x, (1920.0f / 1080.0f) / (1080.0f / 1920.0f), 1e-4f);

    const auto view = [&](float x) {
        return evaluateReframe(cameraOn({{frame(0), {x, 0.5f}}}), frame(0), cover).center;
    };
    EXPECT_NEAR(view(0.6f).x, 0.6f, 1e-5f);
    const float half = 0.5f / cover.x;
    EXPECT_NEAR(view(0.02f).x, half, 1e-5f);
    EXPECT_NEAR(view(0.99f).x, 1.0f - half, 1e-5f);
    EXPECT_NEAR(view(0.6f).y, 0.5f, 1e-5f); // No room to move up or down
}

TEST(ReframeTest, PansSmoothlyInsideASceneAndJumpsAtACut) {
    std::vector<ReframeSample> samples;
    for (int i = 0; i <= 60; i += 3) {
        const bool second = i >= 30;
        samples.push_back({frame(i), {second ? 0.8f : 0.3f + (i % 6 == 0 ? 0.03f : -0.03f), 0.5f}, 0.0f, 1.0f, i == 30});
    }
    ReframeSettings r = cameraOn(samples);
    const Vec2 cover{3.0f, 1.0f};
    // The trembling is gone, and nothing of the next scene leaks in
    for (int i = 6; i < 30; ++i) {
        EXPECT_NEAR(evaluateReframe(r, frame(i), cover).center.x, 0.3f, 0.01f) << i;
    }
    EXPECT_NEAR(evaluateReframe(r, frame(30), cover).center.x, 0.8f, 1e-3f);

    // Fully smooth is one still shot for the scene
    r = cameraOn({{frame(0), {0.3f, 0.5f}}, {frame(30), {0.5f, 0.5f}}, {frame(60), {0.7f, 0.5f}}});
    r.smoothness = 1.0f;
    EXPECT_NEAR(evaluateReframe(r, frame(0), cover).center.x, 0.5f, 1e-4f);
    EXPECT_NEAR(evaluateReframe(r, frame(60), cover).center.x, 0.5f, 1e-4f);
    r.smoothness = 0.0f;
    EXPECT_NEAR(evaluateReframe(r, frame(0), cover).center.x, 0.3f, 1e-3f);
    // Between samples that are far apart it glides instead of failing
    EXPECT_GT(evaluateReframe(r, frame(20), cover).center.x, 0.3f);
}

TEST(ReframeTest, KeepsUpWithASubjectUntilTheEndOfTheScene) {
    std::vector<ReframeSample> samples;
    for (int i = 0; i <= 45; i += 3) samples.push_back({frame(i), {0.25f + 0.01f * static_cast<float>(i), 0.5f}});
    const ReframeSettings r = cameraOn(samples);
    for (const int i : {0, 10, 22, 35, 45}) {
        EXPECT_NEAR(evaluateReframe(r, frame(i), {3.2f, 1.0f}).center.x, 0.25f + 0.01f * static_cast<float>(i), 0.03f) << i;
    }
}

TEST(ReframeTest, KeepsTheFaceTheSameSize) {
    ReframeSettings r = cameraOn({{frame(0), {0.5f, 0.5f}, 0.2f}, {frame(300), {0.5f, 0.5f}, 0.1f}});
    r.referenceSize = 0.2f;
    r.zoom = 1.5f;
    r.smoothness = 0.0f;
    EXPECT_NEAR(evaluateReframe(r, frame(300), {1.0f, 1.0f}).zoom, 1.5f, 1e-4f);
    r.keepSize = true;
    EXPECT_NEAR(evaluateReframe(r, frame(0), {1.0f, 1.0f}).zoom, 1.5f, 1e-4f);
    EXPECT_NEAR(evaluateReframe(r, frame(300), {1.0f, 1.0f}).zoom, 3.0f, 1e-3f);
}

TEST(PlacementTest, CanvasAndPictureAgreeInBothDirections) {
    Clip c = videoClip();
    c.transform.position.setStaticValue({0.1f, -0.05f});
    c.transform.scale.setStaticValue({0.6f, 0.6f});
    c.transform.rotationDegrees.setStaticValue(25.0f);
    c.transform.anchor.setStaticValue({0.3f, 0.6f});
    for (const bool flip : {false, true}) {
        for (const bool reframe : {false, true}) {
            c.transform.flipHorizontal = flip;
            c.reframe = reframe ? cameraOn({{frame(0), {0.62f, 0.5f}}}) : ReframeSettings{};
            const ClipPlacement p = evaluatePlacement(c, frame(10), kWide, kTall, CanvasFitMode::Fit);
            const Vec2 point{0.7f, 0.2f};
            expectNear(canvasToPicture(p, kTall, pictureToCanvas(p, kTall, point)), point, 1e-3f);
        }
    }
}

TEST(PlacementTest, TheUsersTransformMovesTheReframedPictureAsAWhole) {
    Clip c = videoClip();
    c.reframe = cameraOn({{frame(0), {0.62f, 0.5f}}});
    // Untouched, the subject is in the middle of the canvas, also when mirrored
    ClipPlacement p = evaluatePlacement(c, frame(0), kWide, kTall, CanvasFitMode::Fit);
    expectNear(pictureToCanvas(p, kTall, {0.62f, 0.5f}), {0.5f, 0.5f});
    EXPECT_EQ(p.cropLeft, 0.0f);
    c.transform.flipHorizontal = true;
    p = evaluatePlacement(c, frame(0), kWide, kTall, CanvasFitMode::Fit);
    expectNear(pictureToCanvas(p, kTall, {0.62f, 0.5f}), {0.5f, 0.5f});
    c.transform.flipHorizontal = false;

    // Half as large, turned and moved, it stays in the middle of a canvas-shaped picture
    c.transform.position.setStaticValue({0.2f, 0.1f});
    c.transform.scale.setStaticValue({0.5f, 0.5f});
    c.transform.rotationDegrees.setStaticValue(30.0f);
    p = evaluatePlacement(c, frame(0), kWide, kTall, CanvasFitMode::Fit);
    expectNear(pictureToCanvas(p, kTall, {0.62f, 0.5f}), {0.7f, 0.6f});
    const float cover = p.base.x;
    EXPECT_NEAR(1.0f - p.cropLeft - p.cropRight, 1.0f / cover, 1e-4f);
}

TEST(PlacementTest, TurnsPointsOfPhoneVideoUpright) {
    for (const int degrees : {0, 90, 180, 270, -90}) {
        const Vec2 p{0.2f, 0.7f};
        expectNear(uprightToStored(storedToUpright(p, degrees), degrees), p);
    }
    // Turned a quarter clockwise, the top left corner of the file is at the top right
    expectNear(storedToUpright({0.0f, 0.0f}, 90), {1.0f, 0.0f});
    const Vec2 size = uprightSize(VideoStreamInfo{1920, 1080, kFps, false, "", "", ColorSpace::bt709Limited(), 90});
    expectNear(size, kTall);
}

TEST(FlickerTest, EvensOutFlickerButKeepsFadesAndCuts) {
    VideoCleanupSettings c;
    c.deflicker = true;
    const auto shake = [](int i) { return 0.12 * std::sin(i * 2.1); };
    const auto fade = [](int i) { return i * 0.012; };
    c.flicker = curveOf(90, [&](int i) { return shake(i) + fade(i); });
    ASSERT_TRUE(c.removesFlicker());
    for (int i = 0; i < 90; ++i) {
        const float left = static_cast<float>(shake(i)) + std::log(evaluateFlickerGains(c, frame(i))[3]);
        EXPECT_NEAR(left, 0.0f, i < 4 || i > 85 ? 0.08f : 0.02f) << i;
    }
    c.deflickerStrength = 0.5f;
    EXPECT_NEAR(std::log(evaluateFlickerGains(c, frame(45))[0]), -0.5 * shake(45), 0.02);
    c.deflickerStrength = 1.0f;

    // The jump in brightness at a cut is not flicker
    c.flicker = curveOf(60, [](int i) { return i < 30 ? 0.0 : 0.8; }, 30);
    EXPECT_NEAR(evaluateFlickerGains(c, frame(29))[0], 1.0f, 1e-3f);
    EXPECT_NEAR(evaluateFlickerGains(c, frame(30))[0], 1.0f, 1e-3f);

    // Files that count in milliseconds round their times
    for (int i = 0; i < 60; ++i) {
        const std::int64_t ms = std::lround(i * 1000.0 / 30.0);
        const FlickerGains exact = evaluateFlickerGains(c, frame(i));
        EXPECT_EQ(evaluateFlickerGains(c, RationalTime{ms, Rational{1000, 1}}), exact) << i;
        EXPECT_EQ(evaluateFlickerGains(c, RationalTime{ms * 90, Rational{90000, 1}}), exact) << i;
    }

    // Nothing is known about other parts of the media
    c.flicker = curveOf(30, shake);
    EXPECT_EQ(evaluateFlickerGains(c, frame(300))[0], 1.0f);
    c.deflicker = false;
    EXPECT_EQ(evaluateFlickerGains(c, frame(10))[0], 1.0f);
}

[[nodiscard]] Clip textClip(std::int64_t start, std::int64_t length) {
    Clip c;
    c.id = ClipId("text");
    c.name = "text";
    c.source = TextClipSource{};
    c.timelineStart = frame(start);
    c.duration = frame(length);
    c.transform.position.setStaticValue({0.1f, -0.2f});
    return c;
}

TEST(FollowTest, KeepsItsPlaceNextToTheObject) {
    std::vector<TrackedPoint> points;
    for (int i = 0; i <= 90; ++i) {
        points.push_back({frame(i), {0.2f + 0.005f * static_cast<float>(i), 0.6f}, 1.0f + static_cast<float>(i) / 90.0f});
    }
    Clip c = textClip(10, 60);
    FollowOptions options;
    options.size = false;
    options.smoothness = 0.3f;
    ASSERT_TRUE(followObject(c, ClipId("video"), points, frame(40), kWide, options).hasValue());
    // Untouched at the frame where it was placed, and moving with the object elsewhere
    expectNear(c.transform.evaluatePosition(frame(30)), {0.1f, -0.2f}, 2e-3f);
    expectNear(c.transform.evaluatePosition(frame(50)), {0.2f, -0.2f}, 2e-3f);
    EXPECT_FALSE(c.transform.scaleX.isAnimated());
    EXPECT_LE(c.transform.positionX.keyframeCount(), 4U); // A straight move needs no keyframe per frame
    ASSERT_TRUE(c.follow.has_value());
    EXPECT_EQ(c.follow->videoClipId, ClipId("video"));

    // Twice as close is twice as large and twice as far from the object
    options.size = true;
    options.smoothness = 0.0f;
    c = textClip(0, 90);
    ASSERT_TRUE(followObject(c, ClipId("video"), points, frame(0), kWide, options).hasValue());
    EXPECT_NEAR(c.transform.evaluateScale(frame(90)).x, 2.0f, 0.02f);
    EXPECT_NEAR(c.transform.evaluatePosition(frame(90)).x + 0.5f - 0.65f, 2.0f * (0.6f - 0.2f), 0.01f);

    options.centerOnObject = true;
    c = textClip(0, 90);
    ASSERT_TRUE(followObject(c, ClipId("video"), points, frame(0), kWide, options).hasValue());
    expectNear(c.transform.evaluatePosition(frame(0)), {-0.3f, 0.1f}, 1e-3f);

    stopFollowing(c, frame(45));
    EXPECT_FALSE(c.follow.has_value());
    EXPECT_FALSE(c.transform.positionX.isAnimated());
    EXPECT_FALSE(c.transform.scaleX.isAnimated());
    expectNear(c.transform.evaluatePosition(frame(0)), {-0.075f, 0.1f}, 2e-3f);
    EXPECT_NEAR(c.transform.evaluateScale(frame(0)).x, 1.5f, 0.02f);
}

TEST(FollowTest, FailsWhenTheObjectIsNeverSeenWithTheClip) {
    Clip c = textClip(100, 30);
    const Clip before = c;
    EXPECT_FALSE(followObject(c, ClipId("video"), {{frame(5), {0.5f, 0.5f}}}, frame(110), kWide, {}).hasValue());
    EXPECT_EQ(c, before);
}

TEST(FollowTest, CarriesTheTrackThroughCropZoomAndTurn) {
    Clip video = videoClip();
    video.timelineStart = frame(20);
    video.transform.scale.setStaticValue({2.0f, 2.0f});
    video.transform.rotationDegrees.setStaticValue(90.0f);
    std::vector<SimilarityDelta2D> samples;
    for (int i = 0; i < 10; ++i) {
        samples.push_back({frame(i), {0.01f * static_cast<float>(i), 0.0f}, 1.0f, 0.0f, 1.0f, i == 5});
    }
    const VideoStreamInfo info{1920, 1080};
    const auto points = trackedPointsOnCanvas(video, samples, {0.5f, 0.5f}, info, kWide, CanvasFitMode::Fit);
    ASSERT_EQ(points.size(), 9U); // Not the one where the object was hidden
    EXPECT_EQ(points.front().timelineTime, frame(20));
    // Right in the file is down on the canvas, twice as far, and measured against its height
    expectNear(points.back().canvas, {0.5f, 0.5f + 0.09f * 2.0f * 1920.0f / 1080.0f}, 1e-3f);
    EXPECT_NEAR(points.back().rotationDegrees, 90.0f, 1e-3f);
}

[[nodiscard]] Clip fullClip() {
    Clip c = videoClip();
    c.reframe = cameraOn({{RationalTime{0, {90000, 1}}, {0.31f, 0.42f}, 0.2f, 0.9f}, {RationalTime{9001, {90000, 1}}, {0.7f, 0.5f}, 0.0f, 0.1f, true}});
    c.reframe.target = ReframeTarget::Face;
    c.reframe.zoom = 1.7f;
    c.reframe.keepSize = true;
    c.reframe.referenceSize = 0.2f;
    c.reframe.sourceFileSizeSnapshot = 123456789012ULL;
    c.reframe.sourceLastWriteTicksSnapshot = 99;
    c.cleanup.noiseReduction = 0.4f;
    c.cleanup.deflicker = true;
    c.cleanup.deflickerStrength = 0.8f;
    c.cleanup.flicker = curveOf(12, [](int i) { return 0.1 * std::sin(i * 1.0); }, 5);
    c.follow = ObjectFollow{ClipId("somewhere"), true, false};
    return c;
}

TEST(SmartVideoProjectTest, SurvivesSavingAndIsLeftOutWhenUnused) {
    Project p = projectWith(fullClip());
    const auto text = serializeProjectToJson(p);
    ASSERT_TRUE(text.hasValue());
    auto loaded = deserializeProjectFromJson(text.value());
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(firstClip(loaded.value()), firstClip(p));

    const auto plain = serializeProjectToJson(projectWith(videoClip()));
    ASSERT_TRUE(plain.hasValue());
    for (const char* key : {"\"reframe\"", "\"cleanup\"", "\"follow\""}) {
        EXPECT_NE(text->find(key), std::string::npos);
        EXPECT_EQ(plain->find(key), std::string::npos);
    }
}

TEST(SmartVideoProjectTest, MeasurementsBelongToTheirMedia) {
    Project p = projectWith(fullClip());
    const auto done = replaceClipMedia(p, SequenceId("s"), ClipId("video"), AssetId("other"));
    ASSERT_TRUE(done.hasValue()) << done.error().message;
    EXPECT_EQ(done->dropped, (std::vector<std::string>{"auto reframe", "flicker removal"}));
    const Clip& c = firstClip(p);
    EXPECT_FALSE(c.reframe.enabled);
    EXPECT_TRUE(c.reframe.samples.empty());
    EXPECT_EQ(c.reframe.zoom, 1.7f);
    EXPECT_FALSE(c.cleanup.hasFlickerCurve());
    EXPECT_EQ(c.cleanup.noiseReduction, 0.4f); // A choice, not a measurement
}

TEST(SmartVideoProjectTest, TemplatesDoNotCarryMeasurements) {
    TemplateManifest manifest;
    manifest.templateId = "t";
    manifest.templateName = "t";
    const auto made = exportProjectToTemplate(projectWith(fullClip()), manifest, {ClipId("video")});
    ASSERT_TRUE(made.hasValue()) << made.error().message;
    const Clip& c = made->templateProject.sequences.at(SequenceId("s")).tracks[0].clips[0];
    EXPECT_EQ(c.reframe, fullClip().reframe.choicesOnly());
    EXPECT_EQ(c.cleanup, fullClip().cleanup.choicesOnly());
    EXPECT_FALSE(c.follow.has_value());
}

TEST(SmartVideoProjectTest, NoiseReductionIsCopiedWithTheEffects) {
    Project p = projectWith(fullClip());
    Clip second = videoClip();
    second.id = ClipId("second");
    second.timelineStart = frame(90);
    p.sequences.at(SequenceId("s")).tracks[0].clips.push_back(second);
    const auto copied = copyClipAttributes(p, SequenceId("s"), ClipId("video"));
    ASSERT_TRUE(copied.hasValue());
    EXPECT_NE(copied->changed & bit(ClipAttribute::Effects), 0U);
    ASSERT_TRUE(pasteClipAttributes(p, SequenceId("s"), {second.id}, copied.value(), bit(ClipAttribute::Effects)).hasValue());
    const Clip& c = p.sequences.at(SequenceId("s")).tracks[0].clips[1];
    EXPECT_EQ(c.cleanup.noiseReduction, 0.4f);
    EXPECT_FALSE(c.cleanup.deflicker);
    EXPECT_TRUE(c.reframe.samples.empty());
}

TEST(SmartVideoProjectTest, SliderMovesAreOneUndoStep) {
    Project p = projectWith(videoClip());
    CommandStack stack;
    const auto noise = [&](float v, const char* drag) {
        VideoCleanupSettings c = firstClip(p).cleanup;
        c.noiseReduction = v;
        return stack.execute(std::make_unique<SetClipSmartVideoCommand>(SequenceId("s"), ClipId("video"), c, drag, "Reduce Noise"), p);
    };
    ASSERT_TRUE(noise(0.2f, "a").hasValue());
    ASSERT_TRUE(noise(0.5f, "a").hasValue());
    ASSERT_TRUE(noise(9.0f, "b").hasValue());
    EXPECT_EQ(firstClip(p).cleanup.noiseReduction, 1.0f);
    ASSERT_TRUE(stack.undo(p).hasValue());
    EXPECT_EQ(firstClip(p).cleanup.noiseReduction, 0.5f);
    ASSERT_TRUE(stack.undo(p).hasValue());
    EXPECT_EQ(firstClip(p).cleanup.noiseReduction, 0.0f);
    ASSERT_TRUE(stack.redo(p).hasValue());
    EXPECT_EQ(firstClip(p).cleanup.noiseReduction, 0.5f);

    p.sequences.at(SequenceId("s")).tracks[0].locked = true;
    EXPECT_FALSE(noise(0.1f, "c").hasValue());
}

} // namespace
} // namespace cutpro::core
