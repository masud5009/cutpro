#include <cutpro/audio/analysis/audio_file_tools.h>
#include <cutpro/audio/analysis/beat_detector.h>
#include <cutpro/audio/analysis/loudness.h>
#include <cutpro/audio/dsp/clip_voice_chain.h>
#include <cutpro/audio/dsp/pitch_shifter.h>
#include <cutpro/audio/dsp/voice_separator.h>
#include <cutpro/audio/engine/voice_recorder.h>
#include <cutpro/audio/library/sound_library.h>
#include <cutpro/audio/mixer/audio_clip_decoder.h>
#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/model/project.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::audio {
namespace {

constexpr std::uint32_t kRate = 48000;
constexpr double kTau = 2.0 * std::numbers::pi;

template <typename F>
std::vector<float> makeStereo(double seconds, F&& sample) {
    std::vector<float> out(static_cast<std::size_t>(seconds * kRate) * 2U);
    for (std::size_t i = 0; i < out.size() / 2U; ++i) {
        const auto [l, r] = sample(static_cast<double>(i) / kRate);
        out[i * 2U] = static_cast<float>(l);
        out[i * 2U + 1U] = static_cast<float>(r);
    }
    return out;
}

// Level of one frequency in one channel of `[from, to)` seconds
double toneLevel(const std::vector<float>& x, double hz, double from, double to, std::size_t channel) {
    double re = 0.0;
    double im = 0.0;
    const auto a = static_cast<std::size_t>(from * kRate);
    const auto b = std::min(static_cast<std::size_t>(to * kRate), x.size() / 2U);
    for (std::size_t i = a; i < b; ++i) {
        const double w = 0.5 - 0.5 * std::cos(kTau * static_cast<double>(i - a) / static_cast<double>(b - a));
        const double p = kTau * hz * static_cast<double>(i) / kRate;
        re += w * x[i * 2U + channel] * std::cos(p);
        im += w * x[i * 2U + channel] * std::sin(p);
    }
    return 4.0 * std::hypot(re, im) / static_cast<double>(b - a);
}

double rms(const std::vector<float>& x, double from, double to) {
    double sum = 0.0;
    const auto a = static_cast<std::size_t>(from * kRate) * 2U;
    const auto b = std::min(static_cast<std::size_t>(to * kRate) * 2U, x.size());
    for (std::size_t i = a; i < b; ++i) {
        sum += static_cast<double>(x[i]) * x[i];
    }
    return std::sqrt(sum / static_cast<double>(b - a));
}

double db(double ratio) {
    return 20.0 * std::log10(ratio);
}

class AudioSuiteTest : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() /
               ("cutpro_audio_suite_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir_);
        sequence_.id = core::SequenceId{"seq"};
        sequence_.sampleRate = kRate;
    }
    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }

    core::AssetId addAsset(const std::string& name, const std::vector<float>& samples) {
        core::MediaAsset asset;
        asset.id = core::AssetId{name};
        asset.name = name;
        asset.filePath = dir_ / (name + ".wav");
        asset.kind = core::MediaKind::Audio;
        asset.duration =
            core::RationalTime{static_cast<std::int64_t>(samples.size() / 2U), core::Rational{kRate, 1}};
        asset.audio = core::AudioStreamInfo{kRate, 2, "pcm_s24le"};
        auto writer = WavFileWriter::create(asset.filePath, kRate, WavFileWriter::Depth::Pcm24);
        EXPECT_TRUE(writer);
        EXPECT_TRUE(writer->writeFrames(samples.data(), samples.size() / 2U));
        EXPECT_TRUE(writer->finish());
        const core::AssetId id = asset.id;
        project_.assets.emplace(id, std::move(asset));
        return id;
    }

    core::Track& addTrack(const std::string& id, const core::AssetId& asset) {
        core::Track track;
        track.id = core::TrackId{id};
        track.type = core::TrackType::Audio;
        core::Clip clip;
        clip.id = core::ClipId{"clip_" + id};
        clip.source = core::MediaClipSource{asset};
        clip.timelineStart = core::RationalTime{0, core::Rational{kRate, 1}};
        clip.duration = project_.assets.at(asset).duration;
        track.clips.push_back(clip);
        sequence_.tracks.push_back(std::move(track));
        return sequence_.tracks.back();
    }

    std::shared_ptr<const core::SequenceSnapshot> snapshot() {
        project_.sequences[sequence_.id] = sequence_;
        const auto snap = core::SequenceSnapshot::create(project_, sequence_.id, ++version_);
        EXPECT_TRUE(snap);
        return snap.value();
    }

    // Renders in blocks of an uneven size, as playback and export do
    std::vector<float> render(double from, double to, std::size_t block = 1000) {
        const auto snap = snapshot();
        MultiTrackMixer mixer;
        const auto start = static_cast<std::int64_t>(from * kRate);
        const auto frames = static_cast<std::size_t>((to - from) * kRate);
        std::vector<float> out(frames * 2U);
        for (std::size_t done = 0; done < frames; done += block) {
            mixer.mixRange(*snap, start + static_cast<std::int64_t>(done), std::min(block, frames - done),
                           kRate, out.data() + done * 2U);
        }
        return out;
    }

    std::filesystem::path dir_;
    core::Project project_;
    core::Sequence sequence_;
    std::uint64_t version_ = 0;
};

