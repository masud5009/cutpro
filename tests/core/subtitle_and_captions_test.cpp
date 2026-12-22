#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/serialization/subtitle_io.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace cutpro::core {
namespace {

TEST(SubtitleAndCaptionsCoreTest, LosslessSrtAndWebVttRoundTripWithBomMultiLineAndBanglaUnicode) {
    const std::string banglaMultiLine =
        reinterpret_cast<const char*>(u8"স্বাগতম CutPro স্টুডিওতে\nদ্বিতীয় লাইন 🎬");

    std::vector<TimedCaptionCue> originalCues = {
        TimedCaptionCue{
            .startTime = RationalTime{1250, Rational{1000, 1}},
            .duration = RationalTime{2500, Rational{1000, 1}},
            .text = banglaMultiLine,
        },
        TimedCaptionCue{
            .startTime = RationalTime{3661045, Rational{1000, 1}}, // 01:01:01,045
            .duration = RationalTime{1955, Rational{1000, 1}},     // -> 01:01:03,000
            .text = "Second cue — exact millisecond timing!",
        },
    };

    // 1. SRT export & BOM + CRLF import round-trip
    const auto srtRes = SubtitleIo::exportSrt(originalCues);
    ASSERT_TRUE(srtRes.hasValue()) << srtRes.error().message;
    EXPECT_NE(srtRes->find("00:00:01,250 --> 00:00:03,750"), std::string::npos);
    EXPECT_NE(srtRes->find("01:01:01,045 --> 01:01:03,000"), std::string::npos);

    std::string srtWithBomAndCrlf = "\xEF\xBB\xBF";
    for (const char c : srtRes.value()) {
        if (c == '\n') {
            srtWithBomAndCrlf += "\r\n";
        } else {
            srtWithBomAndCrlf.push_back(c);
        }
    }

    const auto parsedSrt = SubtitleIo::importSrt(srtWithBomAndCrlf);
    ASSERT_TRUE(parsedSrt.hasValue()) << parsedSrt.error().message;
    ASSERT_EQ(parsedSrt->size(), 2u);
    EXPECT_EQ((*parsedSrt)[0].startTime, originalCues[0].startTime);
    EXPECT_EQ((*parsedSrt)[0].duration, originalCues[0].duration);
    EXPECT_EQ((*parsedSrt)[0].text, banglaMultiLine);
    EXPECT_FALSE((*parsedSrt)[0].words.empty());
    EXPECT_EQ((*parsedSrt)[1].startTime, originalCues[1].startTime);
    EXPECT_EQ((*parsedSrt)[1].duration, originalCues[1].duration);
    EXPECT_EQ((*parsedSrt)[1].text, originalCues[1].text);

    // 2. WebVTT export & BOM + NOTE/cue-settings import round-trip
    const auto vttRes = SubtitleIo::exportVtt(originalCues);
    ASSERT_TRUE(vttRes.hasValue()) << vttRes.error().message;
    EXPECT_TRUE(vttRes->starts_with("WEBVTT\n"));
    EXPECT_NE(vttRes->find("00:00:01.250 --> 00:00:03.750"), std::string::npos);

    const std::string vttWithExtras =
        "\xEF\xBB\xBFWEBVTT - CutPro Export\n\nNOTE Generated comment\n\n"
        "cue-1\n00:01.250 --> 00:03.750 align:center line:88%\n" +
        banglaMultiLine + "\n\n2\n01:01:01.045 --> 01:01:03.000\n" + originalCues[1].text + "\n";

    const auto parsedVtt = SubtitleIo::importVtt(vttWithExtras);
    ASSERT_TRUE(parsedVtt.hasValue()) << parsedVtt.error().message;
    ASSERT_EQ(parsedVtt->size(), 2u);
    EXPECT_EQ((*parsedVtt)[0].startTime, originalCues[0].startTime);
    EXPECT_EQ((*parsedVtt)[0].duration, originalCues[0].duration);
    EXPECT_EQ((*parsedVtt)[0].text, banglaMultiLine);
    EXPECT_EQ((*parsedVtt)[1].startTime, originalCues[1].startTime);
    EXPECT_EQ((*parsedVtt)[1].duration, originalCues[1].duration);

    // 3. Atomic UTF-8 non-ASCII `.srt` & `.vtt` file save/load round-trip
    static std::atomic<std::uint64_t> sTag{1};
    const auto tempDir =
        std::filesystem::temp_directory_path() /
        ("cutpro_sub_io_" + std::to_string(sTag.fetch_add(1)) + "_" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto srtPath = tempDir / std::filesystem::path(u8"সাবটাইটেল_test.srt");
    const auto vttPath = tempDir / std::filesystem::path(u8"সাবটাইটেল_test.vtt");

    ASSERT_TRUE(SubtitleIo::saveSubtitleFile(originalCues, srtPath).hasValue());
    ASSERT_TRUE(SubtitleIo::saveSubtitleFile(originalCues, vttPath).hasValue());

    const auto diskSrt = SubtitleIo::loadSubtitleFile(srtPath);
    const auto diskVtt = SubtitleIo::loadSubtitleFile(vttPath);
    ASSERT_TRUE(diskSrt.hasValue());
    ASSERT_TRUE(diskVtt.hasValue());
    EXPECT_EQ(diskSrt->size(), 2u);
    EXPECT_EQ(diskVtt->size(), 2u);
    EXPECT_EQ((*diskSrt)[0].text, banglaMultiLine);
    EXPECT_EQ((*diskVtt)[0].text, banglaMultiLine);

    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
}

TEST(SubtitleAndCaptionsCoreTest, RejectsMalformedSrtAndWebVttInputsCleanly) {
    // Missing WEBVTT header
    EXPECT_FALSE(SubtitleIo::importVtt("1\n00:00:01.000 --> 00:00:02.000\nHello\n").hasValue());
    // Comma separator inside WebVTT
    EXPECT_FALSE(
        SubtitleIo::importVtt("WEBVTT\n\n00:00:01,000 --> 00:00:02,000\nHello\n").hasValue());
    // Reversed timestamps (`end <= start`)
    EXPECT_EQ(SubtitleIo::importSrt("1\n00:00:05,000 --> 00:00:02,000\nBackwards\n").error().code,
              ErrorCode::InvalidArgument);
    // Out-of-range seconds (`>= 60`)
    EXPECT_EQ(SubtitleIo::importSrt("1\n00:00:65,000 --> 00:01:10,000\nBadSec\n").error().code,
              ErrorCode::ParseError);
    // Missing `-->` arrow
    EXPECT_EQ(SubtitleIo::importSrt("1\n00:00:01,000 - 00:00:02,000\nNoArrow\n").error().code,
              ErrorCode::ParseError);
    // Cue with timing but no text line
    EXPECT_EQ(SubtitleIo::importSrt("1\n00:00:01,000 --> 00:00:02,000\n\n").error().code,
              ErrorCode::ParseError);
}

TEST(SubtitleAndCaptionsCoreTest, GenerateUpdateAndStyleCaptionCommandsUndoRedoAndJsonRoundTrip) {
    Project proj;
    Sequence seq;
    seq.id = SequenceId{"seq_main"};
    seq.frameRate = kRate30;
    Track v1;
    v1.id = TrackId{"v1"};
    v1.type = TrackType::Video;
    Track a1;
    a1.id = TrackId{"a1"};
    a1.type = TrackType::Audio;
    seq.tracks = {v1, a1};
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const Project initialProj = proj;

    TimedCaptionCue cue1;
    cue1.startTime = RationalTime{0, Rational{1000, 1}};
    cue1.duration = RationalTime{1500, Rational{1000, 1}};
    cue1.text = "Hello CutPro";
    cue1.words = {
        TimedWord{"Hello", RationalTime{0, Rational{1000, 1}}, RationalTime{700, Rational{1000, 1}}, 0.99f},
        TimedWord{"CutPro", RationalTime{700, Rational{1000, 1}}, RationalTime{800, Rational{1000, 1}}, 0.98f},
    };

    TimedCaptionCue cue2;
    cue2.startTime = RationalTime{1600, Rational{1000, 1}};
    cue2.duration = RationalTime{1400, Rational{1000, 1}};
    cue2.text = reinterpret_cast<const char*>(u8"বাংলা ক্যাপশন");

    CommandStack stack{32};
    ASSERT_TRUE(stack
                    .execute(std::make_unique<GenerateCaptionsCommand>(
                                 seq.id,
                                 std::vector<TimedCaptionCue>{cue1, cue2},
                                 CaptionStyle::defaultAutoCaptionStyle()),
                             proj)
                    .hasValue());

    // Caption track `cc1` placed above `v1` and before `a1`!
    const Sequence& afterGenSeq = proj.sequences.at(seq.id);
    ASSERT_EQ(afterGenSeq.tracks.size(), 3u);
    EXPECT_EQ(afterGenSeq.tracks[1].type, TrackType::Caption);
    ASSERT_EQ(afterGenSeq.tracks[1].clips.size(), 2u);
    EXPECT_EQ(afterGenSeq.tracks[1].captionCues.size(), 2u);

    const ClipId firstCid = afterGenSeq.tracks[1].clips[0].id;

    // Inline cue text edit updates `captionData->words` cleanly
    ASSERT_TRUE(stack
                    .execute(std::make_unique<UpdateCaptionCueCommand>(
                                 seq.id, firstCid, "Edited Three Words"),
                             proj)
                    .hasValue());
    {
        const auto& ts =
            std::get<TextClipSource>(proj.sequences.at(seq.id).tracks[1].clips[0].source);
        EXPECT_EQ(ts.text, "Edited Three Words");
        ASSERT_TRUE(ts.captionData.has_value());
        EXPECT_EQ(ts.captionData->words.size(), 3u);
    }

    // Schema v1 JSON serialization round-trip preserves `wordHighlightEnabled` & `TimedWord`s
    const auto jsonStr = serializeProjectToJson(proj);
    ASSERT_TRUE(jsonStr.hasValue()) << jsonStr.error().message;
    const auto roundTripped = deserializeProjectFromJson(jsonStr.value());
    ASSERT_TRUE(roundTripped.hasValue()) << roundTripped.error().message;
    EXPECT_EQ(roundTripped.value(), proj);

    // Undo both commands -> restores exact `initialProj`!
    ASSERT_TRUE(stack.undo(proj).hasValue());
    ASSERT_TRUE(stack.undo(proj).hasValue());
    EXPECT_EQ(proj, initialProj);

    // Redo both commands -> reproduces exact edited state!
    ASSERT_TRUE(stack.redo(proj).hasValue());
    ASSERT_TRUE(stack.redo(proj).hasValue());
    EXPECT_EQ(proj, roundTripped.value());
}

} // namespace
} // namespace cutpro::core
