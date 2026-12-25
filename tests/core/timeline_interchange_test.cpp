#include <cutpro/core/serialization/timeline_interchange.h>

#include <cutpro/core/model/transition_catalog.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <variant>
#include <vector>

namespace cutpro::core {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path u8Path(std::u8string_view sv) {
    return fs::path(sv);
}

[[nodiscard]] std::string u8Str(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] bool hasReportCategory(const InterchangeReport& report, std::string_view cat) {
    return std::any_of(report.items.begin(), report.items.end(), [&](const InterchangeReportItem& it) {
        return it.category == cat;
    });
}

[[nodiscard]] bool hasReportSubstring(const InterchangeReport& report, std::string_view needle) {
    return std::any_of(report.items.begin(), report.items.end(), [&](const InterchangeReportItem& it) {
        return it.detail.find(needle) != std::string::npos ||
               it.category.find(needle) != std::string::npos;
    });
}

MediaAsset makeVideoAudioAsset(const std::string& id,
                               const fs::path& path,
                               const Rational& fps,
                               std::int64_t durationFrames,
                               std::uint32_t width = 1920,
                               std::uint32_t height = 1080) {
    MediaAsset a;
    a.id = AssetId{id};
    a.name = u8Str(path.filename());
    a.filePath = path;
    a.kind = MediaKind::VideoAudio;
    a.duration = RationalTime{durationFrames, fps};
    VideoStreamInfo vs;
    vs.width = width;
    vs.height = height;
    vs.nominalFps = fps;
    a.video = vs;
    AudioStreamInfo as;
    as.sampleRate = 48000;
    as.channels = 2;
    a.audio = as;
    return a;
}

TEST(TimelineInterchangeTest, SmpteTimecodeBordersAndDropFrameExactness) {
    // 29.97 fps Drop-Frame (`30000/1001`): drops `;00` and `;01` every minute EXCEPT multiples of 10
    ASSERT_TRUE(supportsDropFrame(kRate29_97));
    ASSERT_TRUE(supportsDropFrame(kRate59_94));
    ASSERT_FALSE(supportsDropFrame(kRate23_976));
    ASSERT_FALSE(supportsDropFrame(kRate24));
    ASSERT_FALSE(supportsDropFrame(kRate30));

    struct Case2997 {
        std::int64_t frame;
        const char* expectedTc;
    };
    const Case2997 cases2997Df[] = {
        {0, "00:00:00;00"},
        {29, "00:00:00;29"},
        {30, "00:00:01;00"},
        {1799, "00:00:59;29"},   // Just before 1-minute mark
        {1800, "00:01:00;02"},   // First dropped boundary (`;00` and `;01` skipped!)
        {1801, "00:01:00;03"},
        {3597, "00:01:59;29"},   // Just before 2-minute mark
        {3598, "00:02:00;02"},   // Second dropped boundary
        {17981, "00:09:59;29"},  // Just before 10-minute mark
        {17982, "00:10:00;00"},  // 10-minute mark: NO frames dropped!
        {17983, "00:10:00;01"},
        {17984, "00:10:00;02"},
        {19781, "00:10:59;29"},
        {19782, "00:11:00;02"},  // 11-minute mark: drops `;00` and `;01` again
        {107891, "00:59:59;29"},
        {107892, "01:00:00;00"}, // Exact 1-hour mark in 29.97 DF (`107,892` frames)
        {323676, "03:00:00;00"}, // Exact 3-hour mark (`3 * 107,892`)
    };

    for (const auto& c : cases2997Df) {
        const SmpteTimecode tc = frameIndexToSmpteTimecode(c.frame, kRate29_97, /*dropFrame=*/true);
        EXPECT_EQ(formatSmpteTimecode(tc), c.expectedTc) << "frame=" << c.frame;

        const auto parsed = parseSmpteTimecodeString(c.expectedTc, /*defaultDropFrame=*/false);
        ASSERT_TRUE(parsed.hasValue()) << c.expectedTc;
        EXPECT_TRUE(parsed->dropFrame);

        const auto backToFrame = smpteTimecodeToFrameIndex(*parsed, kRate29_97);
        ASSERT_TRUE(backToFrame.hasValue()) << c.expectedTc;
        EXPECT_EQ(*backToFrame, c.frame) << c.expectedTc;
    }

    // Skipped drop-frame labels (`00:01:00;00`, `00:01:00;01`, `00:09:00;01`) MUST fail validation
    for (const char* invalidDf : {"00:01:00;00", "00:01:00;01", "00:09:00;00", "00:09:00;01"}) {
        const auto parsed = parseSmpteTimecodeString(invalidDf, true);
        ASSERT_TRUE(parsed.hasValue());
        const auto res = smpteTimecodeToFrameIndex(*parsed, kRate29_97);
        EXPECT_FALSE(res.hasValue()) << "Expected skipped DF label to be rejected: " << invalidDf;
    }

    // Sweep every single frame across `[0 .. 20,000]` (past 11 minutes) to prove 1-to-1 bijection
    for (std::int64_t f = 0; f <= 20000; ++f) {
        const SmpteTimecode tc = frameIndexToSmpteTimecode(f, kRate29_97, true);
        const auto back = smpteTimecodeToFrameIndex(tc, kRate29_97);
        ASSERT_TRUE(back.hasValue()) << "f=" << f;
        ASSERT_EQ(*back, f);
    }

    // 59.94 fps Drop-Frame (`60000/1001`): drops `;00`..`;03` (4 frames) on non-10th minutes
    EXPECT_EQ(formatSmpteTimecode(frameIndexToSmpteTimecode(3599, kRate59_94, true)), "00:00:59;59");
    EXPECT_EQ(formatSmpteTimecode(frameIndexToSmpteTimecode(3600, kRate59_94, true)), "00:01:00;04");
    EXPECT_EQ(formatSmpteTimecode(frameIndexToSmpteTimecode(35963, kRate59_94, true)), "00:09:59;59");
    EXPECT_EQ(formatSmpteTimecode(frameIndexToSmpteTimecode(35964, kRate59_94, true)), "00:10:00;00");
    {
        const auto bad5994 = parseSmpteTimecodeString("00:01:00;03", true);
        ASSERT_TRUE(bad5994.hasValue());
        EXPECT_FALSE(smpteTimecodeToFrameIndex(*bad5994, kRate59_94).hasValue());
    }

    // 23.976 (`24000/1001`) and 29.97 Non-Drop-Frame (`NDF`)
    EXPECT_EQ(formatSmpteTimecode(frameIndexToSmpteTimecode(86400, kRate23_976, false)),
              "01:00:00:00");
    EXPECT_EQ(formatSmpteTimecode(frameIndexToSmpteTimecode(108000, kRate29_97, false)),
              "01:00:00:00");
}

TEST(TimelineInterchangeTest, LongTimeline2997DropFrameHasZeroDriftInXmlAndEdl) {
    Project proj;
    const fs::path mediaPath = u8Path(u8"D:/Editorial/LongInterview_2997.mov");
    proj.assets.emplace(AssetId{"a1"},
                        makeVideoAudioAsset("a1", mediaPath, kRate29_97, 450'000));

    Sequence seq;
    seq.id = SequenceId{"seq_long"};
    seq.name = "Three Hour Broadcast Cut";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate29_97;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    // Place cuts directly on sensitive minute, 10-minute, and multi-hour DF boundaries!
    struct Segment {
        std::int64_t recStartFrame;
        std::int64_t durFrames;
        std::int64_t srcInFrame;
    };
    const std::vector<Segment> segments = {
        {0, 1799, 100},          // Ends at 00:00:59;28
        {1799, 3, 5000},         // Straddles 00:00:59;29 -> 00:01:00;02 -> 00:01:00;03
        {17980, 5, 17981},       // Straddles 10-minute boundary 00:09:59;28 .. 00:10:00;02
        {107890, 10, 107892},    // Straddles 1-hour mark (01:00:00;00 = 107,892)
        {215784, 90, 200000},    // Exactly at 2-hour mark
        {323676, 1800, 310000},  // Exactly at 3-hour mark -> 3h 01m 00s;02
    };

    for (std::size_t i = 0; i < segments.size(); ++i) {
        Clip c;
        c.id = ClipId{"c_" + std::to_string(i + 1)};
        c.name = "Seg_" + std::to_string(i + 1);
        c.source = MediaClipSource{AssetId{"a1"}};
        c.timelineStart = RationalTime{segments[i].recStartFrame, kRate29_97};
        c.duration = RationalTime{segments[i].durFrames, kRate29_97};
        c.sourceIn = RationalTime{segments[i].srcInFrame, kRate29_97};
        v1.clips.push_back(std::move(c));
    }
    seq.tracks.push_back(std::move(v1));
    proj.sequences.emplace(seq.id, seq);

    // 1) FCP7 XML round-trip
    TimelineExportOptions xmlOpts{TimelineInterchangeFormat::Fcp7Xml, /*dropFrame=*/true};
    const auto xmlOut = exportSequenceToInterchange(proj, seq.id, xmlOpts);
    ASSERT_TRUE(xmlOut.hasValue());
    EXPECT_NE(xmlOut->xmlContent.find("<displayformat>DF</displayformat>"), std::string::npos);

    const auto xmlIn = importSequenceFromFcp7Xml(xmlOut->xmlContent);
    ASSERT_TRUE(xmlIn.hasValue());
    EXPECT_EQ(xmlIn->sequence.frameRate, kRate29_97);
    ASSERT_GE(xmlIn->sequence.tracks.size(), 1U);
    ASSERT_EQ(xmlIn->sequence.tracks[0].clips.size(), segments.size());
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const Clip& got = xmlIn->sequence.tracks[0].clips[i];
        EXPECT_EQ(got.timelineStart, (RationalTime{segments[i].recStartFrame, kRate29_97})) << i;
        EXPECT_EQ(got.duration, (RationalTime{segments[i].durFrames, kRate29_97})) << i;
        EXPECT_EQ(got.sourceIn, (RationalTime{segments[i].srcInFrame, kRate29_97})) << i;
    }

    // 2) CMX 3600 EDL Drop-Frame round-trip (timecode string -> frame index -> RationalTime!)
    TimelineExportOptions edlOpts{TimelineInterchangeFormat::Cmx3600Edl, /*dropFrame=*/true};
    const auto edlOut = exportSequenceToInterchange(proj, seq.id, edlOpts);
    ASSERT_TRUE(edlOut.hasValue());
    ASSERT_EQ(edlOut->edlFiles.size(), 1U);
    EXPECT_NE(edlOut->edlFiles[0].content.find("FCM: DROP FRAME"), std::string::npos);
    EXPECT_NE(edlOut->edlFiles[0].content.find("03:00:00;00"), std::string::npos);

    TimelineImportOptions edlImpOpts;
    edlImpOpts.fallbackFrameRate = kRate29_97;
    const auto edlIn = importSequenceFromCmx3600Edl(edlOut->edlFiles[0].content, edlImpOpts);
    ASSERT_TRUE(edlIn.hasValue());
    EXPECT_EQ(edlIn->sequence.frameRate, kRate29_97);
    ASSERT_GE(edlIn->sequence.tracks.size(), 1U);
    ASSERT_EQ(edlIn->sequence.tracks[0].clips.size(), segments.size());
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const Clip& got = edlIn->sequence.tracks[0].clips[i];
        EXPECT_EQ(got.timelineStart, (RationalTime{segments[i].recStartFrame, kRate29_97})) << i;
        EXPECT_EQ(got.duration, (RationalTime{segments[i].durFrames, kRate29_97})) << i;
        EXPECT_EQ(got.sourceIn, (RationalTime{segments[i].srcInFrame, kRate29_97})) << i;
    }
}

TEST(TimelineInterchangeTest, FileUrlsHandleBanglaUnicodeSpacesAndWindowsDrives) {
    // Windows drive letter + spaces + `#` + `%` + Bengali Unicode characters
    const fs::path banglaWin = u8Path(
        u8"D:\\প্রজেক্ট ফাইল\\আমার ভিডিও #1 (100% ফাইনাল)\\বাংলা ক্লিপ ০১.mp4");
    const std::string url = pathToFileUrl(banglaWin);
    EXPECT_TRUE(url.starts_with("file://localhost/D:/")) << url;
    EXPECT_EQ(url.find(' '), std::string::npos) << url;
    EXPECT_EQ(url.find('#'), std::string::npos) << url;

    const auto decoded = fileUrlOrPathToPath(url);
    ASSERT_TRUE(decoded.hasValue()) << decoded.error().message;
    EXPECT_EQ(*decoded, banglaWin.lexically_normal());

    // Premiere Pro / Resolve `%3a` encoded Windows drive letter + `file:///` triple-slash form
    const auto pctDrive = fileUrlOrPathToPath(
        "file://localhost/C%3a/My%20Footage/%E0%A6%AC%E0%A6%BE%E0%A6%82%E0%A6%B2%E0%A6%BE%20Clip.mov");
    ASSERT_TRUE(pctDrive.hasValue()) << pctDrive.error().message;
    EXPECT_EQ(*pctDrive, u8Path(u8"C:\\My Footage\\বাংলা Clip.mov").lexically_normal());

    const auto tripleSlash = fileUrlOrPathToPath("file:///E:/Captures/Shot%2001.mxf");
    ASSERT_TRUE(tripleSlash.hasValue());
    EXPECT_EQ(*tripleSlash, u8Path(u8"E:\\Captures\\Shot 01.mxf").lexically_normal());

    // UNC network share path
    const fs::path unc = u8Path(u8"\\\\edit-nas\\shared_media\\বাংলা\\camA 01.mov");
    const std::string uncUrl = pathToFileUrl(unc);
    EXPECT_TRUE(uncUrl.starts_with("file://edit-nas/shared_media/")) << uncUrl;
    const auto uncRoundTrip = fileUrlOrPathToPath(uncUrl);
    ASSERT_TRUE(uncRoundTrip.hasValue()) << uncRoundTrip.error().message;
    EXPECT_EQ(*uncRoundTrip, unc.lexically_normal());

    // Relative path resolved against `baseDirectory`
    const fs::path baseDir = u8Path(u8"D:\\Projects\\クライアント");
    const auto relResolved = fileUrlOrPathToPath("media/sub clip.mp4", baseDir);
    ASSERT_TRUE(relResolved.hasValue());
    EXPECT_EQ(*relResolved, (baseDir / "media" / "sub clip.mp4").lexically_normal());

    // Security: reject remote HTTP/HTTPS schemes and encoded NUL bytes
    EXPECT_FALSE(fileUrlOrPathToPath("http://example.com/video.mp4").hasValue());
    EXPECT_FALSE(fileUrlOrPathToPath("https://evil.invalid/payload.xml").hasValue());
    EXPECT_FALSE(fileUrlOrPathToPath("file://localhost/D:/bad%00name.mp4").hasValue());
    EXPECT_FALSE(fileUrlOrPathToPath("").hasValue());
}

TEST(TimelineInterchangeTest, Fcp7XmlFullRoundTripAndPremiereResolveVariants) {
    Project proj;

    const fs::path pathA =
        u8Path(u8"D:\\Media\\বাংলা ফোল্ডার\\A001 Camera #1 (23.976).mov");
    const fs::path pathB =
        u8Path(u8"D:\\Media\\Second Folder\\B002 B-Roll.mp4");
    const fs::path pathMusic =
        u8Path(u8"D:\\Audio\\Theme Song Final.wav");

    proj.assets.emplace(AssetId{"asset_a"},
                        makeVideoAudioAsset("asset_a", pathA, kRate23_976, 2400, 1080, 1920));
    proj.assets.emplace(AssetId{"asset_b"},
                        makeVideoAudioAsset("asset_b", pathB, kRate23_976, 2400, 1080, 1920));
    MediaAsset musicAsset;
    musicAsset.id = AssetId{"asset_m"};
    musicAsset.name = "Theme Song Final.wav";
    musicAsset.filePath = pathMusic;
    musicAsset.kind = MediaKind::Audio;
    musicAsset.duration = RationalTime{4800, kRate23_976};
    musicAsset.audio = AudioStreamInfo{48000, 2, {}};
    proj.assets.emplace(musicAsset.id, musicAsset);

    Sequence seq;
    seq.id = SequenceId{"seq_vertical"};
    seq.name = "Social Cut বাংলা";
    seq.width = 1080;
    seq.height = 1920;
    seq.frameRate = kRate23_976;
    seq.sampleRate = 48000;

    // V1: two adjacent clips with Cross Dissolve, linked to A1, keyframed transform & opacity
    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;
    v1.visible = true;
    v1.locked = false;

    Clip vc1;
    vc1.id = ClipId{"vc1"};
    vc1.name = "Opening Shot";
    vc1.source = MediaClipSource{AssetId{"asset_a"}};
    vc1.timelineStart = RationalTime{0, kRate23_976};
    vc1.duration = RationalTime{120, kRate23_976};
    vc1.sourceIn = RationalTime{48, kRate23_976}; // Trimmed in-point!
    vc1.linkGroupId = LinkGroupId{"lg_1"};
    vc1.opacity.setKeyframes({
        Keyframe<float>{RationalTime{0, kRate23_976}, 0.25f, InterpolationMode::Linear},
        Keyframe<float>{RationalTime{60, kRate23_976}, 1.0f, InterpolationMode::Linear},
    });
    vc1.transform.position.setKeyframes({
        Keyframe<Vec2>{RationalTime{0, kRate23_976}, Vec2{-0.15f, 0.20f}, InterpolationMode::Linear},
        Keyframe<Vec2>{RationalTime{120, kRate23_976}, Vec2{0.10f, -0.05f}, InterpolationMode::Linear},
    });
    vc1.transform.scale.setKeyframes({
        Keyframe<Vec2>{RationalTime{0, kRate23_976}, Vec2{1.0f, 1.0f}, InterpolationMode::Linear},
        Keyframe<Vec2>{RationalTime{120, kRate23_976}, Vec2{1.35f, 1.35f}, InterpolationMode::Linear},
    });
    vc1.transform.rotationDegrees.setKeyframes({
        Keyframe<float>{RationalTime{0, kRate23_976}, -5.0f, InterpolationMode::Linear},
        Keyframe<float>{RationalTime{120, kRate23_976}, 12.5f, InterpolationMode::Linear},
    });

    Clip vc2;
    vc2.id = ClipId{"vc2"};
    vc2.name = "Speed & Reverse B-Roll";
    vc2.source = MediaClipSource{AssetId{"asset_b"}};
    vc2.timelineStart = RationalTime{120, kRate23_976};
    vc2.duration = RationalTime{96, kRate23_976};
    vc2.sourceIn = RationalTime{72, kRate23_976};
    vc2.timeRemap.mode = TimeRemapMode::Constant;
    vc2.timeRemap.rate = 2.0;
    vc2.timeRemap.reverse = true;
    vc2.timeRemap.constantSourceSpan = RationalTime{192, kRate23_976};
    vc2.opacity.setStaticValue(0.8f);
    vc2.transform.position.setStaticValue(Vec2{0.25f, -0.125f});
    vc2.transform.scale.setStaticValue(Vec2{1.5f, 1.5f});
    vc2.transform.rotationDegrees.setStaticValue(15.0f);

    v1.clips.push_back(vc1);
    v1.clips.push_back(vc2);

    Transition diss;
    diss.id = TransitionId{"tr_1"};
    diss.fromClipId = ClipId{"vc1"};
    diss.toClipId = ClipId{"vc2"};
    diss.alignment = CutAlignment::Center;
    diss.duration = RationalTime{24, kRate23_976};
    diss.shaderId = "cutpro.transition.cross_dissolve";
    v1.transitions.push_back(diss);

    // V2: hidden (`visible = false`) and `locked = true` overlay track with disabled clip
    Track v2;
    v2.id = TrackId{"v2"};
    v2.name = "V2";
    v2.type = TrackType::Video;
    v2.visible = false;
    v2.locked = true;
    Clip vcOverlay;
    vcOverlay.id = ClipId{"vc_ov"};
    vcOverlay.name = "Disabled Cutaway";
    vcOverlay.enabled = false;
    vcOverlay.source = MediaClipSource{AssetId{"asset_a"}}; // Reuses `asset_a` (`<file id="..."/>`)
    vcOverlay.timelineStart = RationalTime{24, kRate23_976};
    vcOverlay.duration = RationalTime{48, kRate23_976};
    vcOverlay.sourceIn = RationalTime{10, kRate23_976};
    v2.clips.push_back(vcOverlay);

    // A1: linked audio for `vc1` with animated gainDb
    Track a1;
    a1.id = TrackId{"a1"};
    a1.name = "A1";
    a1.type = TrackType::Audio;
    Clip ac1;
    ac1.id = ClipId{"ac1"};
    ac1.name = "Opening Shot";
    ac1.source = MediaClipSource{AssetId{"asset_a"}};
    ac1.timelineStart = RationalTime{0, kRate23_976};
    ac1.duration = RationalTime{120, kRate23_976};
    ac1.sourceIn = RationalTime{48, kRate23_976};
    ac1.linkGroupId = LinkGroupId{"lg_1"};
    ac1.audioSettings.gainDb.setKeyframes({
        Keyframe<float>{RationalTime{0, kRate23_976}, -6.0f, InterpolationMode::Linear},
        Keyframe<float>{RationalTime{120, kRate23_976}, 3.0f, InterpolationMode::Linear},
    });
    a1.clips.push_back(ac1);

    // A2: muted + locked music track with static -12 dB gain
    Track a2;
    a2.id = TrackId{"a2"};
    a2.name = "A2";
    a2.type = TrackType::Audio;
    a2.muted = true;
    a2.locked = true;
    Clip acMusic;
    acMusic.id = ClipId{"ac_m"};
    acMusic.name = "Bed Music";
    acMusic.source = MediaClipSource{AssetId{"asset_m"}};
    acMusic.timelineStart = RationalTime{12, kRate23_976};
    acMusic.duration = RationalTime{180, kRate23_976};
    acMusic.sourceIn = RationalTime{24, kRate23_976};
    acMusic.audioSettings.gainDb.setStaticValue(-12.0f);
    a2.clips.push_back(acMusic);

    seq.tracks = {v1, v2, a1, a2};
    seq.markers = {
        TimelineMarker{MarkerId{"m1"}, RationalTime{0, kRate23_976}, "Intro", "Hook beat", MarkerColor::Green},
        TimelineMarker{MarkerId{"m2"}, RationalTime{120, kRate23_976}, "Cut Point", "Dissolve center", MarkerColor::Red},
    };
    proj.sequences.emplace(seq.id, seq);

    TimelineExportOptions opts{TimelineInterchangeFormat::Fcp7Xml, false};
    const auto exported = exportSequenceToInterchange(proj, seq.id, opts);
    ASSERT_TRUE(exported.hasValue());
    EXPECT_TRUE(exported->report.empty()) << "Pure supported features should produce 0 warnings!";
    // Second usage of `asset_a` must emit `<file id="file-1"/>` back-reference
    EXPECT_NE(exported->xmlContent.find("<file id=\"file-1\"/>"), std::string::npos);

    const auto importedRes = importSequenceFromFcp7Xml(exported->xmlContent);
    ASSERT_TRUE(importedRes.hasValue()) << importedRes.error().message;
    EXPECT_TRUE(importedRes->report.empty());

    const Sequence& got = importedRes->sequence;
    EXPECT_EQ(got.name, "Social Cut বাংলা");
    EXPECT_EQ(got.width, 1080U);
    EXPECT_EQ(got.height, 1920U);
    EXPECT_EQ(got.frameRate, kRate23_976);
    EXPECT_EQ(got.sampleRate, 48000U);
    ASSERT_EQ(got.tracks.size(), 4U);
    EXPECT_EQ(importedRes->assets.size(), 3U);

    // Check track enable & lock flags
    EXPECT_TRUE(got.tracks[0].visible);
    EXPECT_FALSE(got.tracks[0].locked);
    EXPECT_FALSE(got.tracks[1].visible);
    EXPECT_TRUE(got.tracks[1].locked);
    EXPECT_FALSE(got.tracks[2].muted);
    EXPECT_FALSE(got.tracks[2].locked);
    EXPECT_TRUE(got.tracks[3].muted);
    EXPECT_TRUE(got.tracks[3].locked);

    // Check V1 clips, keyframes, speed/reverse, and Cross Dissolve
    ASSERT_EQ(got.tracks[0].clips.size(), 2U);
    const Clip& gotVc1 = got.tracks[0].clips[0];
    const Clip& gotVc2 = got.tracks[0].clips[1];
    EXPECT_EQ(gotVc1.name, "Opening Shot");
    EXPECT_EQ(gotVc1.timelineStart, (RationalTime{0, kRate23_976}));
    EXPECT_EQ(gotVc1.duration, (RationalTime{120, kRate23_976}));
    EXPECT_EQ(gotVc1.sourceIn, (RationalTime{48, kRate23_976}));
    EXPECT_NEAR(gotVc1.opacity.evaluate(RationalTime{0, kRate23_976}), 0.25f, 1e-4f);
    EXPECT_NEAR(gotVc1.opacity.evaluate(RationalTime{30, kRate23_976}), 0.625f, 1e-3f);
    EXPECT_NEAR(gotVc1.opacity.evaluate(RationalTime{60, kRate23_976}), 1.0f, 1e-4f);
    EXPECT_NEAR(gotVc1.transform.evaluatePosition(RationalTime{60, kRate23_976}).x, -0.025f, 1e-4f);
    EXPECT_NEAR(gotVc1.transform.evaluatePosition(RationalTime{60, kRate23_976}).y, 0.075f, 1e-4f);
    EXPECT_NEAR(gotVc1.transform.evaluateScale(RationalTime{120, kRate23_976}).x, 1.35f, 1e-4f);
    EXPECT_NEAR(gotVc1.transform.rotationDegrees.evaluate(RationalTime{120, kRate23_976}), 12.5f, 1e-4f);

    EXPECT_EQ(gotVc2.name, "Speed & Reverse B-Roll");
    EXPECT_EQ(gotVc2.timelineStart, (RationalTime{120, kRate23_976}));
    EXPECT_EQ(gotVc2.duration, (RationalTime{96, kRate23_976}));
    EXPECT_EQ(gotVc2.sourceIn, (RationalTime{72, kRate23_976}));
    EXPECT_NEAR(gotVc2.timeRemap.rate, 2.0, 1e-4);
    EXPECT_TRUE(gotVc2.timeRemap.reverse);
    EXPECT_NEAR(gotVc2.opacity.staticValue(), 0.8f, 1e-4f);
    EXPECT_NEAR(gotVc2.transform.evaluatePosition(RationalTime{0, kRate23_976}).x, 0.25f, 1e-4f);
    EXPECT_NEAR(gotVc2.transform.evaluateScale(RationalTime{0, kRate23_976}).x, 1.5f, 1e-4f);
    EXPECT_NEAR(gotVc2.transform.rotationDegrees.staticValue(), 15.0f, 1e-4f);

    ASSERT_EQ(got.tracks[0].transitions.size(), 1U);
    EXPECT_EQ(got.tracks[0].transitions[0].fromClipId, gotVc1.id);
    EXPECT_EQ(got.tracks[0].transitions[0].toClipId, gotVc2.id);
    EXPECT_EQ(got.tracks[0].transitions[0].duration, (RationalTime{24, kRate23_976}));
    EXPECT_EQ(got.tracks[0].transitions[0].alignment, CutAlignment::Center);

    // Check disabled clip on V2
    ASSERT_EQ(got.tracks[1].clips.size(), 1U);
    EXPECT_FALSE(got.tracks[1].clips[0].enabled);

    // Check linked A/V between V1[0] and A1[0] + audio gain keyframes
    ASSERT_EQ(got.tracks[2].clips.size(), 1U);
    const Clip& gotAc1 = got.tracks[2].clips[0];
    ASSERT_TRUE(gotVc1.linkGroupId.has_value());
    ASSERT_TRUE(gotAc1.linkGroupId.has_value());
    EXPECT_EQ(*gotVc1.linkGroupId, *gotAc1.linkGroupId);
    EXPECT_NEAR(gotAc1.audioSettings.gainDb.evaluate(RationalTime{0, kRate23_976}), -6.0f, 0.02f);
    EXPECT_NEAR(gotAc1.audioSettings.gainDb.evaluate(RationalTime{120, kRate23_976}), 3.0f, 0.02f);

    ASSERT_EQ(got.tracks[3].clips.size(), 1U);
    EXPECT_NEAR(got.tracks[3].clips[0].audioSettings.gainDb.staticValue(), -12.0f, 0.02f);

    // Check sequence markers
    ASSERT_EQ(got.markers.size(), 2U);
    EXPECT_EQ(got.markers[0].time, (RationalTime{0, kRate23_976}));
    EXPECT_EQ(got.markers[0].name, "Intro");
    EXPECT_EQ(got.markers[0].note, "Hook beat");
    EXPECT_EQ(got.markers[0].color, MarkerColor::Green);
    EXPECT_EQ(got.markers[1].time, (RationalTime{120, kRate23_976}));
    EXPECT_EQ(got.markers[1].color, MarkerColor::Red);

    // Verify Premiere Pro / DaVinci Resolve `<project><children><sequence>` + `-1` transition-bridged clips
    const char* resolveStyleXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE xmeml>
<xmeml version="5">
  <project>
    <name>Resolve Export</name>
    <children>
      <bin>
        <children>
          <clip id="masterclip-1">
            <file id="file-shared">
              <name>CamA.mov</name>
              <pathurl>file://localhost/D%3a/Rushes/CamA.mov</pathurl>
              <rate><timebase>60</timebase><ntsc>TRUE</ntsc></rate>
              <duration>600</duration>
              <media><video><samplecharacteristics><width>1920</width><height>1080</height></samplecharacteristics></video></media>
            </file>
          </clip>
        </children>
      </bin>
      <sequence id="seq-r1">
        <name>Resolve Edit</name>
        <rate><timebase>30</timebase><ntsc>TRUE</ntsc></rate>
        <media>
          <video>
            <format><samplecharacteristics><width>1920</width><height>1080</height></samplecharacteristics></format>
            <track>
              <clipitem id="ci-1">
                <name>Shot 1</name>
                <rate><timebase>60</timebase><ntsc>TRUE</ntsc></rate>
                <start>0</start>
                <end>-1</end>
                <in>0</in>
                <out>180</out>
                <file id="file-shared"/>
                <filter>
                  <effect>
                    <name>Opacity</name>
                    <effectid>opacity</effectid>
                    <parameter>
                      <parameterid>opacity</parameterid>
                      <value>100</value>
                      <keyframe><when>0</when><value>50</value></keyframe>
                      <keyframe><when>120</when><value>100</value></keyframe>
                    </parameter>
                  </effect>
                </filter>
              </clipitem>
              <transitionitem>
                <start>75</start>
                <end>105</end>
                <alignment>center</alignment>
                <effect><name>Cross Dissolve</name><effectid>Cross Dissolve</effectid></effect>
              </transitionitem>
              <clipitem id="ci-2">
                <name>Shot 2</name>
                <rate><timebase>30</timebase><ntsc>TRUE</ntsc></rate>
                <start>-1</start>
                <end>180</end>
                <in>20</in>
                <out>125</out>
                <file id="file-shared"/>
              </clipitem>
            </track>
          </video>
        </media>
      </sequence>
    </children>
  </project>
</xmeml>)xml";