TEST_F(AudioSuiteTest, LoudnessMatchesTheStandardAndNormalizingKeepsHeadroom) {
    const double amp = std::pow(10.0, -23.0 / 20.0);
    const auto sine = makeStereo(5.0, [&](double t) {
        const double s = amp * std::sin(kTau * 1000.0 * t);
        return std::pair{s, s};
    });
    IntegratedLoudness meter(kRate);
    meter.addFrames(sine.data(), 777);
    meter.addFrames(sine.data() + 777 * 2, sine.size() / 2U - 777U);
    const LoudnessReport report = meter.report();
    EXPECT_NEAR(report.integratedLufs, -23.0f, 0.1f);
    EXPECT_NEAR(report.peakDb, -23.0f, 0.05f);
    EXPECT_NEAR(normalizationGainDb(report, -14.0f), 9.0f, 0.1f);
    EXPECT_NEAR(normalizationGainDb({-20.0f, -4.0f}, -9.0f), 3.0f, 1e-4f); // Held back by the peak
    EXPECT_EQ(normalizationGainDb({}, -14.0f), 0.0f);                      // Silence

    // Long pauses do not count: a gated measurement stays where it was
    IntegratedLoudness gated(kRate);
    gated.addFrames(sine.data(), sine.size() / 2U);
    const std::vector<float> silence(static_cast<std::size_t>(kRate) * 2U * 10U);
    gated.addFrames(silence.data(), silence.size() / 2U);
    EXPECT_NEAR(gated.report().integratedLufs, -23.0f, 0.4f);

    // The gain is applied to the clip in the mix
    const core::AssetId id = addAsset("sine", sine);
    core::Track& track = addTrack("a", id);
    const double plain = rms(render(0.5, 1.5), 0.0, 1.0);
    track.clips[0].audioSettings.loudness.gainDb = 9.0f;
    EXPECT_NEAR(rms(render(0.5, 1.5), 0.0, 1.0), plain, 1e-6); // Not while switched off
    track.clips[0].audioSettings.loudness.enabled = true;
    EXPECT_NEAR(db(rms(render(0.5, 1.5), 0.0, 1.0) / plain), 9.0, 0.02);

    track.clips[0].audioSettings.loudness.enabled = false;
    const auto inMix = measureSequenceLoudness(*snapshot(), kRate, 3 * kRate);
    ASSERT_TRUE(inMix);
    EXPECT_NEAR(inMix->integratedLufs, -23.0f + MultiTrackMixer::kCentrePanDb, 0.1f);
}

