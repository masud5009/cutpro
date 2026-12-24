#include <cutpro/core/commands/command_stack.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/serialization/project_serializer.h>
#include <cutpro/core/timeline/audio_ops.h>
#include <cutpro/core/timeline/link_group.h>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace cutpro::core {
namespace {

RationalTime frames(std::int64_t n) {
    return RationalTime{n, kRate30};
}

Clip mediaClip(const char* id, const char* asset, std::int64_t start, std::int64_t duration) {
    Clip c;
    c.id = ClipId{id};
    c.name = id;
    c.source = MediaClipSource{AssetId{asset}};
    c.timelineStart = frames(start);
    c.duration = frames(duration);
    c.sourceIn = frames(0);
    return c;
}

// V1: linked `v1` (0-90) and embedded-sound `v2` (90-180). A1: `a1`, linked to `v1`.
class AudioOpsTest : public ::testing::Test {
protected:
    void SetUp() override {
        MediaAsset video;
        video.id = AssetId{"video"};
        video.name = "Interview.mp4";
        video.filePath = "interview.mp4";
        video.duration = frames(300);
        video.video = VideoStreamInfo{};
        video.audio = AudioStreamInfo{};
        MediaAsset song;
        song.id = AssetId{"song"};
        song.name = "Song.wav";
        song.filePath = "song.wav";
        song.kind = MediaKind::Audio;
        song.duration = frames(60);
        song.audio = AudioStreamInfo{};
        project.assets.emplace(video.id, video);
        project.assets.emplace(song.id, song);

        Sequence seq;
        seq.id = seqId;
        Track v1;
        v1.id = TrackId{"v1"};
        v1.name = "V1";
        v1.clips = {mediaClip("v1", "video", 0, 90), mediaClip("v2", "video", 90, 90)};
        v1.clips[0].linkGroupId = LinkGroupId{"g"};
        Track a1;
        a1.id = TrackId{"a1"};
        a1.name = "A1";
        a1.type = TrackType::Audio;
        a1.clips = {mediaClip("a1", "video", 0, 90)};
        a1.clips[0].linkGroupId = LinkGroupId{"g"};
        seq.tracks = {v1, a1};
        project.sequences.emplace(seqId, seq);
        project.activeSequenceId = seqId;
    }

    Sequence& seq() { return project.sequences.at(seqId); }
    const Clip& clip(const ClipId& id) {
        const auto loc = findClipInSequence(seq(), id);
        EXPECT_TRUE(loc.has_value()) << id.value();
        return seq().tracks[loc->trackIndex].clips[loc->clipIndex];
    }
    const Track& trackOf(const ClipId& id) {
        return seq().tracks[findClipInSequence(seq(), id)->trackIndex];
    }
    void setBeats(const char* asset, std::vector<double> seconds) {
        BeatGrid grid;
        grid.bpm = 120.0;
        for (const double s : seconds) {
            grid.beatSamples.push_back(static_cast<std::int64_t>(s * 48000.0));
        }
        project.assets.at(AssetId{asset}).beats = grid;
    }