    const auto resImp = importSequenceFromFcp7Xml(resolveStyleXml);
    ASSERT_TRUE(resImp.hasValue()) << resImp.error().message;
    EXPECT_EQ(resImp->sequence.frameRate, kRate29_97);
    ASSERT_EQ(resImp->sequence.tracks[0].clips.size(), 2U);
    // Cut frame of `[75, 105]` center transition is `90`!
    EXPECT_EQ(resImp->sequence.tracks[0].clips[0].timelineStart, (RationalTime{0, kRate29_97}));
    EXPECT_EQ(resImp->sequence.tracks[0].clips[0].duration, (RationalTime{90, kRate29_97}));
    // `when=120` in 59.94 clipItemRate == `60` frames in 29.97 seqRate!
    EXPECT_NEAR(resImp->sequence.tracks[0].clips[0].opacity.evaluate(RationalTime{60, kRate29_97}),
                1.0f,
                1e-4f);
    EXPECT_EQ(resImp->sequence.tracks[0].clips[1].timelineStart, (RationalTime{90, kRate29_97}));
    EXPECT_EQ(resImp->sequence.tracks[0].clips[1].duration, (RationalTime{90, kRate29_97}));
    EXPECT_EQ(resImp->sequence.tracks[0].clips[1].sourceIn, (RationalTime{35, kRate29_97}));
    ASSERT_EQ(resImp->sequence.tracks[0].transitions.size(), 1U);
}