TEST_F(AudioSuiteTest, BeatsAreFoundAtTheRightTempoAndTime) {
    for (const double bpm : {74.0, 97.0, 128.0, 150.0}) {
        const double beat = 60.0 / bpm;
        constexpr double kFirst = 0.43;
        const auto clicks = makeStereo(16.0, [&](double t) {
            const double since = t < kFirst ? -1.0 : std::fmod(t - kFirst, beat);
            const double s = since < 0.0 ? 0.0 : 0.7 * std::sin(kTau * 900.0 * since) * std::exp(-since / 0.02);
            return std::pair{s, s};
        });
        BeatDetector detector;
        detector.addFrames(clicks.data(), clicks.size() / 2U);
        const auto grid = detector.finish();
        ASSERT_TRUE(grid.has_value()) << bpm;
        EXPECT_NEAR(grid->bpm, bpm, bpm * 0.01);
        EXPECT_NEAR(static_cast<double>(grid->beatSamples.size()), (16.0 - kFirst) / beat, 1.6) << bpm;
        double worst = 0.0;
        for (const std::int64_t at : grid->beatSamples) {
            const double beats = (static_cast<double>(at) / kRate - kFirst) / beat;
            worst = std::max(worst, std::abs(beats - std::round(beats)) * beat);
        }
        EXPECT_LT(worst, 0.015) << bpm;
        std::cout << "[beats] " << bpm << " BPM found as " << grid->bpm << ", worst offset "
                  << worst * 1000.0 << " ms\n";
    }

    // No beat in silence, in a steady tone or in a clip that is too short
    for (const double level : {0.0, 0.5}) {
        const auto steady = makeStereo(8.0, [&](double t) {
            const double s = level * std::sin(kTau * 300.0 * t);
            return std::pair{s, s};
        });
        BeatDetector detector;
        detector.addFrames(steady.data(), steady.size() / 2U);
        EXPECT_FALSE(detector.finish().has_value()) << level;
        BeatDetector brief;
        brief.addFrames(steady.data(), kRate);
        EXPECT_FALSE(brief.finish().has_value());
    }
}

TEST_F(AudioSuiteTest, SoundLibraryIsCompleteCleanAndOnTheBeat) {
    std::set<std::string_view> ids;
    int music = 0;
    int effects = 0;
    for (const SoundLibraryItem& item : soundLibrary()) {
        EXPECT_TRUE(ids.insert(item.id).second) << item.id;
        EXPECT_FALSE(item.name.empty() || item.category.empty() || item.description.empty()) << item.id;
        ++(item.kind == SoundKind::Music ? music : effects);
    }
    EXPECT_GE(music, 20);
    EXPECT_GE(effects, 40);
    EXPECT_TRUE(renderSoundLibraryItem("nope").empty());
    std::stop_source cancelled;
    cancelled.request_stop();
    EXPECT_TRUE(renderSoundLibraryItem("music_deep_focus", cancelled.get_token()).empty());

    const auto check = [](const SoundLibraryItem& item) {
        const std::vector<float> x = renderSoundLibraryItem(item.id);
        ASSERT_EQ(x.size() / 2U, static_cast<std::size_t>(std::llround(item.durationSeconds * kRate))) << item.id;
        float peak = 0.0f;
        bool finite = true;
        double mean = 0.0;
        for (const float s : x) {
            finite = finite && std::isfinite(s);
            peak = std::max(peak, std::abs(s));
            mean += s;
        }
        EXPECT_TRUE(finite) << item.id;
        EXPECT_GT(peak, 0.5f) << item.id;
        EXPECT_LE(peak, 0.9f) << item.id;
        EXPECT_LT(std::abs(mean / static_cast<double>(x.size())), 0.02) << item.id;
        if (item.kind != SoundKind::Music) {
            return;
        }
        // Repeats without a click: the step over the seam is no bigger than steps inside
        float biggest = 0.0f;
        for (std::size_t i = 2; i < x.size(); ++i) {
            biggest = std::max(biggest, std::abs(x[i] - x[i - 2U]));
        }
        EXPECT_LE(std::abs(x[0] - x[x.size() - 2U]), biggest) << item.id;
        BeatDetector detector;
        detector.addFrames(x.data(), x.size() / 2U);
        const auto grid = detector.finish();
        std::cout << "[library] " << item.id << " " << item.bpm << " BPM, detected "
                  << (grid ? grid->bpm : 0.0) << "\n";
    };
    std::vector<std::jthread> threads;
    const auto items = soundLibrary();
    for (std::size_t t = 0; t < 4U; ++t) {
        threads.emplace_back([&, t] {
            for (std::size_t i = t; i < items.size(); i += 4U) {
                check(items[i]);
            }
        });
    }
    threads.clear();
    EXPECT_EQ(renderSoundLibraryItem("sfx_glitch"), renderSoundLibraryItem("sfx_glitch"));
}

