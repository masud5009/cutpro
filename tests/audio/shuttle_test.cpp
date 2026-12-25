#include <cutpro/audio/engine/audio_prefetch_worker.h>
#include <cutpro/core/timeline/source_edit.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace cutpro::audio {
namespace {

namespace fs = std::filesystem;

constexpr std::int64_t kRate = 48000;

constexpr float kCentre = 0.7071f; // What the mixer gives each side of a sound in the middle

// The level tells the position: it rises by 0.1 with each quarter of a second
float levelAt(std::int64_t sample) { return 0.1f + 0.1f * static_cast<float>(sample / 12000); }

void writeSteps(const fs::path& path, std::int64_t frames) {
    std::ofstream out(path, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(frames * 4);
    out << "RIFF"; u32(36 + bytes); out << "WAVEfmt "; u32(16);
    u16(1); u16(2); u32(48000); u32(48000 * 4); u16(4); u16(16);
    out << "data"; u32(bytes);
    for (std::int64_t i = 0; i < frames; ++i) {
        const auto v = static_cast<std::int16_t>(levelAt(i) * 32767.0f);
        u16(static_cast<std::uint16_t>(v)); u16(static_cast<std::uint16_t>(v));
    }
}

TEST(MasterClockRate, RunsFasterAndBackwards) {
    MasterAudioClock clock(48000);
    const auto advance = [&](std::int64_t frames) { return clock.advanceSamplesIfGeneration(frames, clock.seekGeneration()); };
    clock.seekSamples(1000);
    clock.play();
    const std::uint64_t before = clock.seekGeneration();
    clock.setRate(4);
    EXPECT_NE(clock.seekGeneration(), before); // What was mixed ahead is of no use anymore
    EXPECT_FALSE(clock.advanceSamplesIfGeneration(10, before));
    EXPECT_TRUE(advance(100));
    EXPECT_EQ(clock.currentSample(), 1400);
    clock.setRate(-2);
    EXPECT_TRUE(advance(500));
    EXPECT_EQ(clock.currentSample(), 400);
    EXPECT_TRUE(advance(500));
    EXPECT_EQ(clock.currentSample(), 0); // Not before the start
    clock.setRate(0);
    EXPECT_EQ(clock.rate(), 1);
}

class ShuttleSoundTest : public ::testing::Test {
protected:
    void SetUp() override {
        file_ = fs::temp_directory_path() /
                ("cutpro_shuttle_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".wav");
        writeSteps(file_, 2 * kRate);
        core::MediaAsset a;
        a.id = core::AssetId{"steps"};
        a.filePath = file_;
        a.kind = core::MediaKind::Audio;
        a.duration = core::RationalTime::fromSamples(2 * kRate, kRate);
        a.audio = core::AudioStreamInfo{48000, 2, "pcm_s16le"};
        source_ = *core::SequenceSnapshot::create(core::makeSourceMonitor(a, core::kRate30), core::sourceMonitorSequenceId(), 1);
        clock_.play();
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove(file_, ec);
    }
    // The first sound after a jump to `sample` at `rate`
    std::vector<float> hear(AudioPrefetchWorker& worker, std::int64_t sample, int rate, std::size_t frames) {
        clock_.setRate(rate);
        const std::uint64_t flushes = worker.flushCount();
        clock_.seekSamples(sample);
        worker.notifyWake();
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while ((worker.flushCount() == flushes || worker.observedSeekGeneration() != clock_.seekGeneration() ||
                ring_.availableToRead() < frames) && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::vector<float> out(frames * 2U, -1.0f);
        EXPECT_EQ(ring_.read(out.data(), frames), frames);
        return out;
    }

    fs::path file_;
    MasterAudioClock clock_{48000};
    LockFreePcmRingBuffer ring_{48000 * 2};
    core::SequenceSnapshotPublisher nothing_;
    std::shared_ptr<const core::SequenceSnapshot> source_;
};

TEST_F(ShuttleSoundTest, SoundFollowsTheRate) {
    AudioPrefetchWorker worker(nothing_, clock_, ring_);
    EXPECT_FLOAT_EQ(hear(worker, 0, 1, 1000)[500], 0.0f); // No timeline: silence
    worker.playInstead(source_);

    constexpr std::size_t kFrames = 16000;
    for (const int rate : {1, 2, -1, -2}) {
        const std::int64_t start = rate > 0 ? 24000 : 72000;
        const std::vector<float> heard = hear(worker, start, rate, kFrames);
        for (const std::size_t i : {std::size_t{200}, std::size_t{5000}, std::size_t{9000}, std::size_t{15800}}) {
            const std::int64_t at = start + static_cast<std::int64_t>(i) * rate;
            ASSERT_GT(std::min(at % 12000, 12000 - at % 12000), 100) << "too near to a step";
            EXPECT_NEAR(heard[i * 2U], levelAt(at) * kCentre, 0.01f) << "rate " << rate << " at " << i;
        }
    }
    // Too fast to be understood
    EXPECT_FLOAT_EQ(hear(worker, 24000, 4, 1000)[500], 0.0f);
    EXPECT_FLOAT_EQ(hear(worker, 72000, -8, 1000)[500], 0.0f);
    // Backwards past the start there is nothing
    const std::vector<float> start = hear(worker, 3000, -1, 8000);
    EXPECT_NEAR(start[1000], levelAt(0) * kCentre, 0.01f);
    EXPECT_FLOAT_EQ(start[2U * 6000U], 0.0f);

    worker.playInstead(nullptr);
    EXPECT_FLOAT_EQ(hear(worker, 24000, 1, 1000)[500], 0.0f);
}

} // namespace
} // namespace cutpro::audio