TEST(TimelineInterchangeTest, Cmx3600EdlRoundTripMultiVideoTrackFilesAndOverwriteProtection) {
    static std::atomic<int> sTmpCounter{0};
    const fs::path tempDir =
        fs::temp_directory_path() /
        ("cutpro_edl_core_" + std::to_string(++sTmpCounter) + "_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(tempDir);

    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } cleanup{tempDir};

    Project proj;
    const fs::path file1 = tempDir / u8Path(u8"বাংলা শট 01.mov");
    const fs::path file2 = tempDir / u8Path(u8"Cutaway B02.mov");
    proj.assets.emplace(AssetId{"a1"}, makeVideoAudioAsset("a1", file1, kRate29_97, 900));
    proj.assets.emplace(AssetId{"a2"}, makeVideoAudioAsset("a2", file2, kRate29_97, 900));

    Sequence seq;
    seq.id = SequenceId{"seq_edl"};
    seq.name = "EDL Assembly";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate29_97;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Clip c1;
    c1.id = ClipId{"c1"};
    c1.name = "Intro বাংলা";
    c1.source = MediaClipSource{AssetId{"a1"}};
    c1.timelineStart = RationalTime{0, kRate29_97};
    c1.duration = RationalTime{90, kRate29_97};
    c1.sourceIn = RationalTime{30, kRate29_97};
    c1.linkGroupId = LinkGroupId{"lg1"};

    Clip c2;
    c2.id = ClipId{"c2"};
    c2.name = "Fast Action";
    c2.source = MediaClipSource{AssetId{"a2"}};
    c2.timelineStart = RationalTime{90, kRate29_97};
    c2.duration = RationalTime{60, kRate29_97};
    c2.sourceIn = RationalTime{15, kRate29_97};
    c2.timeRemap.rate = 1.5;
    c2.timeRemap.constantSourceSpan = RationalTime{90, kRate29_97};
    v1.clips = {c1, c2};

    Transition diss;
    diss.id = TransitionId{"tr1"};
    diss.fromClipId = c1.id;
    diss.toClipId = c2.id;
    diss.alignment = CutAlignment::Out;
    diss.duration = RationalTime{15, kRate29_97};
    diss.shaderId = "cutpro.transition.cross_dissolve";
    v1.transitions.push_back(diss);

    Track v2;
    v2.id = TrackId{"v2"};
    v2.name = "B-Roll";
    v2.type = TrackType::Video;
    Clip overlay;
    overlay.id = ClipId{"ov1"};
    overlay.name = "Overlay Insert";
    overlay.source = MediaClipSource{AssetId{"a2"}};
    overlay.timelineStart = RationalTime{45, kRate29_97};
    overlay.duration = RationalTime{30, kRate29_97};
    overlay.sourceIn = RationalTime{100, kRate29_97};
    v2.clips.push_back(overlay);

    Track a1;
    a1.id = TrackId{"a1_trk"};
    a1.name = "A1";
    a1.type = TrackType::Audio;
    Clip ac1 = c1;
    ac1.id = ClipId{"ac1"};
    a1.clips.push_back(ac1);

    seq.tracks = {v1, v2, a1};
    seq.markers.push_back(
        TimelineMarker{MarkerId{"mk1"}, RationalTime{90, kRate29_97}, "Beat", "", MarkerColor::Yellow});
    proj.sequences.emplace(seq.id, seq);

    TimelineExportOptions edlOpts{TimelineInterchangeFormat::Cmx3600Edl, true};
    const auto pkg = exportSequenceToInterchange(proj, seq.id, edlOpts);
    ASSERT_TRUE(pkg.hasValue());
    // Two non-empty video tracks -> two separate `.edl` files + pre-export report warning!
    ASSERT_EQ(pkg->edlFiles.size(), 2U);
    EXPECT_TRUE(hasReportCategory(pkg->report, "Tracks"));
    EXPECT_NE(pkg->edlFiles[0].content.find("* FROM CLIP NAME: Intro বাংলা"), std::string::npos);
    EXPECT_NE(pkg->edlFiles[0].content.find("M2   "), std::string::npos);
    EXPECT_NE(pkg->edlFiles[0].content.find("AA/V"), std::string::npos);

    const fs::path primaryOut = tempDir / "assembly.edl";
    const auto resolvedPaths = resolveEdlOutputPaths(primaryOut, pkg->edlFiles);
    ASSERT_EQ(resolvedPaths.size(), 2U);
    EXPECT_EQ(resolvedPaths[0].filename(), fs::path("assembly.edl"));
    EXPECT_EQ(resolvedPaths[1].filename(), fs::path("assembly_B-Roll.edl"));

    const auto saved1 = saveTimelineInterchangeFiles(*pkg, primaryOut, /*allowOverwrite=*/false);
    ASSERT_TRUE(saved1.hasValue());
    ASSERT_EQ(saved1->size(), 2U);
    EXPECT_TRUE(fs::exists(saved1->at(0)));
    EXPECT_TRUE(fs::exists(saved1->at(1)));

    // Second write with `allowOverwrite = false` MUST fail with `AlreadyExists`
    const auto conflict = saveTimelineInterchangeFiles(*pkg, primaryOut, /*allowOverwrite=*/false);
    ASSERT_FALSE(conflict.hasValue());
    EXPECT_EQ(conflict.error().code, ErrorCode::AlreadyExists);

    // Explicit `allowOverwrite = true` succeeds atomically
    const auto savedOverwrite = saveTimelineInterchangeFiles(*pkg, primaryOut, /*allowOverwrite=*/true);
    ASSERT_TRUE(savedOverwrite.hasValue());

    // Read V1 `.edl` back from disk and verify exact positions, linked A/V, speed, dissolve, marker
    TimelineImportOptions impOpts;
    impOpts.fallbackFrameRate = kRate29_97;
    const auto loaded = loadTimelineInterchangeFile(saved1->at(0), impOpts);
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    const Sequence& got = loaded->sequence;
    ASSERT_EQ(got.tracks.size(), 2U);
    ASSERT_EQ(got.tracks[0].clips.size(), 2U);
    ASSERT_EQ(got.tracks[1].clips.size(), 1U);

    EXPECT_EQ(got.tracks[0].clips[0].name, "Intro বাংলা");
    EXPECT_EQ(got.tracks[0].clips[0].timelineStart, (RationalTime{0, kRate29_97}));
    EXPECT_EQ(got.tracks[0].clips[0].duration, (RationalTime{90, kRate29_97}));
    EXPECT_EQ(got.tracks[0].clips[0].sourceIn, (RationalTime{30, kRate29_97}));
    ASSERT_TRUE(got.tracks[0].clips[0].linkGroupId.has_value());
    EXPECT_EQ(got.tracks[0].clips[0].linkGroupId, got.tracks[1].clips[0].linkGroupId);

    EXPECT_EQ(got.tracks[0].clips[1].name, "Fast Action");
    EXPECT_EQ(got.tracks[0].clips[1].timelineStart, (RationalTime{90, kRate29_97}));
    EXPECT_EQ(got.tracks[0].clips[1].duration, (RationalTime{60, kRate29_97}));
    EXPECT_EQ(got.tracks[0].clips[1].sourceIn, (RationalTime{15, kRate29_97}));
    EXPECT_NEAR(got.tracks[0].clips[1].timeRemap.rate, 1.5, 1e-2);

    ASSERT_EQ(got.tracks[0].transitions.size(), 1U);
    EXPECT_EQ(got.tracks[0].transitions[0].duration, (RationalTime{15, kRate29_97}));
    ASSERT_EQ(got.markers.size(), 1U);
    EXPECT_EQ(got.markers[0].time, (RationalTime{90, kRate29_97}));
    EXPECT_EQ(got.markers[0].color, MarkerColor::Yellow);
}