TEST_F(AudioSuiteTest, VocalsAndBackgroundSplitAndAddUpToTheOriginal) {
    // A centred, syllable-like voice between two instruments panned hard to the sides
    const auto voice = [](double t) {
        const double syllable = std::max(0.0, std::sin(kTau * 2.0 * t));
        return 0.25 * syllable * (std::sin(kTau * 500.0 * t) + 0.6 * std::sin(kTau * 1000.0 * t));
    };
    const auto song = makeStereo(4.0, [&](double t) {
        return std::pair{voice(t) + 0.2 * std::sin(kTau * 330.0 * t), voice(t) + 0.2 * std::sin(kTau * 740.0 * t)};
    });
    const auto split = [&](core::StemMode mode, float strength) {
        VoiceSeparator separator;
        std::vector<float> x = song;
        separator.processBlock(x.data(), x.size() / 2U, {mode, strength}, kRate);
        return x;
    };
    const auto vocals = split(core::StemMode::Vocals, 1.0f);
    const auto music = split(core::StemMode::Background, 1.0f);
    const std::size_t lag = VoiceSeparator::kLatencyFrames;
    double worst = 0.0;
    for (std::size_t i = 4U * lag; i + 4U * lag < song.size() / 2U; ++i) {
        worst = std::max(worst, std::abs(static_cast<double>(vocals[(i + lag) * 2U]) +
                                         music[(i + lag) * 2U] - song[i * 2U]));
    }
    EXPECT_LT(worst, 1e-3);

    EXPECT_GT(toneLevel(vocals, 500.0, 1.0, 3.0, 0), 0.6 * toneLevel(song, 500.0, 1.0, 3.0, 0));
    EXPECT_LT(db(toneLevel(vocals, 330.0, 1.0, 3.0, 0) / toneLevel(song, 330.0, 1.0, 3.0, 0)), -15.0);
    EXPECT_LT(db(toneLevel(music, 500.0, 1.0, 3.0, 0) / toneLevel(song, 500.0, 1.0, 3.0, 0)), -12.0);
    EXPECT_GT(db(toneLevel(music, 740.0, 1.0, 3.0, 1) / toneLevel(song, 740.0, 1.0, 3.0, 1)), -1.5);

    // Mono: a steady hum under changing speech is pushed down
    const auto noisy = makeStereo(6.0, [&](double t) {
        const double s = voice(t) + 0.05 * std::sin(kTau * 1700.0 * t);
        return std::pair{s, s};
    });
    VoiceSeparator separator;
    std::vector<float> isolated = noisy;
    separator.processBlock(isolated.data(), isolated.size() / 2U, {core::StemMode::Vocals, 1.0f}, kRate);
    EXPECT_LT(db(toneLevel(isolated, 1700.0, 3.0, 6.0, 0) / toneLevel(noisy, 1700.0, 3.0, 6.0, 0)), -8.0);
    EXPECT_GT(db(toneLevel(isolated, 500.0, 3.0, 6.0, 0) / toneLevel(noisy, 500.0, 3.0, 6.0, 0)), -4.0);
}