    SequenceId seqId{"seq"};
    Project project;
};

TEST_F(AudioOpsTest, ClipVoiceDuckingBeatsAndLicenseRoundTripAndStayOutOfUntouchedProjects) {
    const auto plain = serializeProjectToJson(project);
    ASSERT_TRUE(plain.hasValue());
    for (const char* key : {"\"stem\"", "\"enhance\"", "\"voiceChanger\"", "\"loudness\"",
                            "\"tone\"", "\"ducking\"", "\"beats\"", "\"licenseNote\""}) {
        EXPECT_EQ(plain->find(key), std::string::npos) << key;
    }

    AudioClipSettings& a = seq().tracks[1].clips[0].audioSettings;
    a.stem = {StemMode::Vocals, 0.7f};
    a.enhance = {true, 0.4f};
    a.voiceChanger = {VoiceCharacter::Robot, -3.0f, 0.5f};
    a.loudness = {true, -16.0f, -23.5f, 7.5f};
    a.tone = {3.0f, -2.0f, 1.5f};
    seq().tracks[1].channelStrip.ducking =
        DuckingSettings{true, 15.0f, -40.0f, 60.0f, 700.0f, TrackId{"v1"}};
    setBeats("song", {0.5, 1.0});
    project.assets.at(AssetId{"song"}).licenseNote = "Made by CutPro";

    const auto text = serializeProjectToJson(project);
    ASSERT_TRUE(text.hasValue());
    const auto back = deserializeProjectFromJson(*text);
    ASSERT_TRUE(back.hasValue()) << back.error().message;
    EXPECT_EQ(*back, project);

    const auto withReplaced = [&](const std::string& from, const std::string& to) {
        std::string bad = *text;
        const auto at = bad.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        return deserializeProjectFromJson(bad.replace(at, from.size(), to));
    };
    EXPECT_FALSE(withReplaced("\"robot\"", "\"gremlin\"").hasValue());
    EXPECT_FALSE(withReplaced("\"vocals\"", "7").hasValue());
    const auto clamped = withReplaced("-3.0", "-90.0");
    ASSERT_TRUE(clamped.hasValue());
    EXPECT_FLOAT_EQ(clamped->sequences.at(seqId)
                        .tracks[1]
                        .clips[0]
                        .audioSettings.voiceChanger.pitchSemitones,
                    -12.0f);
}

TEST_F(AudioOpsTest, DetachAudioWorksForLinkedAndEmbeddedSoundAndNeverPlaysItTwice) {
    const Project original = project;
    CommandStack stack{10};
    ClipId made;
    const auto detach = [&](const char* id) {
        return stack.execute(
            std::make_unique<EditTracksCommand>(seqId, "Detach", [&, id](Project& p) -> Result<void> {
                const auto r = detachAudio(p, seqId, ClipId{id});
                if (!r) return Err(r.error().code, r.error().message);
                made = r.value();
                return Result<void>::ok();
            }),
            project);
    };

    ASSERT_TRUE(detach("a1").hasValue()); // The audio half finds its picture too
    EXPECT_EQ(made, ClipId{"a1"});
    EXPECT_FALSE(clip(ClipId{"a1"}).linkGroupId.has_value());
    EXPECT_FALSE(clip(ClipId{"v1"}).linkGroupId.has_value());
    EXPECT_TRUE(clip(ClipId{"v1"}).audioSettings.muted);
    EXPECT_FALSE(clip(ClipId{"a1"}).audioSettings.muted);

    ASSERT_TRUE(detach("v2").hasValue());
    EXPECT_EQ(trackOf(made).name, kExtractedAudioTrackName);
    EXPECT_EQ(clip(made).timelineRange(), clip(ClipId{"v2"}).timelineRange());
    EXPECT_TRUE(clip(ClipId{"v2"}).audioSettings.muted);

    ASSERT_TRUE(stack.undo(project).hasValue());
    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, original);
    ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_TRUE(clip(ClipId{"v1"}).audioSettings.muted);

    seq().tracks[0].locked = true;
    const Project locked = project;
    EXPECT_FALSE(detach("v2").hasValue());
    EXPECT_EQ(project, locked);
}

TEST_F(AudioOpsTest, BackgroundMusicRepeatsToTheEndOfThePictureAndTurnsDuckingOn) {
    const auto ids = addBackgroundMusic(project, seqId, AssetId{"song"}, {});
    ASSERT_TRUE(ids.hasValue()) << ids.error().message;
    ASSERT_EQ(ids->size(), 3U); // 180 frames of picture, 60 of music
    const Track& music = trackOf(ids->front());
    EXPECT_EQ(music.name, kMusicTrackName);
    EXPECT_TRUE(music.channelStrip.ducking.enabled);
    EXPECT_EQ(music.clips.back().timelineRange().end(), frames(180));
    EXPECT_GT(music.clips.front().audioSettings.fadeInDuration.value(), 0);
    EXPECT_EQ(music.clips.front().audioSettings.fadeOutDuration.value(), 0);
    EXPECT_EQ(music.clips.back().audioSettings.fadeOutDuration, frames(60));

    // A second song must not overwrite the first one
    const auto more = addBackgroundMusic(project, seqId, AssetId{"song"}, {});
    ASSERT_TRUE(more.hasValue());
    EXPECT_NE(trackOf(more->front()).id, trackOf(ids->front()).id);
}