TEST(TimelineInterchangeTest, VariableFrameRateMediaUsesExactPresentationTimeWithoutDrift) {
    Project proj;

    MediaAsset vfrAsset;
    vfrAsset.id = AssetId{"vfr_phone"};
    vfrAsset.name = "Phone_ScreenCapture_VFR.mp4";
    vfrAsset.filePath = u8Path(u8"D:/Captures/Phone_ScreenCapture_VFR.mp4");
    vfrAsset.kind = MediaKind::VideoAudio;
    vfrAsset.duration = RationalTime{120'000, Rational{1000, 1}}; // 120.000s millisecond timebase
    VideoStreamInfo vs;
    vs.width = 1920;
    vs.height = 1080;
    vs.nominalFps = Rational{29917, 1000}; // Irregular VFR average FPS!
    vs.isVfr = true;
    vfrAsset.video = vs;
    proj.assets.emplace(vfrAsset.id, vfrAsset);

    Sequence seq;
    seq.id = SequenceId{"seq_vfr"};
    seq.name = "VFR Sequence";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate29_97;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Clip c;
    c.id = ClipId{"c_vfr"};
    c.name = "Phone Clip";
    c.source = MediaClipSource{AssetId{"vfr_phone"}};
    c.timelineStart = RationalTime{300, kRate29_97};
    c.duration = RationalTime{900, kRate29_97};
    // Exact PTS cut point (`10.01s` == frame 300 at 29.97)
    c.sourceIn = RationalTime{10010, Rational{1000, 1}};
    v1.clips.push_back(c);
    seq.tracks.push_back(v1);
    proj.sequences.emplace(seq.id, seq);

    TimelineExportOptions opts{TimelineInterchangeFormat::Fcp7Xml, true};
    const auto exported = exportSequenceToInterchange(proj, seq.id, opts);
    ASSERT_TRUE(exported.hasValue());
    EXPECT_TRUE(hasReportCategory(exported->report, "VFR Media"));

    const auto reimported = importSequenceFromFcp7Xml(exported->xmlContent);
    ASSERT_TRUE(reimported.hasValue());
    const Clip& got = reimported->sequence.tracks[0].clips[0];
    EXPECT_EQ(got.timelineStart, (RationalTime{300, kRate29_97}));
    EXPECT_EQ(got.duration, (RationalTime{900, kRate29_97}));
    EXPECT_NEAR(got.sourceIn.toSecondsDouble(), 10.01, 1e-6);
}

TEST(TimelineInterchangeTest, ReportsUnsupportedFeaturesBeforeExportAndAfterImport) {
    Project proj;
    MediaAsset logAsset = makeVideoAudioAsset("a_log", u8Path(u8"D:/Cam/SLog3.MP4"), kRate24, 500);
    logAsset.inputColorProfile = InputColorProfile::SonySLog3SGamut3Cine;
    proj.assets.emplace(logAsset.id, logAsset);

    Sequence seq;
    seq.id = SequenceId{"seq_rep"};
    seq.name = "Rich Sequence";
    seq.width = 1920;
    seq.height = 1080;
    seq.frameRate = kRate24;
    seq.masterBus.compressor.enabled = true;

    Track v1;
    v1.id = TrackId{"v1"};
    v1.name = "V1";
    v1.type = TrackType::Video;

    Clip graded;
    graded.id = ClipId{"c_graded"};
    graded.name = "Hero Shot";
    graded.source = MediaClipSource{AssetId{"a_log"}};
    graded.timelineStart = RationalTime{0, kRate24};
    graded.duration = RationalTime{48, kRate24};
    graded.colorGrade.sharpen = 0.5f;
    graded.blendMode = BlendMode::Multiply;
    graded.backgroundRemoval.enabled = true;
    graded.stabilization.enabled = true;
    graded.reframe.enabled = true;
    graded.masks.push_back(Mask{});
    graded.effects.push_back(EffectInstance{EffectId{"fx1"}, "blur", "Gaussian Blur", true, {}, {}});
    graded.timeRemap.mode = TimeRemapMode::SpeedRampCurve;
    graded.timeRemap.speedCurve.setKeyframes({
        Keyframe<double>{RationalTime{0, TimeRemap::normalizedCurveRate()}, 0.5, InterpolationMode::Bezier},
        Keyframe<double>{RationalTime{1000000, TimeRemap::normalizedCurveRate()}, 2.0, InterpolationMode::Bezier},
    });
    graded.opacity.setKeyframes({
        Keyframe<float>{RationalTime{0, kRate24}, 0.5f, InterpolationMode::Bezier},
        Keyframe<float>{RationalTime{24, kRate24}, 1.0f, InterpolationMode::Bezier},
    });
    graded.audioSettings.denoise.mode = NoiseReductionMode::Spectral;

    Clip frozen;
    frozen.id = ClipId{"c_freeze"};
    frozen.name = "Freeze End";
    frozen.source = MediaClipSource{AssetId{"a_log"}};
    frozen.timelineStart = RationalTime{48, kRate24};
    frozen.duration = RationalTime{24, kRate24};
    frozen.timeRemap.mode = TimeRemapMode::FreezeFrame;
    frozen.timeRemap.freezeFrame = true;

    Clip titleClip;
    titleClip.id = ClipId{"c_title"};
    titleClip.name = "Main Title";
    TextClipSource ts;
    ts.text = "Hello";
    titleClip.source = ts;
    titleClip.timelineStart = RationalTime{0, kRate24};
    titleClip.duration = RationalTime{24, kRate24};

    Clip stickerClip;
    stickerClip.id = ClipId{"c_sticker"};
    stickerClip.name = "Arrow Sticker";
    stickerClip.source = StickerClipSource{};
    stickerClip.timelineStart = RationalTime{24, kRate24};
    stickerClip.duration = RationalTime{24, kRate24};

    Clip adjClip;
    adjClip.id = ClipId{"c_adj"};
    adjClip.name = "Grade Layer";
    adjClip.source = AdjustmentLayerSource{};
    adjClip.timelineStart = RationalTime{0, kRate24};
    adjClip.duration = RationalTime{48, kRate24};

    v1.clips = {graded, frozen, titleClip, stickerClip, adjClip};

    Transition wipe;
    wipe.id = TransitionId{"tr_wipe"};
    wipe.fromClipId = graded.id;
    wipe.toClipId = frozen.id;
    wipe.duration = RationalTime{12, kRate24};
    wipe.shaderId = "cutpro.transition.wipe_left";
    v1.transitions.push_back(wipe);

    Track capTrack;
    capTrack.id = TrackId{"cap1"};
    capTrack.name = "Subtitles";
    capTrack.type = TrackType::Caption;
    CaptionSegment cue;
    cue.fullText = "Sub";
    capTrack.captionCues.push_back(cue);

    seq.tracks = {v1, capTrack};
    proj.sequences.emplace(seq.id, seq);

    // Pre-export inspection MUST list every single unsupported category
    const auto xmlRep = inspectSequenceForInterchange(
        proj, seq.id, TimelineExportOptions{TimelineInterchangeFormat::Fcp7Xml, false});
    ASSERT_TRUE(xmlRep.hasValue());
    for (const char* expectedCat : {"Audio Mixer",
                                    "Input Color",
                                    "Speed Ramp",
                                    "Freeze Frame",
                                    "Color Grade",
                                    "Mask",
                                    "Effect",
                                    "Blend Mode",
                                    "AI Cutout",
                                    "Stabilization",
                                    "Auto Reframe",
                                    "Keyframes",
                                    "Audio Effects",
                                    "Title",
                                    "Sticker",
                                    "Adjustment Layer",
                                    "Transition",
                                    "Captions"}) {
        EXPECT_TRUE(hasReportCategory(*xmlRep, expectedCat))
            << "Missing pre-export report category: " << expectedCat;
    }

    // Post-import report on XML with unsupported filters, generators, speed ramps, and wipes
    const char* foreignXml = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<xmeml version="5">
  <sequence>
    <name>Premiere Heavy Edit</name>
    <rate><timebase>24</timebase><ntsc>FALSE</ntsc></rate>
    <media>
      <video>
        <track>
          <generatoritem id="gen-1"><name>Bars and Tone</name></generatoritem>
          <clipitem id="ci-1">
            <name>Graded Clip</name>
            <start>0</start><end>48</end><in>0</in><out>48</out>
            <compositemode>screen</compositemode>
            <file id="f1"><name>A.mov</name><pathurl>file://localhost/D:/A.mov</pathurl></file>
            <filter><effect><name>Lumetri Color</name><effectid>lumetri</effectid></effect></filter>
            <filter>
              <effect>
                <name>Time Remap</name><effectid>timeremap</effectid>
                <parameter><parameterid>variablespeed</parameterid><value>1</value></parameter>
              </effect>
            </filter>
          </clipitem>
          <transitionitem>
            <start>36</start><end>48</end><alignment>end</alignment>
            <effect><name>Page Peel</name><effectid>PagePeel</effectid></effect>
          </transitionitem>
        </track>
      </video>
    </media>
  </sequence>
</xmeml>)xml";

    const auto impXml = importSequenceFromFcp7Xml(foreignXml);
    ASSERT_TRUE(impXml.hasValue()) << impXml.error().message;
    EXPECT_TRUE(hasReportCategory(impXml->report, "Generator / Title"));
    EXPECT_TRUE(hasReportCategory(impXml->report, "Blend Mode"));
    EXPECT_TRUE(hasReportCategory(impXml->report, "Unsupported Effect"));
    EXPECT_TRUE(hasReportSubstring(impXml->report, "Lumetri Color"));
    EXPECT_TRUE(hasReportCategory(impXml->report, "Speed Ramp"));
    EXPECT_TRUE(hasReportCategory(impXml->report, "Transition"));

    // Post-import report on EDL with unsupported wipe (`W001`) and CDL (`* ASC_SOP`)
    const char* foreignEdl =
        "TITLE: Colorist EDL\n"
        "FCM: NON-DROP FRAME\n\n"
        "001  AX01     V     W001 012 00:00:00:00 00:00:02:00 00:00:00:00 00:00:02:00\n"
        "AUD  3   4\n"
        "* FROM CLIP NAME: ShotA.mov\n"
        "* ASC_SOP (1.0 1.0 1.0)(0.0 0.0 0.0)(1.0 1.0 1.0)\n";
    const auto impEdl = importSequenceFromCmx3600Edl(foreignEdl);
    ASSERT_TRUE(impEdl.hasValue()) << impEdl.error().message;
    EXPECT_TRUE(hasReportCategory(impEdl->report, "EDL Transition"));
    EXPECT_TRUE(hasReportCategory(impEdl->report, "Audio Channels"));
    EXPECT_TRUE(hasReportCategory(impEdl->report, "EDL Metadata"));
}