TEST_F(AudioSuiteTest, PitchMovesByTheRequestedIntervalAndKeepsLevelAndLength) {
    const auto tone = makeStereo(3.0, [](double t) {
        const double s = 0.4 * std::sin(kTau * 440.0 * t);
        return std::pair{s, s};
    });
    for (const float semitones : {-12.0f, -5.0f, 4.0f, 12.0f}) {
        PitchShifter shifter;
        shifter.configure(semitones, kRate);
        std::vector<float> x = tone;
        for (std::size_t at = 0; at < x.size() / 2U; at += 512U) {
            shifter.processBlock(x.data() + at * 2U, std::min<std::size_t>(512U, x.size() / 2U - at));
        }
        const double expected = 440.0 * std::exp2(semitones / 12.0);
        EXPECT_GT(toneLevel(x, expected, 1.0, 2.0, 0), 0.25) << semitones;
        EXPECT_LT(toneLevel(x, 440.0, 1.0, 2.0, 0), 0.05) << semitones;
        EXPECT_NEAR(db(rms(x, 1.0, 2.5) / rms(tone, 1.0, 2.5)), 0.0, 1.5) << semitones;
    }
}

TEST_F(AudioSuiteTest, VoiceProcessingStaysInSyncAndSurvivesSeeks) {
    // Bursts at known times; every processor must leave them where they are
    const auto bursts = makeStereo(4.0, [](double t) {
        const double in = std::fmod(t, 1.0) - 0.5;
        const double s = in > 0.0 && in < 0.1 ? 0.5 * std::sin(kTau * 700.0 * t) * std::sin(std::numbers::pi * in / 0.1) : 0.0;
        return std::pair{s, s};
    });
    core::Track& track = addTrack("voice", addAsset("bursts", bursts));
    core::AudioClipSettings& s = track.clips[0].audioSettings;
    const auto centre = [](const std::vector<float>& x, double from, double to) {
        double sum = 0.0;
        double weighted = 0.0;
        for (auto i = static_cast<std::size_t>(from * kRate); i < static_cast<std::size_t>(to * kRate); ++i) {
            const double p = static_cast<double>(x[i * 2U]) * x[i * 2U];
            sum += p;
            weighted += p * static_cast<double>(i) / kRate;
        }
        EXPECT_GT(sum, 1.0);
        return weighted / sum;
    };
    const auto expectInSync = [&](const char* what, double tolerance) {
        const auto x = render(0.0, 4.0);
        EXPECT_NEAR(centre(x, 2.2, 3.0), 2.55, tolerance) << what;
        // Starting in the middle gives the same picture as playing up to there
        const auto y = render(2.25, 3.0, 777);
        EXPECT_NEAR(centre(y, 0.0, 0.7) + 2.25, 2.55, tolerance) << what;
        EXPECT_NEAR(db(rms(y, 0.0, 0.7) / rms(x, 2.25, 2.95)), 0.0, 2.0) << what;
    };
    expectInSync("plain", 0.0005);
    s.denoise = {core::NoiseReductionMode::Spectral, 0.7f, {}};
    expectInSync("noise reduction", 0.004);
    s.denoise = {};
    s.stem = {core::StemMode::Vocals, 1.0f};
    expectInSync("isolate voice", 0.004);
    s.enhance = {true, 1.0f};
    // Evening out the level makes the start of a burst louder than its end
    expectInSync("isolate and enhance", 0.015);
    s.stem = {};
    s.voiceChanger.pitchSemitones = 5.0f;
    expectInSync("pitch", 0.02);
    s.voiceChanger.pitchSemitones = 0.0f;
    s.enhance = {};
    s.tone.bassDb = 6.0f;
    expectInSync("tone", 0.002);
}

