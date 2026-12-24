#include <cutpro/audio/analysis/audio_file_tools.h>
#include <cutpro/audio/analysis/sound_sync.h>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace cutpro::audio {
namespace {

constexpr double kRate = 48000.0;

// Speech-like sound: syllables of random length, pitch and loudness with pauses between them
std::vector<float> talk(double seconds, unsigned seed) {
    std::mt19937 random(seed);
    const auto between = [&random](double lo, double hi) {
        return lo + (hi - lo) * static_cast<double>(random()) / static_cast<double>(std::mt19937::max());
    };
    std::vector<float> out(static_cast<std::size_t>(seconds * kRate), 0.0f);
    for (double t = between(0.0, 0.3); t < seconds;) {
        const double length = between(0.06, 0.28);
        const double hz = between(110.0, 260.0);
        const double level = between(0.05, 0.3);
        const double hiss = between(0.0, 0.25);
        const auto from = static_cast<std::size_t>(t * kRate);
        const auto count = static_cast<std::size_t>(length * kRate);
        for (std::size_t i = 0; i < count && from + i < out.size(); ++i) {
            const double u = static_cast<double>(i) / static_cast<double>(count);
            const double p = 2.0 * std::numbers::pi * hz * static_cast<double>(i) / kRate;
            double x = 0.0;
            for (int h = 1; h <= 14; ++h) {
                x += std::sin(p * h) / h;
            }
            out[from + i] = static_cast<float>(level * std::sin(std::numbers::pi * u) * (x + between(-1.0, 1.0) * hiss * 4.0));
        }
        t += length + (between(0.0, 1.0) < 0.15 ? between(0.3, 1.2) : between(0.01, 0.12));
    }
    return out;
}

struct Microphone {
    double from = 0.0; // Seconds of the event
    double to = 0.0;
    float gain = 1.0f;
    float noise = 0.0f;
    float echo = 0.0f;   // Level of one reflection after 23 ms
    float muffled = 0.0f; // Low-pass amount
};

std::vector<float> record(const std::vector<float>& event, const Microphone& mic, unsigned seed) {
    std::mt19937 random(seed);
    const auto from = static_cast<std::ptrdiff_t>(std::llround(mic.from * kRate));
    const auto to = static_cast<std::ptrdiff_t>(std::llround(mic.to * kRate));
    std::vector<float> out;
    float smooth = 0.0f;
    for (std::ptrdiff_t i = from; i < to; ++i) {
        const auto at = [&](std::ptrdiff_t n) {
            return n >= 0 && n < static_cast<std::ptrdiff_t>(event.size()) ? event[static_cast<std::size_t>(n)] : 0.0f;
        };
        const float x = at(i) + mic.echo * at(i - 1104);
        smooth += (1.0f - mic.muffled) * (x - smooth);
        const float hiss = static_cast<float>(random()) / static_cast<float>(std::mt19937::max()) * 2.0f - 1.0f;
        const float y = mic.gain * smooth + mic.noise * hiss;
        out.push_back(y);
        out.push_back(y);
    }
    return out;
}

SoundPrint printOf(const std::vector<float>& stereo) {
    SoundPrint print;
    print.addFrames(stereo.data(), stereo.size() / 2U);
    print.finish();
    return print;
}

TEST(SoundSyncTest, FindsWhenAnotherMicrophoneStarted) {
    const std::vector<float> event = talk(60.0, 11);
    const SoundPrint camera = printOf(record(event, {0.0, 50.0}, 1));
    // Quieter, noisy, in a corner with echo and a dull sound
    const SoundPrint later = printOf(record(event, {12.345, 58.0, 0.12f, 0.004f, 0.5f, 0.6f}, 2));
    const auto match = matchSoundPrints(camera, later);
    ASSERT_TRUE(match.has_value());
    EXPECT_NEAR(match->startsAfterSeconds, 12.345, 0.012);
    std::cout << "[ sync     ] strength " << match->strength << ", off by "
              << (match->startsAfterSeconds - 12.345) * 1000.0 << " ms\n";

    const auto other = matchSoundPrints(later, camera);
    ASSERT_TRUE(other.has_value());
    EXPECT_NEAR(other->startsAfterSeconds, -12.345, 0.012);
}

TEST(SoundSyncTest, DifferentSoundsAndSilenceDoNotMatch) {
    for (unsigned seed = 1; seed <= 4; ++seed) {
        const SoundPrint a = printOf(record(talk(40.0, seed), {0.0, 40.0, 1.0f, 0.002f}, seed));
        const SoundPrint b = printOf(record(talk(40.0, seed + 100U), {0.0, 40.0, 1.0f, 0.002f}, seed + 50U));
        const auto match = matchSoundPrints(a, b);
        EXPECT_FALSE(match.has_value()) << "strength " << match->strength;
    }
    const SoundPrint silence = printOf(std::vector<float>(48000U * 2U * 10U, 0.0f));
    EXPECT_FALSE(silence.usable());
    EXPECT_FALSE(matchSoundPrints(silence, silence).has_value());
}

TEST(SoundSyncTest, ARepeatedLoopIsNotTrusted) {
    std::vector<float> loop;
    const std::vector<float> bar = talk(2.0, 5);
    for (int i = 0; i < 15; ++i) {
        loop.insert(loop.end(), bar.begin(), bar.end());
    }
    EXPECT_FALSE(matchSoundPrints(printOf(record(loop, {0.0, 30.0}, 1)), printOf(record(loop, {6.0, 20.0}, 2))).has_value());
}

TEST(SoundSyncTest, LinesUpAGroupThroughAThirdRecording) {
    const std::vector<float> event = talk(90.0, 21);
    std::vector<SoundPrint> prints;
    prints.push_back(printOf(std::vector<float>(48000U * 2U * 5U, 0.0f))); // A camera without sound
    prints.push_back(printOf(record(event, {20.0, 45.0, 1.0f, 0.001f}, 1)));
    prints.push_back(printOf(record(event, {50.0, 85.0, 0.5f, 0.001f}, 2))); // Never ran with the first one
    prints.push_back(printOf(record(event, {5.0, 88.0, 0.3f, 0.002f}, 3)));
    prints.push_back(printOf(record(talk(30.0, 99), {0.0, 30.0}, 4))); // Another event
    const auto starts = alignBySound(prints);
    ASSERT_EQ(starts.size(), 5U);
    EXPECT_FALSE(starts[0].has_value());
    ASSERT_TRUE(starts[1].has_value() && starts[2].has_value() && starts[3].has_value());
    EXPECT_DOUBLE_EQ(*starts[1], 0.0);
    EXPECT_NEAR(*starts[2], 30.0, 0.02);
    EXPECT_NEAR(*starts[3], -15.0, 0.02);
    EXPECT_FALSE(starts[4].has_value());
}

TEST(SoundSyncTest, ReadsMediaFiles) {
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "cutpro_sync_test.wav";
    const std::vector<float> sound = record(talk(12.0, 3), {0.0, 12.0}, 1);
    {
        auto writer = WavFileWriter::create(file, 48000, WavFileWriter::Depth::Pcm16);
        ASSERT_TRUE(writer);
        ASSERT_TRUE(writer->writeFrames(sound.data(), sound.size() / 2U));
        ASSERT_TRUE(writer->finish());
    }
    const auto print = makeSoundPrint(file, 12.0);
    ASSERT_TRUE(print) << print.error().message;
    const auto match = matchSoundPrints(print.value(), printOf(record(talk(12.0, 3), {4.0, 11.0, 0.4f}, 2)));
    ASSERT_TRUE(match.has_value());
    EXPECT_NEAR(match->startsAfterSeconds, 4.0, 0.012);
    std::stop_source stop;
    stop.request_stop();
    EXPECT_FALSE(makeSoundPrint(file, 12.0, stop.get_token()));
    std::filesystem::remove(file);
}

} // namespace
} // namespace cutpro::audio
