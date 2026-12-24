#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/commands/marker_commands.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/clip_edit_ops.h>
#include <cutpro/core/timeline/link_group.h>
#include <cutpro/core/timeline/multicam_ops.h>
#include <cutpro/core/timeline/timeline_ops.h>

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace cutpro::core {
namespace {

const SequenceId kSeq{"seq"};

RationalTime frames(std::int64_t n) {
    return RationalTime{n, kRate30};
}

MediaAsset media(const char* id, std::int64_t length, bool picture, bool sound) {
    MediaAsset a;
    a.id = AssetId{id};
    a.name = std::string("file ") + id;
    a.kind = picture ? (sound ? MediaKind::VideoAudio : MediaKind::Video) : MediaKind::Audio;
    a.duration = frames(length);
    if (picture) a.video = VideoStreamInfo{.width = 1920, .height = 1080};
    if (sound) a.audio = AudioStreamInfo{};
    return a;
}

Clip clipOf(const char* id, const char* asset, std::int64_t start, std::int64_t length, std::int64_t in) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{asset}};
    c.timelineStart = frames(start);
    c.duration = frames(length);
    c.sourceIn = frames(in);
    return c;
}

// Video track with "a" (linked sound "a_s") and "b" behind it
Project makeProject() {
    Project p;
    for (const MediaAsset& a : {media("one", 600, true, true), media("two", 900, true, true),
                                media("short", 40, true, true), media("silent", 900, true, false),
                                media("song", 900, false, true)}) {
        p.assets.emplace(a.id, a);
    }
    MediaAsset photo = media("photo", 0, true, false);
    photo.kind = MediaKind::Image;
    p.assets.emplace(photo.id, photo);
    Sequence seq;
    seq.id = kSeq;
    Track v;
    v.id = TrackId{"v1"};
    v.clips = {clipOf("a", "one", 0, 90, 100), clipOf("b", "one", 90, 60, 300)};
    Track s;
    s.id = TrackId{"a1"};
    s.type = TrackType::Audio;
    s.clips = {clipOf("a_s", "one", 0, 90, 100)};
    v.clips[0].linkGroupId = s.clips[0].linkGroupId = LinkGroupId{"link"};
    seq.tracks = {v, s};
    p.sequences.emplace(kSeq, seq);
    p.activeSequenceId = kSeq;
    return p;
}

Clip& at(Project& p, const char* id) {
    Sequence& seq = p.sequences.at(kSeq);
    const auto loc = findClipInSequence(seq, ClipId{id});
    EXPECT_TRUE(loc.has_value()) << id;
    return seq.tracks[loc->trackIndex].clips[loc->clipIndex];
}

bool exists(const Project& p, const char* id) {
    return findClipInSequence(p.sequences.at(kSeq), ClipId{id}).has_value();
}

const AssetId& assetOf(const Clip& c) {
    return std::get<MediaClipSource>(c.source).assetId;
}

void dressUp(Clip& c) {
    c.transform.position.setStaticValue(Vec2{0.2f, -0.1f});
    c.transform.crop.left.setStaticValue(0.1f);
    c.opacity.setKeyframes({{frames(0), 0.0f}, {frames(20), 1.0f}});
    c.blendMode = BlendMode::Screen;
    c.colorGrade.enabled = true;
    c.colorGrade.basic.exposure = 0.7f;
    EffectInstance fx;
    fx.id = EffectId{"fx"};
    fx.definitionId = "cutpro.glitch";
    c.effects = {fx};
    Mask m;
    m.id = MaskId{"mask"};
    m.trackerBinding = TrackerBinding{};
    c.masks = {m};
    c.animation.inAnimation.type = ClipInOutAnimationType::PopZoom;
    c.audioSettings.gainDb.setStaticValue(-6.0f);
}