TEST_F(AudioOpsTest, VocalSplitKeepsBothHalvesInPlace) {
    const auto twin = splitVocalsAndMusic(project, seqId, ClipId{"a1"});
    ASSERT_TRUE(twin.hasValue()) << twin.error().message;
    EXPECT_EQ(clip(ClipId{"a1"}).audioSettings.stem.mode, StemMode::Vocals);
    EXPECT_EQ(clip(*twin).audioSettings.stem.mode, StemMode::Background);
    EXPECT_EQ(clip(*twin).timelineRange(), clip(ClipId{"a1"}).timelineRange());
    EXPECT_FALSE(splitVocalsAndMusic(project, seqId, ClipId{"v2"}).hasValue());
}

TEST_F(AudioOpsTest, MergedAudioReplacesItsClipsAndSilencesTheLinkedPicture) {
    seq().tracks[1].clips.push_back(mediaClip("a2", "song", 100, 40));
    Clip merged = mediaClip("merged", "song", 0, 140);
    EXPECT_FALSE(replaceWithMergedAudio(project, seqId, {ClipId{"a1"}}, merged).hasValue());
    EXPECT_FALSE(
        replaceWithMergedAudio(project, seqId, {ClipId{"a1"}, ClipId{"v2"}}, merged).hasValue());
    ASSERT_TRUE(
        replaceWithMergedAudio(project, seqId, {ClipId{"a1"}, ClipId{"a2"}}, merged).hasValue());
    ASSERT_EQ(seq().tracks[1].clips.size(), 1U);
    EXPECT_EQ(seq().tracks[1].clips[0].id, ClipId{"merged"});
    EXPECT_TRUE(clip(ClipId{"v1"}).audioSettings.muted);
    EXPECT_FALSE(clip(ClipId{"v1"}).linkGroupId.has_value());
}

TEST_F(AudioOpsTest, BeatTimesFollowTrimSpeedAndReverse) {
    setBeats("song", {0.0, 0.5, 1.0, 1.5});
    Clip c = mediaClip("m", "song", 30, 30); // Starts at 1 s, plays 1 s
    c.sourceIn = frames(15);                 // from 0.5 s in
    const MediaAsset& song = project.assets.at(AssetId{"song"});
    EXPECT_EQ(clipBeatTimes(c, song), (std::vector<RationalTime>{frames(30), frames(45)}));

    c.timeRemap.rate = 0.5; // Plays 0.5 s to 1.0 s of the song
    EXPECT_EQ(clipBeatTimes(c, song), (std::vector<RationalTime>{frames(30)}));
    c.timeRemap.rate = 1.0;
    c.timeRemap.reverse = true; // 1.5 s back to 0.5 s
    EXPECT_EQ(clipBeatTimes(c, song), (std::vector<RationalTime>{frames(45)}));
}

