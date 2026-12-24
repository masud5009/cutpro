#include <cutpro/core/commands/caption_commands.h>
#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/caption_ops.h>
#include <cutpro/core/timeline/timeline_ops.h>
#include <cutpro/core/timeline/transcript_ops.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::core {
namespace {

const Rational kMs{1000, 1};

RationalTime ms(std::int64_t v) {
    return RationalTime{v, kMs};
}

RationalTime frames(std::int64_t v) {
    return RationalTime{v, kRate30};
}

// A cue whose words each last `wordMs`, one after the other.
TimedCaptionCue cueAt(std::int64_t startMs, const std::string& text, std::int64_t wordMs = 500) {
    TimedCaptionCue cue;
    cue.startTime = ms(startMs);
    cue.text = text;
    std::int64_t at = 0;
    for (const auto word : splitWords(text)) {
        cue.words.push_back(TimedWord{std::string(word), ms(at), ms(wordMs), 1.0f});
        at += wordMs;
    }
    cue.duration = ms(at);
    return cue;
}

class CaptionSuiteTest : public ::testing::Test {
protected:
    void SetUp() override {
        MediaAsset asset;
        asset.id = AssetId{"talk"};
        asset.name = "talk";
        asset.duration = frames(3000);
        asset.video = VideoStreamInfo{};
        asset.audio = AudioStreamInfo{};
        project.assets.emplace(asset.id, asset);

        Sequence seq;
        seq.id = id;
        seq.frameRate = kRate30;
        seq.tracks = {track("v1", "Video 1", TrackType::Video), track("a1", "Audio 1", TrackType::Audio)};
        project.activeSequenceId = id;
        project.sequences.emplace(id, seq);
    }

    static Track track(const char* trackId, const char* name, TrackType type) {
        Track t;
        t.id = TrackId{trackId};
        t.name = name;
        t.type = type;
        return t;
    }

    static Clip media(const char* clipId, std::int64_t start, std::int64_t length) {
        Clip c;
        c.id = ClipId{clipId};
        c.name = clipId;
        c.source = MediaClipSource{AssetId{"talk"}};
        c.timelineStart = frames(start);
        c.duration = frames(length);
        c.sourceIn = frames(start);
        return c;
    }

    void caption(std::vector<TimedCaptionCue> cues) {
        GenerateCaptionsCommand command(id, std::move(cues));
        const auto done = command.execute(project);
        ASSERT_TRUE(done.hasValue()) << done.error().message;
    }

    Sequence& seq() { return project.sequences.at(id); }

    Track& captions() {
        return *std::find_if(seq().tracks.begin(), seq().tracks.end(), [](const Track& t) {
            return t.type == TrackType::Caption;
        });
    }

    const CaptionSegment& segment(std::size_t i) {
        return *std::get<TextClipSource>(captions().clips.at(i).source).captionData;
    }

    std::string text(std::size_t i) { return std::get<TextClipSource>(captions().clips.at(i).source).text; }

    double start(std::size_t i) { return captions().clips.at(i).timelineStart.toSecondsDouble(); }
    double end(std::size_t i) { return captions().clips.at(i).timelineRange().end().toSecondsDouble(); }