TEST(ReplaceClipTest, KeepsEverythingButTheMedia) {
    Project p = makeProject();
    dressUp(at(p, "a"));
    dressUp(at(p, "a_s"));
    at(p, "a").backgroundRemoval.enabled = true;
    at(p, "a").backgroundRemoval.matteCachePath = "old.cpmt";
    at(p, "a").backgroundRemoval.feather = 0.3f;
    at(p, "a_s").audioSettings.loudness = {.enabled = true, .gainDb = 4.0f};
    const Project before = p;
    CommandStack stack;
    ReplaceClipOutcome outcome;
    ASSERT_TRUE(stack.execute(std::make_unique<EditTracksCommand>(kSeq, "Replace", [&outcome](Project& q) -> Result<void> {
        const auto done = replaceClipMedia(q, kSeq, ClipId{"a"}, AssetId{"two"}, {.sourceStart = frames(250)});
        if (!done) return Err(done.error().code, done.error().message);
        outcome = done.value();
        return Result<void>::ok();
    }), p));

    const Clip& a = at(p, "a");
    EXPECT_EQ(assetOf(a), AssetId{"two"});
    EXPECT_EQ(a.name, "file two");
    EXPECT_EQ(a.sourceIn, frames(250));
    EXPECT_EQ(a.timelineRange(), (TimeRange{frames(0), frames(90)}));
    Clip expected = at(const_cast<Project&>(before), "a");
    EXPECT_EQ(a.transform, expected.transform);
    EXPECT_EQ(a.opacity, expected.opacity);
    EXPECT_EQ(a.colorGrade, expected.colorGrade);
    EXPECT_EQ(a.effects, expected.effects);
    EXPECT_EQ(a.masks, expected.masks);
    EXPECT_EQ(a.animation, expected.animation);
    EXPECT_EQ(a.linkGroupId, expected.linkGroupId);
    // Measured on the old picture and sound
    EXPECT_FALSE(a.backgroundRemoval.enabled);
    EXPECT_TRUE(a.backgroundRemoval.matteCachePath.empty());
    EXPECT_FLOAT_EQ(a.backgroundRemoval.feather, 0.3f);
    EXPECT_EQ(outcome.dropped, (std::vector<std::string>{"background removal", "loudness matching"}));

    const Clip& sound = at(p, "a_s");
    EXPECT_EQ(assetOf(sound), AssetId{"two"});
    EXPECT_EQ(sound.sourceIn, frames(250));
    EXPECT_FLOAT_EQ(sound.audioSettings.gainDb.staticValue(), -6.0f);
    EXPECT_EQ(assetOf(at(p, "b")), AssetId{"one"});

    ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(p, before);
    ASSERT_TRUE(stack.redo(p));
    EXPECT_EQ(assetOf(at(p, "a")), AssetId{"two"});
}

TEST(ReplaceClipTest, ShortSilentAndStillMedia) {
    Project p = makeProject();
    auto done = replaceClipMedia(p, kSeq, ClipId{"a"}, AssetId{"short"});
    ASSERT_TRUE(done);
    EXPECT_TRUE(done->shortened);
    EXPECT_EQ(at(p, "a").duration, frames(40));
    EXPECT_EQ(at(p, "a_s").duration, frames(40));
    EXPECT_EQ(at(p, "b").timelineStart, frames(90));

    p = makeProject();
    done = replaceClipMedia(p, kSeq, ClipId{"a"}, AssetId{"short"}, {.stretchShortMedia = true});
    ASSERT_TRUE(done);
    EXPECT_TRUE(done->stretched);
    EXPECT_EQ(at(p, "a").duration, frames(90));
    EXPECT_NEAR(at(p, "a").timeRemap.rate, 40.0 / 90.0, 1e-6);
    EXPECT_LE(at(p, "a").mapToSourceTime(frames(89)), frames(40));

    p = makeProject();
    done = replaceClipMedia(p, kSeq, ClipId{"a"}, AssetId{"silent"});
    ASSERT_TRUE(done);
    EXPECT_TRUE(done->soundRemoved);
    EXPECT_FALSE(exists(p, "a_s"));
    EXPECT_FALSE(at(p, "a").linkGroupId.has_value());

    p = makeProject();
    ASSERT_TRUE(replaceClipMedia(p, kSeq, ClipId{"b"}, AssetId{"photo"}, {.sourceStart = frames(33)}));
    EXPECT_EQ(at(p, "b").duration, frames(60));
    EXPECT_EQ(at(p, "b").sourceIn, frames(0));

    EXPECT_FALSE(replaceClipMedia(p, kSeq, ClipId{"b"}, AssetId{"song"}));
    EXPECT_FALSE(replaceClipMedia(p, kSeq, ClipId{"b"}, AssetId{"missing"}));
    p.sequences.at(kSeq).tracks[0].locked = true;
    EXPECT_FALSE(replaceClipMedia(p, kSeq, ClipId{"b"}, AssetId{"two"}));
}