TEST_F(AudioSuiteTest, EveryVoiceCharacterChangesTheSoundAndStaysClean) {
    const auto speech = makeStereo(2.0, [](double t) {
        double s = 0.0;
        for (int h = 1; h < 12; ++h) {
            s += std::sin(kTau * 140.0 * h * t) / h;
        }
        s *= 0.22 * (0.55 + 0.45 * std::sin(kTau * 3.0 * t));
        return std::pair{s, s};
    });
    EXPECT_EQ(voiceCharacters().size(), 13U);
    for (const VoiceCharacterInfo& info : voiceCharacters()) {
        core::AudioClipSettings settings;
        settings.voiceChanger.character = info.character;
        EXPECT_EQ(ClipVoiceChain::isNeeded(settings), info.character != core::VoiceCharacter::None);
        if (info.character == core::VoiceCharacter::None) {
            continue;
        }
        ClipVoiceChain chain;
        chain.configure(settings, kRate);
        std::vector<float> x = speech;
        for (std::size_t at = 0; at < x.size() / 2U; at += 960U) {
            chain.processBlock(x.data() + at * 2U, std::min<std::size_t>(960U, x.size() / 2U - at));
        }
        float peak = 0.0f;
        double change = 0.0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            ASSERT_TRUE(std::isfinite(x[i])) << info.name;
            peak = std::max(peak, std::abs(x[i]));
            change += std::abs(x[i] - speech[i]);
        }
        const double level = db(rms(x, 0.5, 2.0) / rms(speech, 0.5, 2.0));
        std::cout << "[voice] " << info.name << ": level " << level << " dB, peak " << peak << "\n";
        EXPECT_LT(peak, 1.5f) << info.name;
        EXPECT_GT(change / static_cast<double>(x.size()), 0.01) << info.name;
        EXPECT_NEAR(level, 0.0, 9.0) << info.name;
    }
}

TEST_F(AudioSuiteTest, MusicDucksUnderTheVoiceAndComesBack) {
    const auto music = makeStereo(6.0, [](double t) {
        const double s = 0.3 * std::sin(kTau * 220.0 * t);
        return std::pair{s, s};
    });
    const auto speech = makeStereo(6.0, [](double t) {
        const double s = t > 2.0 && t < 4.0 ? 0.4 * std::sin(kTau * 1300.0 * t) : 0.0;
        return std::pair{s, s};
    });
    addTrack("music", addAsset("music", music)).channelStrip.ducking = {.enabled = true, .amountDb = 12.0f};
    addTrack("speech", addAsset("speech", speech));
    const auto level = [](const std::vector<float>& x, double from, double to) {
        return toneLevel(x, 220.0, from, to, 0);
    };
    const auto x = render(0.0, 6.0);
    const double before = level(x, 0.5, 1.8);
    EXPECT_NEAR(db(level(x, 2.6, 3.8) / before), -12.0, 0.5);
    EXPECT_NEAR(db(level(x, 5.2, 5.9) / before), 0.0, 0.5);
    float jump = 0.0f; // The level glides; it never clicks
    for (std::size_t i = 2; i < x.size(); i += 2U) {
        if (static_cast<double>(i / 2U) / kRate < 1.99) {
            jump = std::max(jump, std::abs(x[i] - x[i - 2U]));
        }
    }
    EXPECT_LT(jump, 0.02f);

    // Another key track, or none that plays, leaves the music alone
    sequence_.tracks[0].channelStrip.ducking.keyTrackId = core::TrackId{"other"};
    EXPECT_NEAR(db(level(render(0.0, 6.0), 2.6, 3.8) / before), 0.0, 0.1);
    sequence_.tracks[0].channelStrip.ducking.keyTrackId = core::TrackId{"speech"};
    EXPECT_NEAR(db(level(render(0.0, 6.0), 2.6, 3.8) / before), -12.0, 0.5);
    sequence_.tracks[1].channelStrip.muted = true;
    EXPECT_NEAR(db(level(render(0.0, 6.0), 2.6, 3.8) / before), 0.0, 0.1);
}