    const SequenceId id{"seq"};
    Project project;
};

TEST_F(CaptionSuiteTest, ManualCaptionsFillGapsWithoutOverlapping) {
    const CaptionStyle style = CaptionStyle::defaultAutoCaptionStyle();
    const Vec2 pos{0.0f, 0.34f};
    const auto first = addCaptionCue(project, id, frames(30), frames(60), "Hello there", style, pos);
    ASSERT_TRUE(first.hasValue()) << first.error().message;
    EXPECT_EQ(seq().tracks[1].type, TrackType::Caption); // Above the picture, before the sound
    EXPECT_EQ(segment(0).words.size(), 2U);

    // The playhead is still inside the first caption: the next one follows it
    ASSERT_TRUE(addCaptionCue(project, id, frames(40), frames(60), "Second", style, pos).hasValue());
    EXPECT_EQ(captions().clips[1].timelineStart, frames(90));

    // Shortened by the caption after it
    ASSERT_TRUE(addCaptionCue(project, id, frames(10), frames(60), "Before", style, pos).hasValue());
    EXPECT_EQ(captions().clips[0].timelineStart, frames(10));
    EXPECT_EQ(captions().clips[0].duration, frames(20));
    EXPECT_EQ(captions().captionCues.size(), 3U);

    EXPECT_FALSE(addCaptionCue(project, id, frames(0), frames(60), "  \n ", style, pos).hasValue());
    captions().locked = true;
    EXPECT_FALSE(addCaptionCue(project, id, frames(500), frames(60), "No", style, pos).hasValue());
}

TEST_F(CaptionSuiteTest, SplitAndMergeKeepWordsAndTranslations) {
    caption({cueAt(1000, "one two\nthree four")});
    const ClipId cue = captions().clips[0].id;
    ASSERT_TRUE(setCaptionTranslation(project, id, cue, "uno dos tres cuatro").hasValue());
    const Project before = project;

    EXPECT_FALSE(splitCaptionCue(project, id, cue, 0).hasValue());
    EXPECT_FALSE(splitCaptionCue(project, id, cue, 4).hasValue());
    ASSERT_TRUE(splitCaptionCue(project, id, cue, 2).hasValue());
    ASSERT_EQ(captions().clips.size(), 2U);
    EXPECT_EQ(text(0), "one two");
    EXPECT_EQ(text(1), "three four");
    EXPECT_EQ(segment(0).translation, "uno dos");
    EXPECT_EQ(segment(1).translation, "tres cuatro");
    EXPECT_NEAR(start(1), 2.0, 1e-9);
    EXPECT_NEAR(segment(1).words[0].startOffset.toSecondsDouble(), 0.0, 1e-3);
    EXPECT_NEAR(segment(1).words[1].startOffset.toSecondsDouble(), 0.5, 1e-3);

    ASSERT_TRUE(mergeCaptionCueWithNext(project, id, cue).hasValue());
    ASSERT_EQ(captions().clips.size(), 1U);
    EXPECT_EQ(text(0), "one two three four");
    EXPECT_EQ(segment(0).translation, "uno dos tres cuatro");
    EXPECT_NEAR(segment(0).words[3].startOffset.toSecondsDouble(), 1.5, 1e-3);
    EXPECT_EQ(captions().clips[0].duration, before.sequences.at(id).tracks[1].clips[0].duration);
    EXPECT_FALSE(mergeCaptionCueWithNext(project, id, cue).hasValue());
}

TEST_F(CaptionSuiteTest, RazorSharesOutTheWordsOfACaption) {
    caption({cueAt(0, "one two three four")});
    const ClipId cue = captions().clips[0].id;
    ASSERT_TRUE(splitClip(project, id, cue, frames(31)).hasValue());
    EXPECT_EQ(text(0), "one two");
    EXPECT_EQ(text(1), "three four");
    EXPECT_EQ(segment(1).words.size(), 2U);
}

TEST_F(CaptionSuiteTest, RegroupsIntoSingleWordsAndBack) {
    TimedCaptionCue marked = cueAt(0, "We build great tools.");
    marked.words[2].emphasized = true;
    caption({marked, cueAt(2100, "You use them every day")});

    auto count = regroupCaptions(project, id, CaptionGrouping{.maxWords = 1});
    ASSERT_TRUE(count.hasValue()) << count.error().message;
    ASSERT_EQ(count.value(), 9U);
    EXPECT_EQ(text(2), "great");
    EXPECT_TRUE(segment(2).words[0].emphasized);
    EXPECT_NEAR(start(2), 1.0, 1e-9);
    for (std::size_t i = 1; i < 9; ++i) {
        EXPECT_LE(end(i - 1), start(i) + 1e-9);
    }

    count = regroupCaptions(project, id, CaptionGrouping{.maxWords = 3});
    ASSERT_TRUE(count.hasValue());
    EXPECT_EQ(text(0), "We build great");
    EXPECT_EQ(text(1), "tools."); // The sentence ends here
    EXPECT_EQ(text(2), "You use them");
    EXPECT_EQ(count.value(), 4U);

    ASSERT_TRUE(setCaptionTranslation(project, id, captions().clips[0].id, "Nosotros").hasValue());
    EXPECT_FALSE(regroupCaptions(project, id, CaptionGrouping{}).hasValue());
}

TEST_F(CaptionSuiteTest, NewCuesReplaceOnlyTheCaptionsInTheirRange) {
    caption({cueAt(0, "a b"), cueAt(2000, "c d"), cueAt(6000, "e f")});
    const auto cues = groupWords(absoluteWords({cueAt(2500, "one two three. four five", 700)}), CaptionGrouping{.maxWords = 4});
    ASSERT_EQ(cues.size(), 2U);
    EXPECT_EQ(cues[0].text, "one two three.");
    EXPECT_EQ(cues[1].startTime, ms(4600));
    EXPECT_EQ(cues[1].words[1].startOffset, ms(700));
    const TimeRange range{frames(60), frames(120)};
    ASSERT_TRUE(placeCaptionCues(project, id, range, cues, CaptionStyle::defaultAutoCaptionStyle(), Vec2{}).hasValue());
    ASSERT_EQ(captions().clips.size(), 4U);
    EXPECT_EQ(text(0), "a b");
    EXPECT_EQ(text(1), "one two three.");
    EXPECT_EQ(text(3), "e f");
    EXPECT_LE(end(2), start(3) + 1e-9);
}

TEST_F(CaptionSuiteTest, CueAndWordTimingStayInsideTheirNeighbours) {
    caption({cueAt(0, "a b"), cueAt(2000, "c d"), cueAt(4000, "e f")});
    const ClipId middle = captions().clips[1].id;

    // Longer at the front: the words stay where they are spoken
    ASSERT_TRUE(setCaptionCueTiming(project, id, middle, frames(45), frames(60)).hasValue());
    EXPECT_NEAR(start(1), 1.5, 1e-9);
    EXPECT_NEAR(segment(1).words[0].startOffset.toSecondsDouble(), 0.5, 1e-3);

    // Cannot run into the cues around it
    ASSERT_TRUE(setCaptionCueTiming(project, id, middle, frames(0), frames(600)).hasValue());
    EXPECT_NEAR(start(1), 1.0, 1e-9);
    EXPECT_NEAR(end(1), 4.0, 1e-9);

    // Moved as a whole, the words come along
    ASSERT_TRUE(setCaptionCueTiming(project, id, captions().clips[2].id, frames(150), frames(30)).hasValue());
    EXPECT_NEAR(segment(2).words[1].startOffset.toSecondsDouble(), 0.5, 1e-3);

    ASSERT_TRUE(setCaptionWordTiming(project, id, {captions().clips[2].id, 1}, ms(200), ms(5000)).hasValue());
    EXPECT_EQ(segment(2).words[1].startOffset, ms(200));
    EXPECT_EQ(segment(2).words[1].duration, ms(800)); // To the end of the cue
    EXPECT_EQ(segment(2).words[0].duration, ms(200)); // The word before makes room
    EXPECT_FALSE(setCaptionWordTiming(project, id, {captions().clips[2].id, 2}, ms(0), ms(10)).hasValue());
}

TEST_F(CaptionSuiteTest, RetimingShiftsAndStretches) {
    caption({cueAt(1000, "a b"), cueAt(3000, "c d")});
    ASSERT_TRUE(retimeCaptions(project, id, 1.0, 0.5, frames(0)).hasValue());
    EXPECT_NEAR(start(0), 1.5, 1e-9);
    EXPECT_NEAR(start(1), 3.5, 1e-9);

    ASSERT_TRUE(retimeCaptions(project, id, 2.0, -1.0, frames(0)).hasValue());
    EXPECT_NEAR(start(0), 2.0, 1e-9);
    EXPECT_NEAR(end(0), 4.0, 1e-9);
    EXPECT_NEAR(segment(0).words[1].startOffset.toSecondsDouble(), 1.0, 1e-3);

    // Only from the second caption on
    ASSERT_TRUE(retimeCaptions(project, id, 1.0, 1.0, frames(120)).hasValue());
    EXPECT_NEAR(start(0), 2.0, 1e-9);
    EXPECT_NEAR(start(1), 7.0, 1e-9);

    EXPECT_FALSE(retimeCaptions(project, id, 1.0, -30.0, frames(0)).hasValue());
    EXPECT_FALSE(retimeCaptions(project, id, 0.0, 0.0, frames(0)).hasValue());
    EXPECT_FALSE(retimeCaptions(project, id, 1.0, 1.0, frames(9000)).hasValue());
}

TEST_F(CaptionSuiteTest, SyncsWordingToRecognizedSpeech) {
    // Hand-written captions, all at the wrong time
    caption({cueAt(0, "Welcome to the show, friends!"), cueAt(2600, "Today we repair bicycles")});
    // What the recognizer heard: different case, one mishearing, one missing word
    const std::vector<TimedCaptionCue> heard{cueAt(10000, "welcome to show friends"),
                                             cueAt(14000, "today we repair bicycle")};
    ASSERT_TRUE(syncCaptionsToSpeech(project, id, heard).hasValue());
    EXPECT_EQ(text(0), "Welcome to the show, friends!");
    EXPECT_NEAR(start(0), 10.0, 0.04);
    EXPECT_NEAR(start(1), 14.0, 0.04);
    EXPECT_NEAR(end(1), 16.25, 0.04);
    EXPECT_NEAR(segment(1).words[3].startOffset.toSecondsDouble(), 1.5, 0.04);
    // "the" was not heard; it sits between its neighbours
    const auto& words = segment(0).words;
    ASSERT_EQ(words.size(), 5U);
    for (std::size_t i = 1; i < words.size(); ++i) {
        EXPECT_GT(words[i].startOffset, words[i - 1].startOffset) << i;
    }
    EXPECT_FALSE(syncCaptionsToSpeech(project, id, {cueAt(0, "nothing alike whatsoever here")}).hasValue());
}

TEST_F(CaptionSuiteTest, LyricSheetBecomesOneCuePerLine) {
    const std::vector<TimedCaptionCue> heard{cueAt(5000, "shine on little star shine on all night")};
    const auto cues = cuesFromScript("[Chorus]\nShine on, little star\r\n\nShine on all night\n", heard);
    ASSERT_TRUE(cues.hasValue()) << cues.error().message;
    ASSERT_EQ(cues->size(), 2U);
    EXPECT_EQ(cues.value()[0].text, "Shine on, little star");
    EXPECT_NEAR(cues.value()[0].startTime.toSecondsDouble(), 5.0, 1e-3);
    EXPECT_NEAR(cues.value()[1].startTime.toSecondsDouble(), 7.0, 1e-3);
    EXPECT_EQ(cues.value()[1].words.size(), 4U);
    EXPECT_FALSE(cuesFromScript(" \n[Verse]\n", heard).hasValue());
}

TEST_F(CaptionSuiteTest, KeywordsAreMarkedSuggestedAndSurviveEditing) {
    caption({cueAt(0, "The new Camera has a camera button"), cueAt(4000, "I paid 300 dollars in Paris"),
             cueAt(8000, "this is really just something like that")});
    const auto marked = highlightKeywords(project, id, {"camera", "300 dollars"});
    ASSERT_TRUE(marked.hasValue());
    EXPECT_EQ(marked.value(), 4U);
    EXPECT_TRUE(segment(0).words[2].emphasized);
    EXPECT_TRUE(segment(1).words[3].emphasized);
    EXPECT_FALSE(segment(1).words[0].emphasized);

    const std::vector<std::string> suggested = suggestKeywords(seq(), 4);
    EXPECT_NE(std::find(suggested.begin(), suggested.end(), "Camera"), suggested.end());
    EXPECT_NE(std::find(suggested.begin(), suggested.end(), "Paris"), suggested.end());
    EXPECT_EQ(std::find(suggested.begin(), suggested.end(), "something"), suggested.end());

    // Same number of words: timings stay. Otherwise the keyword is found again
    UpdateCaptionCueCommand same(id, captions().clips[1].id, "I paid 400 dollars in Paris");
    ASSERT_TRUE(same.execute(project).hasValue());
    EXPECT_EQ(segment(1).words[2].startOffset, ms(1000));
    EXPECT_TRUE(segment(1).words[3].emphasized);
    UpdateCaptionCueCommand longer(id, captions().clips[0].id, "The camera has two buttons on top");
    ASSERT_TRUE(longer.execute(project).hasValue());
    EXPECT_TRUE(segment(0).words[1].emphasized);
    EXPECT_FALSE(segment(0).words[0].emphasized);

    ASSERT_TRUE(setWordsEmphasized(project, id, {{captions().clips[0].id, 1}}, false).hasValue());
    EXPECT_FALSE(segment(0).words[1].emphasized);
}

TEST_F(CaptionSuiteTest, TranslationsMatchByTimeAndComposeBothLanguages) {
    caption({cueAt(0, "Good morning everyone"), cueAt(2000, "Let us begin")});
    TimedCaptionCue a = cueAt(200, "Buenos dias");
    TimedCaptionCue b = cueAt(1000, "a todos", 200);
    TimedCaptionCue c = cueAt(2100, "Empecemos");
    const auto attached = attachTranslations(project, id, {a, b, c});
    ASSERT_TRUE(attached.hasValue());
    EXPECT_EQ(attached.value(), 2U);
    EXPECT_EQ(segment(0).translation, "Buenos dias a todos");

    const auto& source = std::get<TextClipSource>(captions().clips[0].source);
    ASSERT_TRUE(showsTranslation(source));
    ComposedCaption both = composeCaption(source);
    EXPECT_EQ(both.text, "Good morning everyone\nBuenos dias a todos");
    EXPECT_EQ(both.translationParagraph, 1U);
    EXPECT_EQ(both.spokenWords, 3U);
    EXPECT_EQ(both.words.size(), 7U);

    ASSERT_TRUE(setCaptionLanguages(project, id, CaptionLanguages::Translation).hasValue());
    both = composeCaption(std::get<TextClipSource>(captions().clips[0].source));
    EXPECT_EQ(both.text, "Buenos dias a todos");
    EXPECT_EQ(both.translationParagraph, ComposedCaption::kNone);
    EXPECT_EQ(both.spokenWords, 4U);
    ASSERT_TRUE(setCaptionLanguages(project, id, CaptionLanguages::Original).hasValue());
    EXPECT_FALSE(showsTranslation(std::get<TextClipSource>(captions().clips[0].source)));

    EXPECT_FALSE(attachTranslations(project, id, {cueAt(90000, "tarde")}).hasValue());
    ASSERT_TRUE(clearTranslations(project, id).hasValue());
    EXPECT_TRUE(segment(0).translation.empty());
}

TEST_F(CaptionSuiteTest, NewFieldsRoundTripAndOldProjectsStayTheSame) {
    caption({cueAt(0, "plain words")});
    const auto plain = serializeProjectToJson(project);
    ASSERT_TRUE(plain.hasValue());
    for (const char* field : {"emphasized", "\"translation\"", "translationLine", "\"keyword\""}) {
        EXPECT_EQ(plain->find(field), std::string::npos) << field;
    }

    Clip& clip = captions().clips[0];
    auto& source = std::get<TextClipSource>(clip.source);
    source.captionData->words[1].emphasized = true;
    source.captionData->translation = "palabras";
    source.captionData->languages = CaptionLanguages::Translation;
    source.style.keyword = TextKeywordStyle{false, ColorRGBA{0.0f, 1.0f, 0.0f, 1.0f}, 1.25f};
    source.style.translationLine.sizeScale = 0.5f;
    source.captionData->style = source.style;
    refreshCaptionTrack(captions());
    const auto json = serializeProjectToJson(project);
    ASSERT_TRUE(json.hasValue());
    const auto loaded = deserializeProjectFromJson(json.value());
    ASSERT_TRUE(loaded.hasValue()) << loaded.error().message;
    EXPECT_EQ(loaded.value(), project);

    const auto broken = [&](std::string from, const std::string& to) {
        std::string text = json.value();
        const auto at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
        return deserializeProjectFromJson(text).hasValue();
    };
    const bool pretty = json->find("\"emphasized\": true") != std::string::npos;
    EXPECT_FALSE(broken(pretty ? "\"emphasized\": true" : "\"emphasized\":true", "\"emphasized\":1"));
    EXPECT_FALSE(broken(pretty ? "\"show\": \"translation\"" : "\"show\":\"translation\"", "\"show\":\"klingon\""));
}

TEST_F(CaptionSuiteTest, SubtitleFilesWithMarkupEncodingsAndWordTimes) {
    const auto srt = SubtitleIo::importSrt(
        "1\n00:00:00,000 --> 00:00:02,000\n{\\an8}<i>Hello</i> <font color=\"red\">you</font> 2 < 3\n");
    ASSERT_TRUE(srt.hasValue());
    EXPECT_EQ(srt.value()[0].text, "Hello you 2 < 3");

    const auto vtt = SubtitleIo::importVtt(
        "WEBVTT\n\n00:01.000 --> 00:03.000\n<v Ann>Tom <00:01.500>&amp; <00:02.500><c.y>Jerry</c>\n");
    ASSERT_TRUE(vtt.hasValue()) << vtt.error().message;
    const TimedCaptionCue& cue = vtt.value()[0];
    EXPECT_EQ(cue.text, "Tom & Jerry");
    ASSERT_EQ(cue.words.size(), 3U);
    EXPECT_EQ(cue.words[1].text, "&");
    EXPECT_EQ(cue.words[1].startOffset, ms(500));
    EXPECT_EQ(cue.words[2].startOffset, ms(1500));

    TimedCaptionCue out = cue;
    out.translation = "Tom y Jerry";
    const auto timed = SubtitleIo::exportVtt({out}, {.wordTimestamps = true});
    ASSERT_TRUE(timed.hasValue());
    EXPECT_NE(timed->find("Tom <00:00:01.500>&amp; <00:00:02.500>Jerry\nTom y Jerry"), std::string::npos) << timed.value();
    EXPECT_NE(SubtitleIo::exportSrt({out}, {.text = SubtitleText::Translation})->find("\nTom y Jerry\n"), std::string::npos);
    EXPECT_EQ(SubtitleIo::exportText({out}, {.text = SubtitleText::Original}).value(), "Tom & Jerry\n");
    const auto again = SubtitleIo::importVtt(SubtitleIo::exportVtt({cue}, {.wordTimestamps = true}).value());
    ASSERT_TRUE(again.hasValue());
    EXPECT_EQ(again.value()[0].words, cue.words);

    EXPECT_EQ(SubtitleIo::decodeToUtf8("caf\xE9 \x93ok\x94"), "caf\xC3\xA9 \xE2\x80\x9Cok\xE2\x80\x9D");
    EXPECT_EQ(SubtitleIo::decodeToUtf8(std::string("\xFF\xFE" "A\0\xE9\0\x3C\xD8\xAC\xDF", 10)), "A\xC3\xA9\xF0\x9F\x8E\xAC");
    EXPECT_EQ(SubtitleIo::decodeToUtf8("d\xC3\xA9j\xC3\xA0"), "d\xC3\xA9j\xC3\xA0");
}

TEST_F(CaptionSuiteTest, DeletingWordsCutsTheVideoAndClosesTheGap) {
    Clip video = media("v", 0, 300);
    Clip sound = media("a", 0, 300);
    video.linkGroupId = sound.linkGroupId = LinkGroupId{"link"};
    seq().tracks[0].clips = {video, media("v2", 300, 100)};
    seq().tracks[1].clips = {sound};
    Track music = track("a2", "Music", TrackType::Audio);
    music.clips = {media("m", 0, 400)};
    seq().tracks.push_back(music);
    Track fixed = track("v9", "Pinned", TrackType::Video);
    fixed.syncLock = false;
    fixed.clips = {media("p", 350, 20)};
    seq().tracks.push_back(fixed);
    caption({cueAt(0, "So um hello"), cueAt(2000, "um uh"), cueAt(4000, "and goodbye")});

    const std::vector<TranscriptWord> words = transcriptWords(seq());
    ASSERT_EQ(words.size(), 7U);
    std::vector<CaptionWordRef> fillers;
    for (const TranscriptWord& w : words) {
        if (w.filler) fillers.push_back(w.ref);
    }
    ASSERT_EQ(fillers.size(), 3U);
    const std::vector<TimeRange> cuts = timeOfWords(words, fillers);
    ASSERT_EQ(cuts.size(), 2U); // "um uh" is one piece

    CommandStack stack{8};
    const Project before = project;
    RationalTime removed{0, kRate30};
    ASSERT_TRUE(stack.execute(std::make_unique<EditTracksCommand>(id, "Remove words", [&](Project& p) -> Result<void> {
                         const auto done = removeTimeRanges(p, id, cuts);
                         if (!done) return Err(done.error().code, done.error().message);
                         removed = done.value();
                         return Result<void>::ok();
                     }), project).hasValue());
    EXPECT_EQ(removed, frames(45));

    const Track& v = seq().tracks[0];
    ASSERT_EQ(v.clips.size(), 4U); // Two cuts in "v", and "v2"
    EXPECT_EQ(v.clips[0].duration, frames(15));
    EXPECT_EQ(v.clips[1].timelineStart, frames(15));
    EXPECT_EQ(v.clips[1].sourceIn, frames(30)); // The "um" is skipped
    EXPECT_EQ(v.clips[2].timelineStart, frames(45));
    EXPECT_EQ(v.clips[2].sourceIn, frames(90));
    EXPECT_EQ(v.clips[3].timelineStart, frames(255));
    const auto a = std::find_if(seq().tracks.begin(), seq().tracks.end(), [](const Track& t) { return t.name == "Audio 1"; });
    ASSERT_EQ(a->clips.size(), 3U);
    for (std::size_t i = 0; i < 3; ++i) { // Sound and picture stay in sync, in separate link groups
        EXPECT_EQ(a->clips[i].timelineRange(), v.clips[i].timelineRange());
        EXPECT_EQ(a->clips[i].sourceIn, v.clips[i].sourceIn);
        EXPECT_EQ(a->clips[i].linkGroupId, v.clips[i].linkGroupId);
    }
    EXPECT_NE(v.clips[0].linkGroupId, v.clips[1].linkGroupId);
    const auto m = std::find_if(seq().tracks.begin(), seq().tracks.end(), [](const Track& t) { return t.name == "Music"; });
    ASSERT_EQ(m->clips.size(), 1U); // Music plays on
    EXPECT_EQ(m->clips[0].duration, frames(355));
    const auto p = std::find_if(seq().tracks.begin(), seq().tracks.end(), [](const Track& t) { return t.name == "Pinned"; });
    EXPECT_EQ(p->clips[0].timelineStart, frames(350));

    ASSERT_EQ(captions().clips.size(), 2U); // The cue of only fillers is gone
    EXPECT_EQ(text(0), "So hello");
    EXPECT_NEAR(end(0), 1.0, 1e-9);
    EXPECT_NEAR(segment(0).words[1].startOffset.toSecondsDouble(), 0.5, 1e-3);
    EXPECT_NEAR(start(1), 2.5, 1e-9);
    EXPECT_EQ(captions().captionCues.size(), 2U);

    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, before);