TEST(PasteAttributesTest, CopiesOnlyTheChosenGroups) {
    Project p = makeProject();
    dressUp(at(p, "a"));
    dressUp(at(p, "a_s"));
    at(p, "a_s").audioSettings.muted = true;
    const auto copied = copyClipAttributes(p, kSeq, ClipId{"a"});
    ASSERT_TRUE(copied);
    EXPECT_EQ(copied->available & bit(ClipAttribute::TextStyle), 0U);
    EXPECT_EQ(copied->changed & bit(ClipAttribute::Speed), 0U);
    EXPECT_NE(copied->changed & bit(ClipAttribute::Audio), 0U);

    const Clip plain = at(p, "b");
    ASSERT_TRUE(pasteClipAttributes(p, kSeq, {ClipId{"b"}}, copied.value(),
                                    bit(ClipAttribute::Color) | bit(ClipAttribute::Effects) | bit(ClipAttribute::Masks)));
    EXPECT_EQ(at(p, "b").colorGrade, at(p, "a").colorGrade);
    EXPECT_EQ(at(p, "b").transform, plain.transform);
    EXPECT_EQ(at(p, "b").opacity, plain.opacity);
    ASSERT_EQ(at(p, "b").effects.size(), 1U);
    EXPECT_EQ(at(p, "b").effects[0].definitionId, "cutpro.glitch");
    EXPECT_NE(at(p, "b").effects[0].id, EffectId{"fx"});
    ASSERT_EQ(at(p, "b").masks.size(), 1U);
    EXPECT_NE(at(p, "b").masks[0].id, MaskId{"mask"});
    EXPECT_FALSE(at(p, "b").masks[0].trackerBinding.has_value());

    // The sound settings of the linked clip land on a clip that plays its own sound
    ASSERT_TRUE(pasteClipAttributes(p, kSeq, {ClipId{"b"}}, copied.value(), bit(ClipAttribute::Audio)));
    EXPECT_FLOAT_EQ(at(p, "b").audioSettings.gainDb.staticValue(), -6.0f);
    EXPECT_FALSE(at(p, "b").audioSettings.muted);
    ASSERT_TRUE(pasteClipAttributes(p, kSeq, {ClipId{"b"}}, copied.value(), copied->available));
    EXPECT_EQ(at(p, "b").transform, at(p, "a").transform);
    EXPECT_EQ(at(p, "b").blendMode, BlendMode::Screen);
    EXPECT_EQ(at(p, "b").source, plain.source);
    EXPECT_EQ(at(p, "b").timelineRange(), plain.timelineRange());
}

TEST(PasteAttributesTest, SpeedTextAndWrongTargets) {
    Project p = makeProject();
    ASSERT_TRUE(setClipSpeed(p, kSeq, ClipId{"a"}, 2.0));
    const auto fast = copyClipAttributes(p, kSeq, ClipId{"a"});
    ASSERT_TRUE(fast);
    EXPECT_NE(fast->changed & bit(ClipAttribute::Speed), 0U);
    ASSERT_TRUE(pasteClipAttributes(p, kSeq, {ClipId{"b"}}, fast.value(), bit(ClipAttribute::Speed)));
    EXPECT_EQ(at(p, "b").duration, frames(30));
    EXPECT_DOUBLE_EQ(at(p, "b").timeRemap.rate, 2.0);
    EXPECT_EQ(at(p, "b").timeRemap.effectiveSourceSpan(at(p, "b").duration), frames(60));

    // A sound clip has no picture settings
    EXPECT_FALSE(pasteClipAttributes(p, kSeq, {ClipId{"a_s"}}, fast.value(), bit(ClipAttribute::Color)));
    EXPECT_FALSE(pasteClipAttributes(p, kSeq, {ClipId{"b"}}, fast.value(), 0U));
    EXPECT_FALSE(copyClipAttributes(p, kSeq, ClipId{"nothing"}));

    Track titles;
    titles.id = TrackId{"v2"};
    TextClipSource styled;
    styled.text = "First";
    styled.style.fontSize = 120.0f;
    styled.inAnimation.type = TextInOutAnimationType::Fade;
    TextClipSource plain;
    plain.text = "Second";
    Clip t1 = clipOf("t1", "one", 0, 30, 0);
    Clip t2 = clipOf("t2", "one", 30, 30, 0);
    t1.source = styled;
    t2.source = plain;
    titles.clips = {t1, t2};
    p.sequences.at(kSeq).tracks.push_back(titles);
    const auto look = copyClipAttributes(p, kSeq, ClipId{"t1"});
    ASSERT_TRUE(look);
    EXPECT_EQ(look->available & (bit(ClipAttribute::Audio) | bit(ClipAttribute::Speed)), 0U);
    const auto changed = pasteClipAttributes(p, kSeq, {ClipId{"t2"}, ClipId{"b"}}, look.value(),
                                             bit(ClipAttribute::TextStyle) | bit(ClipAttribute::Animation));
    ASSERT_TRUE(changed);
    EXPECT_EQ(changed.value(), 2U);
    const auto& result = std::get<TextClipSource>(at(p, "t2").source);
    EXPECT_EQ(result.text, "Second");
    EXPECT_FLOAT_EQ(result.style.fontSize, 120.0f);
    EXPECT_EQ(result.inAnimation.type, TextInOutAnimationType::Fade);
}