TEST_F(AudioOpsTest, ClipsAreCutAndFittedToBeats) {
    const std::vector<RationalTime> beats{frames(0),  frames(20), frames(40), frames(60),
                                          frames(80), frames(100), frames(120)};
    EXPECT_EQ(everyNthBeat(beats, 3), (std::vector<RationalTime>{frames(0), frames(60), frames(120)}));

    Project cut = project;
    const auto cuts = splitClipAtTimes(cut, seqId, ClipId{"v1"}, everyNthBeat(beats, 2));
    ASSERT_TRUE(cuts.hasValue()) << cuts.error().message;
    EXPECT_EQ(*cuts, 2U); // 40 and 80; 0 is the clip's own start
    EXPECT_EQ(cut.sequences.at(seqId).tracks[0].clips.size(), 4U);
    EXPECT_EQ(cut.sequences.at(seqId).tracks[1].clips.size(), 3U); // Linked sound is cut too

    // `short` runs out of media before the next cut; the clip after it gets back on the beat
    seq().tracks[0].clips.push_back(mediaClip("short", "video", 180, 10));
    seq().tracks[0].clips.back().sourceIn = frames(290);
    seq().tracks[0].clips.push_back(mediaClip("v4", "video", 190, 100));
    const auto fitted = fitClipsToTimes(project, seqId,
                                        {ClipId{"v4"}, ClipId{"short"}, ClipId{"v2"}, ClipId{"v1"}},
                                        beats);
    ASSERT_TRUE(fitted.hasValue()) << fitted.error().message;
    EXPECT_EQ(*fitted, 3U);
    EXPECT_EQ(clip(ClipId{"v1"}).timelineRange(), (TimeRange{frames(0), frames(20)}));
    EXPECT_EQ(clip(ClipId{"a1"}).timelineRange(), (TimeRange{frames(0), frames(20)}));
    EXPECT_EQ(clip(ClipId{"v2"}).timelineRange(), (TimeRange{frames(20), frames(20)}));
    EXPECT_EQ(clip(ClipId{"short"}).timelineRange(), (TimeRange{frames(40), frames(10)}));
    EXPECT_EQ(clip(ClipId{"v4"}).timelineRange(), (TimeRange{frames(50), frames(10)}));
}

TEST_F(AudioOpsTest, PlacedClipsTakeOverAnUnusedTrackMadeForThem) {
    Track spare;
    spare.id = TrackId{"a2"};
    spare.name = "Music / SFX";
    spare.type = TrackType::Audio;
    seq().tracks.push_back(spare);

    const auto first = placeAudioClip(project, seqId, mediaClip("m1", "song", 0, 30), kMusicTrackName);
    ASSERT_TRUE(first.hasValue()) << first.error().message;
    EXPECT_EQ(*first, TrackId{"a2"});
    EXPECT_EQ(trackOf(ClipId{"m1"}).name, kMusicTrackName);
    EXPECT_EQ(*placeAudioClip(project, seqId, mediaClip("m2", "song", 30, 30), kMusicTrackName),
              TrackId{"a2"});
    // No room left at that time, and the other tracks are not for music
    EXPECT_NE(*placeAudioClip(project, seqId, mediaClip("m3", "song", 10, 30), kMusicTrackName),
              TrackId{"a2"});
    EXPECT_EQ(seq().tracks.size(), 4U);
}

TEST_F(AudioOpsTest, TapsGiveAnEvenBeatOverTheWholeSong) {
    // 120 BPM from 0.25 s, tapped a little unevenly from 2.25 s on, with one tap missed
    const auto grid = beatGridFromTaps({2.26, 2.74, 3.25, 3.76, 4.75, 5.24}, 8.0);
    ASSERT_TRUE(grid.hasValue()) << grid.error().message;
    EXPECT_NEAR(grid->bpm, 120.0, 1.0);
    ASSERT_GE(grid->beatSamples.size(), 15U);
    EXPECT_NEAR(static_cast<double>(grid->beatSamples.front()) / BeatGrid::kSampleRate, 0.25, 0.03);
    EXPECT_NEAR(static_cast<double>(grid->beatSamples.back()) / BeatGrid::kSampleRate, 7.75, 0.06);

    EXPECT_FALSE(beatGridFromTaps({1.0, 1.5, 2.0}, 8.0).hasValue());
    EXPECT_FALSE(beatGridFromTaps({1.0, 1.0, 1.0, 1.0}, 8.0).hasValue());
    EXPECT_FALSE(beatGridFromTaps({0.0, 5.0, 10.0, 15.0}, 20.0).hasValue()); // 12 BPM

    const BeatGrid steady = makeSteadyBeatGrid(60.0, 0.5, 3.0);
    EXPECT_EQ(steady.beatSamples, (std::vector<std::int64_t>{24000, 72000, 120000}));
}