    // A linked clip on a locked track stops the whole edit
    seq().tracks[1].locked = seq().tracks[2].locked = true;
    const Project locked = project;
    EXPECT_FALSE(removeTimeRanges(project, id, cuts).hasValue());
    EXPECT_EQ(project, locked);
}

TEST_F(CaptionSuiteTest, FindsPausesAndFillers) {
    caption({cueAt(0, "one two"), cueAt(3000, "three"), cueAt(3900, "four")});
    const auto pauses = pausesBetweenWords(transcriptWords(seq()), 1.0, 0.4);
    ASSERT_EQ(pauses.size(), 1U);
    EXPECT_EQ(pauses[0].start(), ms(1200));
    EXPECT_EQ(pauses[0].end(), ms(2800));
    EXPECT_TRUE(isFillerWord("Ummm,"));
    EXPECT_TRUE(isFillerWord("uh..."));
    EXPECT_FALSE(isFillerWord("umbrella"));
    EXPECT_FALSE(isFillerWord("-"));
    EXPECT_FALSE(removeTimeRanges(project, id, {}).hasValue());
}

TEST(CaptionTextTest, NormalizesWordsAcrossScripts) {
    EXPECT_EQ(normalizedWord("\"Hello,\""), "hello");
    EXPECT_EQ(normalizedWord("\xC3\x89t\xC3\xA9!"), "\xC3\xA9t\xC3\xA9");              // Été!
    EXPECT_EQ(normalizedWord("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"),
              "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");                      // Привет
    EXPECT_EQ(normalizedWord("\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x82\xE0\xA6\xB2\xE0\xA6\xBE\xE0\xA5\xA4"),
              "\xE0\xA6\xAC\xE0\xA6\xBE\xE0\xA6\x82\xE0\xA6\xB2\xE0\xA6\xBE");          // Bangla without the danda
    EXPECT_EQ(normalizedWord("\xE2\x80\x94"), "");
    EXPECT_EQ(normalizedWord("\xE2\x99\xAA"), "");
}

} // namespace
} // namespace cutpro::core