TEST(MarkersTest, AddMoveFindRemoveAndSave) {
    Project p = makeProject();
    CommandStack stack;
    const auto edit = [&](EditMarkersCommand::Edit e, const char* key = "") {
        return stack.execute(std::make_unique<EditMarkersCommand>(kSeq, "Markers", std::move(e), key), p);
    };
    const auto addAt = [](std::int64_t f, MarkerColor color) {
        return [f, color](Sequence& s) -> Result<void> {
            const auto id = addMarker(s, frames(f), color);
            if (!id) return Err(id.error().code, id.error().message);
            return Result<void>::ok();
        };
    };
    ASSERT_TRUE(edit(addAt(60, MarkerColor::Red)));
    ASSERT_TRUE(edit(addAt(10, MarkerColor::Green)));
    ASSERT_TRUE(edit(addAt(60, MarkerColor::Blue))); // Already one there
    const Sequence& seq = p.sequences.at(kSeq);
    ASSERT_EQ(seq.markers.size(), 2U);
    EXPECT_EQ(seq.markers[0].time, frames(10));
    EXPECT_EQ(seq.markers[1].color, MarkerColor::Red);
    EXPECT_EQ(nextMarker(seq, frames(10)), &seq.markers[1]);
    EXPECT_EQ(nextMarker(seq, frames(60)), nullptr);
    EXPECT_EQ(previousMarker(seq, frames(60)), &seq.markers[0]);
    EXPECT_FALSE(edit(addAt(-5, MarkerColor::Red)));

    const MarkerId first = seq.markers[0].id;
    const std::size_t steps = stack.undoCount();
    for (std::int64_t f = 20; f <= 40; ++f) {
        ASSERT_TRUE(edit([&, f](Sequence& s) { return moveMarker(s, first, frames(f)); }, "drag1"));
    }
    EXPECT_EQ(stack.undoCount(), steps + 1U); // One drag, one step
    EXPECT_EQ(seq.markers[0].time, frames(40));
    ASSERT_TRUE(edit([&](Sequence& s) -> Result<void> {
        findMarker(s, first)->name = "Drop";
        findMarker(s, first)->note = "Cut here \"now\"";
        return Result<void>::ok();
    }));

    const auto json = serializeProjectToJson(p);
    ASSERT_TRUE(json);
    const auto loaded = deserializeProjectFromJson(json.value());
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded.value(), p);

    ASSERT_TRUE(edit([&](Sequence& s) { return removeMarker(s, first); }));
    EXPECT_EQ(seq.markers.size(), 1U);
    while (stack.canUndo()) ASSERT_TRUE(stack.undo(p));
    EXPECT_EQ(p, makeProject());
    // Projects saved before markers existed have no such field
    EXPECT_EQ(serializeProjectToJson(p)->find("markers"), std::string::npos);
    EXPECT_EQ(serializeProjectToJson(p)->find("multicams"), std::string::npos);
}

// Camera 1: clock 100..700. Camera 2: 0..900. Camera 3: 200..240. Recorder: 50..950.
CreateMulticamRequest threeCameras() {
    CreateMulticamRequest r;
    r.name = "Interview";
    r.angles = {{AssetId{"one"}, "Wide", frames(100)}, {AssetId{"two"}, "Close", frames(0)},
                {AssetId{"short"}, "Hands", frames(200)}, {AssetId{"song"}, "Recorder", frames(50)}};
    r.soundAngle = 3;
    r.timelineStart = frames(300);
    return r;
}