TEST_F(AudioOpsTest, IsolatedClipsKeepOnlyTheirOwnSound) {
    seq().masterBus.gainDb.setStaticValue(-6.0f);
    seq().tracks[1].muted = true;
    seq().tracks[1].channelStrip.gainDb.setStaticValue(-9.0f);
    seq().tracks[1].clips.push_back(mediaClip("a2", "video", 100, 20));
    seq().tracks[1].clips.back().audioSettings.gainDb.setStaticValue(-3.0f);
    seq().tracks[1].clips.back().audioSettings.voiceChanger.character = VoiceCharacter::Robot;

    const auto soundOf = [this](const Project& p) {
        std::vector<Clip> clips;
        for (const Track& t : p.sequences.at(seqId).tracks) {
            EXPECT_FALSE(t.muted);
            EXPECT_EQ(t.channelStrip, AudioChannelStrip{});
            clips.insert(clips.end(), t.clips.begin(), t.clips.end());
        }
        EXPECT_EQ(p.sequences.at(seqId).masterBus, AudioChannelStrip{});
        return clips;
    };
    const auto mixdown = isolateAudioClips(project, seqId, {ClipId{"a2"}}, IsolatedClipUse::Mixdown);
    ASSERT_TRUE(mixdown.hasValue()) << mixdown.error().message;
    const std::vector<Clip> mixed = soundOf(*mixdown);
    ASSERT_EQ(mixed.size(), 1U);
    EXPECT_EQ(mixed[0], clip(ClipId{"a2"}));

    const auto measure = isolateAudioClips(project, seqId, {ClipId{"a2"}}, IsolatedClipUse::Measure);
    ASSERT_TRUE(measure.hasValue()) << measure.error().message;
    const std::vector<Clip> measured = soundOf(*measure);
    ASSERT_EQ(measured.size(), 1U);
    EXPECT_EQ(measured[0].timelineStart, frames(0));
    EXPECT_EQ(measured[0].audioSettings.gainDb.staticValue(), 0.0f);
    EXPECT_EQ(measured[0].audioSettings.voiceChanger.character, VoiceCharacter::Robot);

    EXPECT_FALSE(isolateAudioClips(project, seqId, {ClipId{"nope"}}, IsolatedClipUse::Measure).hasValue());
}

TEST_F(AudioOpsTest, CreditNoteIsUndoableAndSaved) {
    const Project original = project;
    CommandStack stack{10};
    ASSERT_TRUE(stack.execute(std::make_unique<SetAssetLicenseNoteCommand>(
                                  AssetId{"song"}, "Song by Example, CC BY 4.0"),
                              project)
                    .hasValue());
    EXPECT_EQ(project.assets.at(AssetId{"song"}).licenseNote, "Song by Example, CC BY 4.0");
    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, original);
    EXPECT_FALSE(stack.execute(std::make_unique<SetAssetLicenseNoteCommand>(AssetId{"nope"}, "x"), project)
                     .hasValue());
}

TEST_F(AudioOpsTest, BeatEditsAreUndoable) {
    const Project original = project;
    CommandStack stack{10};
    ASSERT_TRUE(stack.execute(std::make_unique<SetAssetBeatsCommand>(
                                  AssetId{"song"}, BeatGrid{120.0, {0, 24000}}, "Find Beats"),
                              project)
                    .hasValue());
    EXPECT_TRUE(project.assets.at(AssetId{"song"}).beats.has_value());
    ASSERT_TRUE(stack.undo(project).hasValue());
    EXPECT_EQ(project, original);
    ASSERT_TRUE(stack.redo(project).hasValue());
    EXPECT_EQ(project.assets.at(AssetId{"song"}).beats->beatSamples.size(), 2U);
}

} // namespace
} // namespace cutpro::core