TEST(TimelineInterchangeTest, RejectsDamagedHugeAndMaliciousFilesCleanly) {
    // 1. XXE external entity & internal DTD subset attacks MUST be rejected
    const char* xxeAttempt = R"xml(<?xml version="1.0"?>
<!DOCTYPE xmeml [
  <!ENTITY xxe SYSTEM "file:///C:/Windows/win.ini">
]>
<xmeml version="5"><sequence><name>&xxe;</name></sequence></xmeml>)xml";
    const auto xxeRes = importSequenceFromFcp7Xml(xxeAttempt);
    EXPECT_FALSE(xxeRes.hasValue());

    // 2. External SYSTEM / PUBLIC DOCTYPE DTD loading MUST be rejected
    const char* extDtdAttempt = R"xml(<?xml version="1.0"?>
<!DOCTYPE xmeml SYSTEM "http://attacker.example/xmeml.dtd">
<xmeml version="5"><sequence><name>Seq</name></sequence></xmeml>)xml";
    EXPECT_FALSE(importSequenceFromFcp7Xml(extDtdAttempt).hasValue());

    // 3. Custom / Billion Laughs entity expansion `&lol;` MUST be rejected
    const char* customEntity =
        "<xmeml version=\"5\"><sequence><name>&lol;</name></sequence></xmeml>";
    EXPECT_FALSE(importSequenceFromFcp7Xml(customEntity).hasValue());

    // 4. Deep XML nesting (> `kMaxXmlNestingDepth`) MUST fail cleanly without stack overflow
    std::string deepXml = "<xmeml version=\"5\">";
    for (int i = 0; i < kMaxXmlNestingDepth + 10; ++i) deepXml += "<a>";
    for (int i = 0; i < kMaxXmlNestingDepth + 10; ++i) deepXml += "</a>";
    deepXml += "</xmeml>";
    const auto deepRes = importSequenceFromFcp7Xml(deepXml);
    ASSERT_FALSE(deepRes.hasValue());
    EXPECT_EQ(deepRes.error().code, ErrorCode::OutOfRange);

    // 5. Truncated / mismatched / NUL-byte / invalid UTF-8 inputs
    EXPECT_FALSE(importSequenceFromFcp7Xml("").hasValue());
    EXPECT_FALSE(importSequenceFromFcp7Xml("<xmeml version=\"5\"><sequence>").hasValue());
    EXPECT_FALSE(importSequenceFromFcp7Xml("<xmeml version=\"5\"><a></b></xmeml>").hasValue());
    const std::string withNull("<?xml version=\"1.0\"?>\0<xmeml/>", 31);
    EXPECT_FALSE(importSequenceFromFcp7Xml(withNull).hasValue());
    const std::string badUtf8 = "<xmeml version=\"5\"><sequence><name>\xFF\xFE</name></sequence></xmeml>";
    EXPECT_FALSE(importSequenceFromFcp7Xml(badUtf8).hasValue());

    // 6. Invalid numeric values (end <= start, negative start, absurd width)
    const char* badNumbersXml = R"xml(<xmeml version="5">
      <sequence>
        <name>Bad</name>
        <media><video><track>
          <clipitem><name>Broken</name><start>100</start><end>50</end><in>0</in><out>50</out></clipitem>
        </track></video></media>
      </sequence>
    </xmeml>)xml";
    EXPECT_FALSE(importSequenceFromFcp7Xml(badNumbersXml).hasValue());

    // 7. Damaged & empty EDL inputs
    EXPECT_FALSE(importSequenceFromCmx3600Edl("").hasValue());
    EXPECT_FALSE(importSequenceFromCmx3600Edl("NOT AN EDL FILE AT ALL").hasValue());
    EXPECT_FALSE(importSequenceFromCmx3600Edl("001 AX V C 00:00:00:00").hasValue());
    EXPECT_FALSE(importSequenceFromCmx3600Edl(
                     "TITLE: Bad\n001 AX V C 00:00:10:00 00:00:20:00 00:00:30:00 00:00:10:00\n")
                     .hasValue());

    // 8. Oversized buffers (`> kMaxEdlFileBytes`) rejected immediately
    const std::string hugeEdl(kMaxEdlFileBytes + 64U, 'A');
    const auto hugeRes = importSequenceFromCmx3600Edl(hugeEdl);
    ASSERT_FALSE(hugeRes.hasValue());
    EXPECT_EQ(hugeRes.error().code, ErrorCode::OutOfRange);
}

} // namespace
} // namespace cutpro::core