struct Multicam {
    Project p = makeProject();
    MulticamId id;
    std::vector<ClipId> clips;
    Multicam() {
        auto made = createMulticam(p, kSeq, threeCameras());
        EXPECT_TRUE(made) << (made ? "" : made.error().message);
        id = made->groupId;
        clips = made->videoClips;
    }
    Clip& clip(const ClipId& c) { return at(p, c.value().c_str()); }
    // Which angle shows at a timeline frame, and which moment of the shared clock
    std::pair<int, std::int64_t> shown(std::int64_t frame, TrackType type = TrackType::Video) {
        for (const Track& t : p.sequences.at(kSeq).tracks) {
            for (const Clip& c : t.clips) {
                if (t.type == type && c.multicam.has_value() && c.timelineRange().contains(frames(frame))) {
                    const auto a = c.multicam->angle;
                    EXPECT_EQ(assetOf(c), p.multicams[0].angles[a].assetId);
                    return {static_cast<int>(a),
                            (p.multicams[0].angles[a].syncStart + c.mapToSourceTime(frames(frame) - c.timelineStart))
                                .rescaledTo(kRate30).value()};
                }
            }
        }
        return {-1, -1};
    }
};

TEST(MulticamTest, LinesUpCamerasAndFillsGaps) {
    Multicam m;
    // The main camera where it ran, the second one before and after it; the clock never jumps
    using Shown = std::pair<int, std::int64_t>;
    EXPECT_EQ(m.shown(300), (Shown{1, 0}));
    EXPECT_EQ(m.shown(399), (Shown{1, 99}));
    EXPECT_EQ(m.shown(400), (Shown{0, 100}));
    EXPECT_EQ(m.shown(999), (Shown{0, 699}));
    EXPECT_EQ(m.shown(1000), (Shown{1, 700}));
    EXPECT_EQ(m.shown(1199), (Shown{1, 899}));
    EXPECT_EQ(m.shown(1200), (Shown{-1, -1})); // Only the recorder was still running
    EXPECT_EQ(m.shown(310, TrackType::Audio), (Shown{1, 10})); // Before the recorder started
    EXPECT_EQ(m.shown(360, TrackType::Audio), (Shown{3, 60}));
    EXPECT_EQ(m.shown(1100, TrackType::Audio), (Shown{3, 800}));
    for (const ClipId& id : m.clips) {
        EXPECT_TRUE(m.clip(id).audioSettings.muted);
        EXPECT_EQ(findClipsInLinkGroup(m.p.sequences.at(kSeq), *m.clip(id).linkGroupId).size(), 2U);
    }
    EXPECT_EQ(at(m.p, "a").timelineStart, frames(0)); // Other clips stay

    const auto json = serializeProjectToJson(m.p);
    ASSERT_TRUE(json);
    const auto loaded = deserializeProjectFromJson(json.value());
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded.value(), m.p);
}

TEST(MulticamTest, SwitchesCamerasInSync) {
    Multicam m;
    using Shown = std::pair<int, std::int64_t>;
    ClipId main;
    for (const ClipId& id : m.clips) {
        if (m.clip(id).multicam->angle == 0U) main = id;
    }
    const auto cut = switchAngle(m.p, kSeq, main, frames(450), 1);
    ASSERT_TRUE(cut) << cut.error().message;
    EXPECT_EQ(m.shown(449), (Shown{0, 149}));
    EXPECT_EQ(m.shown(450), (Shown{1, 150}));
    EXPECT_EQ(m.shown(450, TrackType::Audio), (Shown{3, 150})); // The sound goes on

    // Camera 3 ran from 200 to 240 only
    EXPECT_FALSE(switchAngle(m.p, kSeq, cut.value(), frames(470), 2));
    const auto hands = switchAngle(m.p, kSeq, cut.value(), frames(510), 2);
    ASSERT_TRUE(hands) << hands.error().message;
    EXPECT_EQ(m.shown(509), (Shown{1, 209}));
    EXPECT_EQ(m.shown(510), (Shown{2, 210}));
    EXPECT_EQ(m.shown(539), (Shown{2, 239}));
    EXPECT_EQ(m.shown(540), (Shown{1, 240}));

    // Without a cut the whole piece changes
    ASSERT_TRUE(switchAngle(m.p, kSeq, hands.value(), frames(520), 0, {.cut = false, .sound = true}));
    EXPECT_EQ(m.shown(510), (Shown{0, 210}));
    EXPECT_EQ(m.shown(510, TrackType::Audio), (Shown{0, 210}));
    EXPECT_EQ(m.shown(540, TrackType::Audio), (Shown{3, 240}));

    EXPECT_FALSE(switchAngle(m.p, kSeq, hands.value(), frames(520), 3)); // No picture
    EXPECT_FALSE(switchAngle(m.p, kSeq, hands.value(), frames(520), 7));
    EXPECT_FALSE(switchAngle(m.p, kSeq, ClipId{"a"}, frames(10), 1));
}