TEST_F(AudioSuiteTest, WavFilesRoundTripAndUnfinishedOnesAreRemoved) {
    const auto tone = makeStereo(1.3, [](double t) {
        return std::pair{0.5 * std::sin(kTau * 400.0 * t), -0.25 * std::sin(kTau * 900.0 * t)};
    });
    const core::AssetId id = addAsset("tone", tone);
    const std::filesystem::path copy = dir_ / "sub" / "copy.wav";
    ASSERT_TRUE(extractAudioToWav(project_.assets.at(id).filePath, 0.0, 1.3, copy));
    auto decoder = AudioClipDecoder::open(copy, kRate);
    ASSERT_TRUE(decoder);
    std::vector<float> back(tone.size());
    ASSERT_TRUE(decoder.value()->readStereoFrames(0, back.size() / 2U, back.data()));
    double worst = 0.0;
    for (std::size_t i = 0; i < tone.size(); ++i) {
        worst = std::max(worst, std::abs(static_cast<double>(back[i]) - tone[i]));
    }
    EXPECT_LT(worst, 1e-6);

    // A rendered stretch, placed again with the centre pan made up for, sounds the same
    addTrack("a", id);
    const std::filesystem::path mix = dir_ / "mix.wav";
    ASSERT_TRUE(renderSequenceToWav(*snapshot(), 4800, 24000, mix));
    auto mixed = AudioClipDecoder::open(mix, kRate);
    ASSERT_TRUE(mixed);
    std::vector<float> m(24000U * 2U);
    ASSERT_TRUE(mixed.value()->readStereoFrames(0, 24000U, m.data()));
    EXPECT_NEAR(db(rms(m, 0.0, 0.5) / rms(tone, 0.1, 0.6)), MultiTrackMixer::kCentrePanDb, 0.01);

    std::stop_source cancelled;
    cancelled.request_stop();
    const std::filesystem::path never = dir_ / "never.wav";
    EXPECT_FALSE(extractAudioToWav(project_.assets.at(id).filePath, 0.0, 1.3, never, cancelled.get_token()));
    EXPECT_FALSE(std::filesystem::exists(never));
    EXPECT_FALSE(extractAudioToWav(dir_ / "missing.mp4", 0.0, 1.0, never));
    EXPECT_FALSE(std::filesystem::exists(never));
}

TEST_F(AudioSuiteTest, RecorderWritesWhatTheMicrophoneDelivers) {
    VoiceRecorder recorder;
    const std::filesystem::path file = dir_ / "take.wav";
    ASSERT_TRUE(recorder.startWithoutDevice(file));
    EXPECT_FALSE(recorder.startWithoutDevice(dir_ / "other.wav"));
    const auto voice = makeStereo(1.0, [](double t) {
        const double s = 0.6 * std::sin(kTau * 300.0 * t);
        return std::pair{s, s};
    });
    for (std::size_t at = 0; at < voice.size() / 2U; at += 480U) {
        recorder.captureCallback(voice.data() + at * 2U, 480U);
    }
    EXPECT_NEAR(recorder.takePeakLevel(), 0.6f, 0.01f);
    EXPECT_EQ(recorder.takePeakLevel(), 0.0f);
    EXPECT_NEAR(recorder.recordedSeconds(), 1.0, 1e-9);
    ASSERT_TRUE(recorder.stop());
    EXPECT_EQ(recorder.droppedFrames(), 0U);
    EXPECT_FALSE(recorder.isRecording());
    auto decoder = AudioClipDecoder::open(file, kRate);
    ASSERT_TRUE(decoder);
    std::vector<float> back(voice.size());
    ASSERT_TRUE(decoder.value()->readStereoFrames(0, back.size() / 2U, back.data()));
    EXPECT_NEAR(rms(back, 0.0, 1.0), rms(voice, 0.0, 1.0), 1e-4);

    // Nothing is left over from a take that is empty or thrown away
    ASSERT_TRUE(recorder.startWithoutDevice(dir_ / "empty.wav"));
    EXPECT_FALSE(recorder.stop());
    EXPECT_FALSE(std::filesystem::exists(dir_ / "empty.wav"));
    ASSERT_TRUE(recorder.startWithoutDevice(dir_ / "dropped.wav"));
    recorder.captureCallback(voice.data(), 480U);
    recorder.cancel();
    EXPECT_FALSE(std::filesystem::exists(dir_ / "dropped.wav"));
    recorder.captureCallback(voice.data(), 480U); // A late callback is ignored
    EXPECT_FALSE(recorder.stop());
}

} // namespace
} // namespace cutpro::audio