TEST(MulticamTest, NudgesOneCamera) {
    Multicam m;
    const auto sourceAt400 = [&] {
        for (const ClipId& id : m.clips) {
            if (m.clip(id).multicam->angle == 0U) return m.clip(id).sourceIn;
        }
        return frames(-1);
    };
    const RationalTime before = sourceAt400();
    ASSERT_TRUE(nudgeAngle(m.p, kSeq, m.id, 1, -3)); // Angle 1 starts the clock, so the others move
    EXPECT_EQ(m.p.multicams[0].angles[1].syncStart, frames(0));
    EXPECT_EQ(m.p.multicams[0].angles[0].syncStart, frames(103));
    EXPECT_EQ(m.clip(m.clips.front()).sourceIn, frames(3));
    EXPECT_EQ(sourceAt400(), before);
    EXPECT_FALSE(nudgeAngle(m.p, kSeq, m.id, 9, 1));

    // Shown later than its recording allows: the piece starts later, nothing else moves
    Multicam edge;
    const Clip first = edge.clip(edge.clips.front());
    ASSERT_EQ(first.sourceIn, frames(0));
    const std::uint32_t angle = first.multicam->angle;
    ASSERT_TRUE(nudgeAngle(edge.p, kSeq, edge.id, angle, 4));
    const Clip& later = edge.clip(edge.clips.front());
    EXPECT_EQ(later.sourceIn, frames(0));
    EXPECT_EQ(later.timelineStart, first.timelineStart + frames(4));
    EXPECT_EQ(later.timelineStart + later.duration, first.timelineStart + first.duration);
}

TEST(MulticamTest, ReplacesClipsAndChecksItsInput) {
    Project p = makeProject();
    CreateMulticamRequest r = threeCameras();
    r.replaces = {ClipId{"a"}, ClipId{"a_s"}, ClipId{"b"}};
    const auto made = createMulticam(p, kSeq, r);
    ASSERT_TRUE(made) << made.error().message;
    EXPECT_FALSE(exists(p, "a"));
    EXPECT_FALSE(exists(p, "a_s"));
    EXPECT_EQ(at(p, made->videoClips.front().value().c_str()).timelineStart, frames(0));
    EXPECT_EQ(p.sequences.at(kSeq).tracks.front().clips.size(), made->videoClips.size());

    r = threeCameras();
    r.angles.resize(1);
    EXPECT_FALSE(createMulticam(p, kSeq, r));
    r = threeCameras();
    r.angles[1].assetId = AssetId{"photo"};
    EXPECT_FALSE(createMulticam(p, kSeq, r));
    r = threeCameras();
    r.angles[1].assetId = r.angles[0].assetId;
    EXPECT_FALSE(createMulticam(p, kSeq, r));
}

TEST(MulticamTest, MonitorShowsEveryCameraAtTheSameMoment) {
    Multicam m;
    const Project monitor = makeMulticamMonitor(m.p, m.p.multicams[0], m.p.sequences.at(kSeq));
    const auto grid = SequenceSnapshot::create(monitor, *monitor.activeSequenceId, 1);
    ASSERT_TRUE(grid);
    EXPECT_EQ(grid.value()->tracks().size(), 3U); // Not the recorder
    const auto main = SequenceSnapshot::create(m.p, kSeq, 1);
    ASSERT_TRUE(main);
    EXPECT_EQ(multicamTimeAt(*main.value(), m.p.multicams[0], frames(520)), frames(220));
    EXPECT_FALSE(multicamTimeAt(*main.value(), m.p.multicams[0], frames(20)).has_value());
    EXPECT_EQ(grid.value()->clipsAt(frames(220)).size(), 3U);
    EXPECT_EQ(grid.value()->clipsAt(frames(50)).size(), 1U);
    EXPECT_TRUE(angleCovers(m.p, m.p.multicams[0], 2, frames(220)));
    EXPECT_FALSE(angleCovers(m.p, m.p.multicams[0], 2, frames(240)));

    EXPECT_FLOAT_EQ(multicamGridCell(1, 2).x, 0.5f);
    EXPECT_FLOAT_EQ(multicamGridCell(1, 2).y, 0.25f); // Two cameras: one row in the middle
    EXPECT_FLOAT_EQ(multicamGridCell(3, 4).y, 0.5f);
    EXPECT_NEAR(multicamGridCell(8, 9).x, 2.0f / 3.0f, 1e-6f);
}

} // namespace
} // namespace cutpro::core
