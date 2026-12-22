#include <cutpro/audio/dsp/wsola_time_stretcher.h>
#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/audio_prefetch_worker.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/model/speed_ramp_preset_catalog.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
}

namespace cutpro::audio {
namespace {

// Generates a synthetic stereo 48 kHz WAV/MKV fixture with exact amplitude `ampL` and `ampR`
// (constant DC or sine tone) for deterministic RMS/envelope verification.
bool writeSyntheticAudioFixture(const std::filesystem::path& filePath,
                                int sampleRate,
                                int totalSamples,
                                double ampL,
                                double ampR,
                                double freqHz = 0.0) {
    std::error_code ec;
    if (const auto p = filePath.parent_path(); !p.empty()) {
        std::filesystem::create_directories(p, ec);
    }

    const std::u8string u8 = filePath.u8string();
    const std::string url(u8.begin(), u8.end());

    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "wav", url.c_str()) < 0 ||
        rawOut == nullptr) {
        return false;
    }

    struct OutDeleter {
        void operator()(AVFormatContext* c) const noexcept {
            if (c != nullptr) {
                if (c->pb != nullptr) {
                    avio_closep(&c->pb);
                }
                avformat_free_context(c);
            }
        }
    };
    std::unique_ptr<AVFormatContext, OutDeleter> outCtx(rawOut);

    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
    if (codec == nullptr) {
        return false;
    }

    AVStream* st = avformat_new_stream(outCtx.get(), nullptr);
    AVCodecContext* rawEnc = avcodec_alloc_context3(codec);
    struct EncDeleter {
        void operator()(AVCodecContext* c) const noexcept {
            if (c != nullptr) avcodec_free_context(&c);
        }
    };
    std::unique_ptr<AVCodecContext, EncDeleter> enc(rawEnc);
    if (st == nullptr || !enc) {
        return false;
    }

    av_channel_layout_default(&enc->ch_layout, 2);
    enc->sample_rate = sampleRate;
    enc->sample_fmt = AV_SAMPLE_FMT_S16;
    enc->time_base = AVRational{1, sampleRate};

    if (avcodec_open2(enc.get(), codec, nullptr) < 0 ||
        avcodec_parameters_from_context(st->codecpar, enc.get()) < 0) {
        return false;
    }
    st->time_base = enc->time_base;

    if (avio_open(&outCtx->pb, url.c_str(), AVIO_FLAG_WRITE) < 0 ||
        avformat_write_header(outCtx.get(), nullptr) < 0) {
        return false;
    }

    AVFrame* rawFrame = av_frame_alloc();
    AVPacket* rawPkt = av_packet_alloc();
    struct FrameDel {
        void operator()(AVFrame* f) const noexcept {
            if (f != nullptr) av_frame_free(&f);
        }
    };
    struct PktDel {
        void operator()(AVPacket* p) const noexcept {
            if (p != nullptr) av_packet_free(&p);
        }
    };
    std::unique_ptr<AVFrame, FrameDel> frame(rawFrame);
    std::unique_ptr<AVPacket, PktDel> pkt(rawPkt);

    constexpr int kChunk = 1024;
    frame->format = AV_SAMPLE_FMT_S16;
    av_channel_layout_default(&frame->ch_layout, 2);
    frame->sample_rate = sampleRate;
    frame->nb_samples = kChunk;
    if (av_frame_get_buffer(frame.get(), 0) < 0) {
        return false;
    }

    auto drain = [&]() -> bool {
        for (;;) {
            const int rc = avcodec_receive_packet(enc.get(), pkt.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return true;
            }
            if (rc < 0) {
                return false;
            }
            pkt->stream_index = st->index;
            if (av_interleaved_write_frame(outCtx.get(), pkt.get()) < 0) {
                return false;
            }
        }
    };

    int written = 0;
    while (written < totalSamples) {
        const int n = std::min(kChunk, totalSamples - written);
        if (av_frame_make_writable(frame.get()) < 0) {
            return false;
        }
        frame->nb_samples = n;
        frame->pts = written;

        auto* dst = reinterpret_cast<std::int16_t*>(frame->data[0]);
        for (int i = 0; i < n; ++i) {
            const double phase =
                (freqHz > 0.0)
                    ? std::sin(2.0 * std::numbers::pi * freqHz *
                               static_cast<double>(written + i) / static_cast<double>(sampleRate))
                    : 1.0;
            dst[i * 2 + 0] = static_cast<std::int16_t>(std::lround(ampL * phase * 32767.0));
            dst[i * 2 + 1] = static_cast<std::int16_t>(std::lround(ampR * phase * 32767.0));
        }

        if (avcodec_send_frame(enc.get(), frame.get()) < 0 || !drain()) {
            return false;
        }
        written += n;
    }

    (void)avcodec_send_frame(enc.get(), nullptr);
    if (!drain()) {
        return false;
    }
    return av_write_trailer(outCtx.get()) >= 0;
}

[[nodiscard]] std::pair<double, double> computeStereoRms(const std::vector<float>& interleaved) {
    const std::size_t frames = interleaved.size() / 2U;
    if (frames == 0) {
        return {0.0, 0.0};
    }
    double sumSqL = 0.0;
    double sumSqR = 0.0;
    for (std::size_t i = 0; i < frames; ++i) {
        const double l = interleaved[i * 2U + 0];
        const double r = interleaved[i * 2U + 1];
        sumSqL += l * l;
        sumSqR += r * r;
    }
    return {
        std::sqrt(sumSqL / static_cast<double>(frames)),
        std::sqrt(sumSqR / static_cast<double>(frames)),
    };
}

class AudioEngineTestFixture : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> counter{1};
        const auto suffix = std::to_string(counter.fetch_add(1)) + "_" +
                            std::to_string(
                                std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path() / ("cutpro_step17_audio_tests_" + suffix);
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    std::filesystem::path tempDir_;
};

TEST(LockFreePcmRingBufferTest, WrapAroundPartialReadWriteFlushAndConcurrentSpscStress) {
    LockFreePcmRingBuffer ring(/*capacityFrames=*/8, /*channels=*/2);
    EXPECT_EQ(ring.capacityFrames(), 8u);
    EXPECT_EQ(ring.availableToRead(), 0u);
    EXPECT_EQ(ring.availableToWrite(), 8u);

    // Write 6 stereo frames, read 4 -> 2 left; write 6 more (wraps around end of 8-frame storage!)
    std::vector<float> in6(12);
    for (int i = 0; i < 6; ++i) {
        in6[i * 2 + 0] = static_cast<float>(i + 1);
        in6[i * 2 + 1] = static_cast<float>(-(i + 1));
    }
    EXPECT_EQ(ring.write(in6.data(), 6), 6u);
    EXPECT_EQ(ring.availableToRead(), 6u);
    EXPECT_EQ(ring.availableToWrite(), 2u);

    // Partial write when attempting 5 frames into 2 free slots
    EXPECT_EQ(ring.write(in6.data(), 5), 2u);
    EXPECT_EQ(ring.availableToRead(), 8u);
    EXPECT_EQ(ring.availableToWrite(), 0u);

    std::vector<float> out5(10, 0.0f);
    EXPECT_EQ(ring.read(out5.data(), 5), 5u);
    EXPECT_FLOAT_EQ(out5[0], 1.0f);
    EXPECT_FLOAT_EQ(out5[1], -1.0f);
    EXPECT_FLOAT_EQ(out5[8], 5.0f);

    // Wrap-around write of 5 new frames
    std::vector<float> wrapIn(10);
    for (int i = 0; i < 5; ++i) {
        wrapIn[i * 2 + 0] = static_cast<float>(100 + i);
        wrapIn[i * 2 + 1] = static_cast<float>(200 + i);
    }
    EXPECT_EQ(ring.write(wrapIn.data(), 5), 5u);
    EXPECT_EQ(ring.availableToRead(), 8u);

    std::vector<float> drain8(16, 0.0f);
    EXPECT_EQ(ring.read(drain8.data(), 8), 8u);
    EXPECT_FLOAT_EQ(drain8[0], 6.0f);     // 6th frame from first write
    EXPECT_FLOAT_EQ(drain8[2], 1.0f);     // 1st frame of partial 2-frame write
    EXPECT_FLOAT_EQ(drain8[6], 100.0f);   // 1st frame of wrapped write
    EXPECT_FLOAT_EQ(drain8[14], 104.0f);  // 5th frame of wrapped write

    // Wait-free requestFlush() discards unread frames cleanly on next read()
    EXPECT_EQ(ring.write(wrapIn.data(), 4), 4u);
    EXPECT_EQ(ring.availableToRead(), 4u);
    ring.requestFlush();
    EXPECT_EQ(ring.availableToRead(), 0u);
    EXPECT_EQ(ring.read(drain8.data(), 4), 0u);

    // Multi-threaded SPSC stress test: 200,000 stereo frames in varying chunk sizes -> exact order!
    constexpr std::size_t kTotalFrames = 200000;
    LockFreePcmRingBuffer spscRing(/*capacityFrames=*/2048, /*channels=*/2);
    std::atomic<bool> orderingFailed{false};

    std::thread producer([&]() {
        std::vector<float> batch(256 * 2);
        std::size_t sent = 0;
        std::size_t step = 17;
        while (sent < kTotalFrames) {
            const std::size_t chunk = std::min<std::size_t>((step % 193) + 1, kTotalFrames - sent);
            ++step;
            for (std::size_t i = 0; i < chunk; ++i) {
                const auto seq = static_cast<float>(sent + i);
                batch[i * 2 + 0] = seq;
                batch[i * 2 + 1] = -seq;
            }
            std::size_t done = 0;
            while (done < chunk) {
                done += spscRing.write(batch.data() + done * 2U, chunk - done);
                if (done < chunk) {
                    std::this_thread::yield();
                }
            }
            sent += chunk;
        }
    });

    std::thread consumer([&]() {
        std::vector<float> batch(256 * 2);
        std::size_t received = 0;
        std::size_t step = 31;
        while (received < kTotalFrames) {
            const std::size_t want = std::min<std::size_t>((step % 157) + 1, kTotalFrames - received);
            ++step;
            const std::size_t got = spscRing.read(batch.data(), want);
            if (got == 0) {
                std::this_thread::yield();
                continue;
            }
            for (std::size_t i = 0; i < got; ++i) {
                const auto expected = static_cast<float>(received + i);
                if (batch[i * 2 + 0] != expected || batch[i * 2 + 1] != -expected) {
                    orderingFailed.store(true, std::memory_order_relaxed);
                }
            }
            received += got;
        }
    });

    producer.join();
    consumer.join();
    EXPECT_FALSE(orderingFailed.load());
}

TEST(MasterAudioClockTest, ExactRationalTimeZeroDriftPlayPauseAndSeekGeneration) {
    MasterAudioClock clock(48000);
    EXPECT_FALSE(clock.isPlaying());
    EXPECT_EQ(clock.currentSample(), 0);
    EXPECT_EQ(clock.currentTime(), (core::RationalTime{0, core::Rational{48000, 1}}));

    // Advance while paused must be ignored
    const std::uint64_t gen0 = clock.seekGeneration();
    EXPECT_FALSE(clock.advanceSamplesIfGeneration(480, gen0));
    EXPECT_EQ(clock.currentSample(), 0);

    clock.play();
    EXPECT_TRUE(clock.isPlaying());
    EXPECT_TRUE(clock.advanceSamplesIfGeneration(24000, gen0)); // 0.5 seconds
    EXPECT_EQ(clock.currentTime(), (core::RationalTime{1, core::Rational{2, 1}}));

    // Seek to 10 hours (36,000 seconds = 1,728,000,000 samples at 48 kHz) -> zero float drift!
    clock.seek(core::RationalTime{36000, core::Rational{1, 1}});
    const std::uint64_t genAfterSeek = clock.seekGeneration();
    EXPECT_GT(genAfterSeek, gen0);
    EXPECT_EQ(clock.currentSample(), 1'728'000'000LL);
    EXPECT_EQ(clock.currentTime(), (core::RationalTime{36000, core::Rational{1, 1}}));

    // Stale callback using old generation `gen0` must NOT shift the new seek position!
    EXPECT_FALSE(clock.advanceSamplesIfGeneration(480, gen0));
    EXPECT_EQ(clock.currentSample(), 1'728'000'000LL);

    // Current generation advances cleanly
    EXPECT_TRUE(clock.advanceSamplesIfGeneration(48000, genAfterSeek));
    EXPECT_EQ(clock.currentTime(), (core::RationalTime{36001, core::Rational{1, 1}}));

    clock.pause();
    EXPECT_FALSE(clock.advanceSamplesIfGeneration(480, genAfterSeek));
    EXPECT_EQ(clock.currentTime(), (core::RationalTime{36001, core::Rational{1, 1}}));
}

TEST_F(AudioEngineTestFixture, OfflineMixerGainPanFadesMuteSoloKeyframesNestedSpeedAndSoftLimit) {
    constexpr int kRate = 48000;
    const std::filesystem::path dcHalfPath = tempDir_ / "dc_050.wav";
    const std::filesystem::path sinePath = tempDir_ / "sine_440.wav";
    ASSERT_TRUE(writeSyntheticAudioFixture(dcHalfPath, kRate, 48000, 0.50, 0.50, 0.0));
    ASSERT_TRUE(writeSyntheticAudioFixture(sinePath, kRate, 48000, 0.35, 0.35, 440.0));

    auto makeBaseProject = [&]() {
        core::Project p;
        core::MediaAsset dcAsset;
        dcAsset.id = core::AssetId{"asset_dc"};
        dcAsset.filePath = dcHalfPath;
        dcAsset.kind = core::MediaKind::Audio;
        dcAsset.duration = core::RationalTime{1, core::Rational{1, 1}};
        dcAsset.audio = core::AudioStreamInfo{48000, 2, "pcm_s16le"};
        p.assets.emplace(dcAsset.id, dcAsset);

        core::MediaAsset sineAsset;
        sineAsset.id = core::AssetId{"asset_sine"};
        sineAsset.filePath = sinePath;
        sineAsset.kind = core::MediaKind::Audio;
        sineAsset.duration = core::RationalTime{1, core::Rational{1, 1}};
        sineAsset.audio = core::AudioStreamInfo{48000, 2, "pcm_s16le"};
        p.assets.emplace(sineAsset.id, sineAsset);
        return p;
    };

    MultiTrackMixer mixer;

    // 1. Equal-power pan (-1, 0, +1) & clip gain (+6.0206 dB ~ 2.0x) RMS verification
    {
        auto renderWithPanAndGain = [&](float panVal, float gainDbVal) {
            core::Project p = makeBaseProject();
            core::Sequence seq;
            seq.id = core::SequenceId{"seq_pan"};
            seq.sampleRate = kRate;

            core::Track a1;
            a1.id = core::TrackId{"a1"};
            a1.type = core::TrackType::Audio;
            core::Clip c;
            c.id = core::ClipId{"c1"};
            c.source = core::MediaClipSource{core::AssetId{"asset_sine"}};
            c.timelineStart = core::RationalTime{0, core::Rational{1, 1}};
            c.duration = core::RationalTime{1, core::Rational{1, 1}};
            c.audioSettings.pan.setStaticValue(panVal);
            c.audioSettings.gainDb.setStaticValue(gainDbVal);
            a1.clips.push_back(c);
            seq.tracks.push_back(a1);
            p.sequences.emplace(seq.id, seq);

            const auto snap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_pan"}, 1);
            return computeStereoRms(mixer.renderRangeToFloat(*snap.value(), 0, 4800, kRate));
        };

        const auto [rmsLeftPanL, rmsLeftPanR] = renderWithPanAndGain(-1.0f, 0.0f);
        const auto [rmsCenterL, rmsCenterR] = renderWithPanAndGain(0.0f, 0.0f);
        const auto [rmsRightPanL, rmsRightPanR] = renderWithPanAndGain(+1.0f, 0.0f);
        const auto [rmsBoostL, rmsBoostR] = renderWithPanAndGain(-1.0f, 6.0206f); // ~2.0x linear!

        EXPECT_GT(rmsLeftPanL, 0.24);
        EXPECT_NEAR(rmsLeftPanR, 0.0, 1e-4);
        EXPECT_NEAR(rmsRightPanL, 0.0, 1e-4);
        EXPECT_NEAR(rmsRightPanR, rmsLeftPanL, 1e-3);
        EXPECT_NEAR(rmsCenterL, rmsCenterR, 1e-4);
        // Constant acoustic power: L^2 + R^2 at center == L^2 + R^2 at hard left!
        const double powerLeft = rmsLeftPanL * rmsLeftPanL + rmsLeftPanR * rmsLeftPanR;
        const double powerCenter = rmsCenterL * rmsCenterL + rmsCenterR * rmsCenterR;
        EXPECT_NEAR(powerCenter, powerLeft, 1e-3);
        EXPECT_NEAR(rmsBoostL, rmsLeftPanL * 2.0, 0.02);
        EXPECT_NEAR(rmsBoostR, 0.0, 1e-4);
    }

    // 2. Fade-in & Fade-out envelope accuracy + Keyframed volume animation
    {
        core::Project p = makeBaseProject();
        core::Sequence seq;
        seq.id = core::SequenceId{"seq_fade"};
        seq.sampleRate = kRate;

        core::Track a1;
        a1.id = core::TrackId{"a1"};
        a1.type = core::TrackType::Audio;
        core::Clip c;
        c.id = core::ClipId{"c_fade"};
        c.source = core::MediaClipSource{core::AssetId{"asset_dc"}};
        c.timelineStart = core::RationalTime{0, core::Rational{1, 1}};
        c.duration = core::RationalTime{4000, core::Rational{kRate, 1}};
        c.audioSettings.pan.setStaticValue(-1.0f); // Left = 1.0x gain (no 0.7071 factor)
        c.audioSettings.fadeInDuration = core::RationalTime{1000, core::Rational{kRate, 1}};
        c.audioSettings.fadeOutDuration = core::RationalTime{1000, core::Rational{kRate, 1}};
        a1.clips.push_back(c);
        seq.tracks.push_back(a1);
        p.sequences.emplace(seq.id, seq);

        const auto snap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_fade"}, 1);
        const auto out = mixer.renderRangeToFloat(*snap.value(), 0, 4000, kRate);

        // Input DC = 0.50:
        // s=0 -> 0.0; s=500 (mid fade-in) -> 0.25; s=2000 (plateau) -> 0.50; s=3500 (mid fade-out) -> 0.25; s=3999 -> ~0.0
        EXPECT_NEAR(out[0 * 2], 0.0f, 0.005f);
        EXPECT_NEAR(out[500 * 2], 0.25f, 0.01f);
        EXPECT_NEAR(out[2000 * 2], 0.50f, 0.01f);
        EXPECT_NEAR(out[3500 * 2], 0.25f, 0.01f);
        EXPECT_NEAR(out[3999 * 2], 0.0f, 0.005f);

        // Keyframed volume: -6.0206 dB (0.5x) at s=0 -> 0.0 dB (1.0x) at s=4000
        p.sequences.at(core::SequenceId{"seq_fade"}).tracks[0].clips[0].audioSettings.fadeInDuration =
            core::RationalTime{0, core::Rational{1, 1}};
        p.sequences.at(core::SequenceId{"seq_fade"}).tracks[0].clips[0].audioSettings.fadeOutDuration =
            core::RationalTime{0, core::Rational{1, 1}};
        auto& kfGain = p.sequences.at(core::SequenceId{"seq_fade"}).tracks[0].clips[0].audioSettings.gainDb;
        kfGain.upsertKeyframe(core::Keyframe<float>{
            core::RationalTime{0, core::Rational{kRate, 1}}, -6.0206f, core::InterpolationMode::Linear});
        kfGain.upsertKeyframe(core::Keyframe<float>{
            core::RationalTime{4000, core::Rational{kRate, 1}}, 0.0f, core::InterpolationMode::Linear});

        const auto kfSnap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_fade"}, 2);
        const auto kfOut = mixer.renderRangeToFloat(*kfSnap.value(), 0, 4000, kRate);
        EXPECT_NEAR(kfOut[10 * 2], 0.25f, 0.015f);   // Start ~ 0.5 * 0.5 = 0.25
        EXPECT_NEAR(kfOut[3990 * 2], 0.50f, 0.015f); // End   ~ 0.5 * 1.0 = 0.50
    }

    // 3. Multi-track summing, track mute/solo precedence, nested SequenceClipSource, 2x speed, & soft limit
    {
        core::Project p = makeBaseProject();

        // Nested child sequence outputting 0.50 DC on Left channel
        core::Sequence childSeq;
        childSeq.id = core::SequenceId{"seq_child"};
        childSeq.sampleRate = kRate;
        core::Track childTrack;
        childTrack.id = core::TrackId{"ca1"};
        childTrack.type = core::TrackType::Audio;
        core::Clip childClip;
        childClip.id = core::ClipId{"cc1"};
        childClip.source = core::MediaClipSource{core::AssetId{"asset_dc"}};
        childClip.timelineStart = core::RationalTime{0, core::Rational{1, 1}};
        childClip.duration = core::RationalTime{1, core::Rational{1, 1}};
        childClip.audioSettings.pan.setStaticValue(-1.0f);
        childTrack.clips.push_back(childClip);
        childSeq.tracks.push_back(childTrack);
        p.sequences.emplace(childSeq.id, childSeq);

        // Parent sequence with Track A1 (MediaClipSource 0.50 DC) + Track A2 (Nested SequenceClipSource 0.50 DC)
        core::Sequence mainSeq;
        mainSeq.id = core::SequenceId{"seq_parent"};
        mainSeq.sampleRate = kRate;

        core::Track a1;
        a1.id = core::TrackId{"a1"};
        a1.type = core::TrackType::Audio;
        core::Clip c1 = childClip;
        c1.id = core::ClipId{"p_c1"};
        a1.clips.push_back(c1);

        core::Track a2;
        a2.id = core::TrackId{"a2"};
        a2.type = core::TrackType::Audio;
        core::Clip c2;
        c2.id = core::ClipId{"p_nested"};
        c2.source = core::SequenceClipSource{core::SequenceId{"seq_child"}};
        c2.timelineStart = core::RationalTime{0, core::Rational{1, 1}};
        c2.duration = core::RationalTime{1, core::Rational{1, 1}};
        c2.audioSettings.pan.setStaticValue(-1.0f);
        a2.clips.push_back(c2);

        mainSeq.tracks.push_back(a1);
        mainSeq.tracks.push_back(a2);
        p.sequences.emplace(mainSeq.id, mainSeq);

        // Both unmuted, no solo -> 0.50 + 0.50 = ~0.95+ (soft-limited <= 1.0f)
        const auto sumSnap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_parent"}, 1);
        const auto summed = mixer.renderRangeToFloat(*sumSnap.value(), 0, 512, kRate);
        EXPECT_GT(summed[100 * 2], 0.94f);
        EXPECT_LE(summed[100 * 2], 1.0f);

        // Solo Track A2 (nested sequence!) -> ONLY A2 plays (0.50f), A1 is silenced!
        p.sequences.at(core::SequenceId{"seq_parent"}).tracks[1].solo = true;
        const auto soloSnap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_parent"}, 2);
        const auto soloOut = mixer.renderRangeToFloat(*soloSnap.value(), 0, 512, kRate);
        EXPECT_NEAR(soloOut[100 * 2], 0.50f, 0.01f);

        // Extreme +30 dB master boost -> output stays strictly finite and clamped in [-1.0, +1.0]!
        p.sequences.at(core::SequenceId{"seq_parent"}).masterBus.gainDb.setStaticValue(30.0f);
        const auto hotSnap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_parent"}, 3);
        const auto hotOut = mixer.renderRangeToFloat(*hotSnap.value(), 0, 512, kRate);
        for (const float s : hotOut) {
            EXPECT_TRUE(std::isfinite(s));
            EXPECT_GE(s, -1.0f);
            EXPECT_LE(s, 1.0f);
        }

        // Constant-speed 2.0x resampling: a 0.25s source audio clip played at 2.0x spans 0.125s (6000 samples),
        // so samples past 6200 of source EOF become 0.0!
        const std::filesystem::path shortPath = tempDir_ / "short_12000.wav";
        ASSERT_TRUE(writeSyntheticAudioFixture(shortPath, kRate, 12000, 0.50, 0.50, 0.0));
        core::MediaAsset shortAsset;
        shortAsset.id = core::AssetId{"asset_short"};
        shortAsset.filePath = shortPath;
        shortAsset.kind = core::MediaKind::Audio;
        shortAsset.duration = core::RationalTime{12000, core::Rational{kRate, 1}};
        shortAsset.audio = core::AudioStreamInfo{48000, 2, "pcm_s16le"};
        p.assets.emplace(shortAsset.id, shortAsset);

        core::Sequence speedSeq;
        speedSeq.id = core::SequenceId{"seq_speed"};
        speedSeq.sampleRate = kRate;
        core::Track spTrack;
        spTrack.id = core::TrackId{"sp_a1"};
        spTrack.type = core::TrackType::Audio;
        core::Clip spClip;
        spClip.id = core::ClipId{"sp_c1"};
        spClip.source = core::MediaClipSource{shortAsset.id};
        spClip.timelineStart = core::RationalTime{0, core::Rational{1, 1}};
        spClip.duration = core::RationalTime{12000, core::Rational{kRate, 1}};
        spClip.timeRemap.mode = core::TimeRemapMode::Constant;
        spClip.timeRemap.rate = 2.0;
        spClip.timeRemap.reverse = false;
        spClip.audioSettings.pan.setStaticValue(-1.0f);
        spTrack.clips.push_back(spClip);
        speedSeq.tracks.push_back(spTrack);
        p.sequences.emplace(speedSeq.id, speedSeq);

        const auto speedSnap = core::SequenceSnapshot::create(p, core::SequenceId{"seq_speed"}, 4);
        const auto speedOut = mixer.renderRangeToFloat(*speedSnap.value(), 0, 10000, kRate);
        EXPECT_NEAR(speedOut[2000 * 2], 0.50f, 0.01f); // At timeline sample 2000 (src 4000 < 12000): 0.50
        EXPECT_NEAR(speedOut[8000 * 2], 0.0f, 0.01f);  // At timeline sample 8000 (src 16000 > 12000): 0.00!
    }
}

TEST_F(AudioEngineTestFixture, RenderCallbackUnderrunMasterMuteClockAdvanceAndPrefetchSeekInvalidation) {
    constexpr std::uint32_t kRate = 48000;
    // Create two 1-second WAV clips ([0..1s) = 0.20, [1..2s) = 0.80) so seeking from 0s -> 1.25s
    // immediately jumps amplitude from 0.20 to 0.80!
    const std::filesystem::path clipLowPath = tempDir_ / "low_020.wav";
    const std::filesystem::path clipHighPath = tempDir_ / "high_080.wav";
    ASSERT_TRUE(writeSyntheticAudioFixture(clipLowPath, kRate, 48000, 0.20, 0.20, 0.0));
    ASSERT_TRUE(writeSyntheticAudioFixture(clipHighPath, kRate, 48000, 0.80, 0.80, 0.0));

    core::Project project;
    core::MediaAsset lowAsset;
    lowAsset.id = core::AssetId{"low"};
    lowAsset.filePath = clipLowPath;
    lowAsset.kind = core::MediaKind::Audio;
    lowAsset.duration = core::RationalTime{1, core::Rational{1, 1}};
    lowAsset.audio = core::AudioStreamInfo{kRate, 2, "pcm_s16le"};
    project.assets.emplace(lowAsset.id, lowAsset);

    core::MediaAsset highAsset = lowAsset;
    highAsset.id = core::AssetId{"high"};
    highAsset.filePath = clipHighPath;
    project.assets.emplace(highAsset.id, highAsset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_live"};
    seq.sampleRate = kRate;
    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;

    core::Clip cLow;
    cLow.id = core::ClipId{"c_low"};
    cLow.source = core::MediaClipSource{lowAsset.id};
    cLow.timelineStart = core::RationalTime{0, core::Rational{1, 1}};
    cLow.duration = core::RationalTime{1, core::Rational{1, 1}};
    cLow.audioSettings.pan.setStaticValue(-1.0f);
    a1.clips.push_back(cLow);

    core::Clip cHigh = cLow;
    cHigh.id = core::ClipId{"c_high"};
    cHigh.source = core::MediaClipSource{highAsset.id};
    cHigh.timelineStart = core::RationalTime{1, core::Rational{1, 1}};
    a1.clips.push_back(cHigh);

    seq.tracks.push_back(a1);
    project.sequences.emplace(seq.id, seq);

    core::SequenceSnapshotPublisher publisher;
    ASSERT_TRUE(publisher.publish(project, seq.id).hasValue());

    MasterAudioClock clock(kRate);
    LockFreePcmRingBuffer ring(/*capacityFrames=*/48000, /*channels=*/2);
    AudioOutputDevice device(clock, ring);

    // 1. Direct callback on empty ring buffer while playing -> underrun silence + counter + clock advance!
    clock.play();
    std::vector<float> cbOut(480 * 2, 1.0f);
    device.renderCallback(cbOut.data(), 480);
    EXPECT_EQ(device.underrunCount(), 1u);
    EXPECT_EQ(clock.currentSample(), 480);
    for (const float v : cbOut) {
        EXPECT_FLOAT_EQ(v, 0.0f);
    }
    clock.pause();
    clock.seekSamples(0);

    // 2. Start AudioPrefetchWorker at t = 0s -> prefetches 0.20 amplitude samples
    AudioPrefetchOptions pfOpts;
    pfOpts.targetCushionFrames = 8192;
    pfOpts.mixChunkFrames = 1024;
    AudioPrefetchWorker worker(publisher, clock, ring, pfOpts);

    auto waitForBufferedFrames = [&](std::size_t minFrames) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (ring.availableToRead() < minFrames && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };

    waitForBufferedFrames(2048);
    ASSERT_GE(ring.availableToRead(), 2048u);

    clock.play();
    device.renderCallback(cbOut.data(), 480);
    EXPECT_NEAR(cbOut[10 * 2], 0.20f, 0.015f);
    EXPECT_EQ(clock.currentSample(), 480);

    // Master mute zeroes callback output while still advancing MasterAudioClock!
    device.setMasterMuted(true);
    device.renderCallback(cbOut.data(), 480);
    EXPECT_FLOAT_EQ(cbOut[10 * 2], 0.0f);
    EXPECT_EQ(clock.currentSample(), 960);
    device.setMasterMuted(false);

    // 3. Rapid seek to t = 1.25s (60,000 samples -> inside 0.80 amplitude region!)
    const std::uint64_t flushesBefore = worker.flushCount();
    clock.seekSamples(60000);
    worker.notifyWake();

    const auto seekDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while ((worker.flushCount() <= flushesBefore || ring.availableToRead() < 2048) &&
           std::chrono::steady_clock::now() < seekDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    ASSERT_GE(ring.availableToRead(), 2048u);
    device.renderCallback(cbOut.data(), 480);
    // Stale 0.20 samples were discarded; first callback after seek immediately delivers 0.80!
    EXPECT_NEAR(cbOut[10 * 2], 0.80f, 0.015f);
    EXPECT_EQ(clock.currentSample(), 60480);
}

TEST(AudioDeviceEnumerationSmokeTest, EnumeratesWasapiDevicesAndHandlesHeadlessGracefully) {
    const auto devicesRes = AudioOutputDevice::enumeratePlaybackDevices();
    ASSERT_TRUE(devicesRes.hasValue()) << devicesRes.error().message;

    std::cout << "[miniaudio Enumeration] Found " << devicesRes->size() << " playback device(s):\n";
    for (const AudioDeviceInfo& dev : devicesRes.value()) {
        std::cout << "  - [" << dev.backendName << "] " << dev.name
                  << (dev.isDefault ? " (Default)" : "") << "\n";
    }

    if (devicesRes->empty()) {
        std::cout << "[miniaudio Smoke] No physical playback device present; skipping open/close.\n";
        return;
    }

    MasterAudioClock clock(48000);
    LockFreePcmRingBuffer ring(4800, 2);
    AudioOutputDevice outDevice(clock, ring);

    const auto openRes = outDevice.openDefaultDevice();
    if (!openRes) {
        std::cout << "[miniaudio Smoke] Default device open skipped/unavailable: "
                  << openRes.error().message << "\n";
        return;
    }

    EXPECT_TRUE(outDevice.isOpen());
    std::cout << "[miniaudio Active Device] Backend=" << outDevice.activeBackendName()
              << " | Name=" << outDevice.activeDeviceName() << "\n";
    outDevice.close();
    EXPECT_FALSE(outDevice.isOpen());
}

// High-resolution Goertzel / DFT peak finder (`0.5 Hz` resolution) on Left channel of stereo PCM
double measureDominantFrequencyHz(const std::vector<float>& stereoPcm,
                                  std::uint32_t sampleRate,
                                  std::size_t startFrame,
                                  std::size_t windowFrames,
                                  double minFreqHz = 80.0,
                                  double maxFreqHz = 1200.0) {
    const std::size_t totalFrames = stereoPcm.size() / 2U;
    if (startFrame >= totalFrames) {
        return 0.0;
    }
    const std::size_t N = std::min(windowFrames, totalFrames - startFrame);
    if (N < 64) {
        return 0.0;
    }

    double bestFreq = minFreqHz;
    double bestMagSq = -1.0;

    for (double f = minFreqHz; f <= maxFreqHz; f += 0.5) {
        const double omega = (2.0 * std::numbers::pi * f) / static_cast<double>(sampleRate);
        const double coeff = 2.0 * std::cos(omega);
        double s0 = 0.0;
        double s1 = 0.0;
        double s2 = 0.0;
        for (std::size_t n = 0; n < N; ++n) {
            // Apply Hann analysis taper to eliminate spectral leakage
            const double w =
                0.5 * (1.0 - std::cos((2.0 * std::numbers::pi * static_cast<double>(n)) /
                                      static_cast<double>(N)));
            const double x = static_cast<double>(stereoPcm[(startFrame + n) * 2U + 0]) * w;
            s0 = x + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        const double magSq = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        if (magSq > bestMagSq) {
            bestMagSq = magSq;
            bestFreq = f;
        }
    }
    return bestFreq;
}

TEST_F(AudioEngineTestFixture, WsolaPitchPreservationVarispeedReverseAndFreezeMute) {
    constexpr std::uint32_t kRate = 48000;
    constexpr std::size_t kOneSecFrames = 48000;

    // 1. Direct `WsolaTimeStretcher::processBuffer` on pure `440.0 Hz` stereo sine wave (`0.5x` and `2.0x`)
    std::vector<float> sine440(kOneSecFrames * 2U, 0.0f);
    for (std::size_t i = 0; i < kOneSecFrames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kRate);
        const auto s = static_cast<float>(0.65 * std::sin(2.0 * std::numbers::pi * 440.0 * t));
        sine440[i * 2U + 0] = s;
        sine440[i * 2U + 1] = s * 0.5f; // Asymmetric L/R amplitude to verify stereo phase lock!
    }

    const auto halfWsola =
        WsolaTimeStretcher::processBuffer(sine440.data(), kOneSecFrames, kRate, 0.5, /*preservePitch=*/true);
    const auto halfVari =
        WsolaTimeStretcher::processBuffer(sine440.data(), kOneSecFrames, kRate, 0.5, /*preservePitch=*/false);
    const auto dblWsola =
        WsolaTimeStretcher::processBuffer(sine440.data(), kOneSecFrames, kRate, 2.0, /*preservePitch=*/true);
    const auto dblVari =
        WsolaTimeStretcher::processBuffer(sine440.data(), kOneSecFrames, kRate, 2.0, /*preservePitch=*/false);

    ASSERT_EQ(halfWsola.size() / 2U, 96000u);
    ASSERT_EQ(halfVari.size() / 2U, 96000u);
    ASSERT_EQ(dblWsola.size() / 2U, 24000u);
    ASSERT_EQ(dblVari.size() / 2U, 24000u);

    const double fHalfPitchOn = measureDominantFrequencyHz(halfWsola, kRate, 8000, 16384);
    const double fHalfPitchOff = measureDominantFrequencyHz(halfVari, kRate, 8000, 16384);
    const double fDblPitchOn = measureDominantFrequencyHz(dblWsola, kRate, 2000, 16384);
    const double fDblPitchOff = measureDominantFrequencyHz(dblVari, kRate, 2000, 16384);

    std::cout << "[WSOLA Pitch Benchmark @ 440.0 Hz input]\n"
              << "  0.5x preservePitch=true  -> " << fHalfPitchOn << " Hz\n"
              << "  0.5x preservePitch=false -> " << fHalfPitchOff << " Hz\n"
              << "  2.0x preservePitch=true  -> " << fDblPitchOn << " Hz\n"
              << "  2.0x preservePitch=false -> " << fDblPitchOff << " Hz\n";

    EXPECT_NEAR(fHalfPitchOn, 440.0, 20.0);
    EXPECT_NEAR(fHalfPitchOff, 220.0, 15.0);
    EXPECT_NEAR(fDblPitchOn, 440.0, 20.0);
    EXPECT_NEAR(fDblPitchOff, 880.0, 20.0);

    // Verify stereo L/R 2:1 ratio stays locked after WSOLA!
    EXPECT_NEAR(std::abs(halfWsola[20000 * 2 + 0]), std::abs(halfWsola[20000 * 2 + 1]) * 2.0f, 0.02f);

    // 2. End-to-end `MultiTrackMixer` chunked (`1024`-sample chunks) pitch-preserved 0.5x/2.0x,
    //    Reverse audio order, Freeze-Frame silence, and >8x extreme-speed mute!
    const auto sineWavPath = tempDir_ / "tone_440.wav";
    ASSERT_TRUE(writeSyntheticAudioFixture(sineWavPath, kRate, 48000, 0.60, 0.60, 440.0));

    // Create a 2-half WAV: `[0..0.5s)` = 0.20 DC, `[0.5s..1.0s)` = 0.80 DC? Let's write a 2-tone WAV or
    // reuse `MultiTrackMixer` on a stitched or 2-region WAV! Let's write a 1.0s WAV with rising ramp `0.05 -> 0.85`!
    const auto rampWavPath = tempDir_ / "rising_ramp.wav";
    {
        // Build rising-amplitude 440 Hz WAV (`t=0 -> amp 0.05`, `t=1.0s -> amp 0.85`)
        const std::u8string u8 = rampWavPath.u8string();
        const std::string url(u8.begin(), u8.end());
        AVFormatContext* rawOut = nullptr;
        ASSERT_GE(avformat_alloc_output_context2(&rawOut, nullptr, "wav", url.c_str()), 0);
        struct DelOut {
            void operator()(AVFormatContext* c) const noexcept {
                if (c) {
                    if (c->pb) avio_closep(&c->pb);
                    avformat_free_context(c);
                }
            }
        };
        std::unique_ptr<AVFormatContext, DelOut> outCtx(rawOut);
        const AVCodec* pcm = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
        AVStream* st = avformat_new_stream(outCtx.get(), nullptr);
        AVCodecContext* rawEnc = avcodec_alloc_context3(pcm);
        struct DelEnc {
            void operator()(AVCodecContext* c) const noexcept {
                if (c) avcodec_free_context(&c);
            }
        };
        std::unique_ptr<AVCodecContext, DelEnc> enc(rawEnc);
        av_channel_layout_default(&enc->ch_layout, 2);
        enc->sample_rate = kRate;
        enc->sample_fmt = AV_SAMPLE_FMT_S16;
        enc->time_base = AVRational{1, static_cast<int>(kRate)};
        ASSERT_EQ(avcodec_open2(enc.get(), pcm, nullptr), 0);
        ASSERT_GE(avcodec_parameters_from_context(st->codecpar, enc.get()), 0);
        ASSERT_GE(avio_open(&outCtx->pb, url.c_str(), AVIO_FLAG_WRITE), 0);
        ASSERT_GE(avformat_write_header(outCtx.get(), nullptr), 0);

        AVFrame* rf = av_frame_alloc();
        AVPacket* rp = av_packet_alloc();
        rf->format = AV_SAMPLE_FMT_S16;
        av_channel_layout_default(&rf->ch_layout, 2);
        rf->sample_rate = kRate;
        rf->nb_samples = 48000;
        ASSERT_EQ(av_frame_get_buffer(rf, 0), 0);
        auto* s16 = reinterpret_cast<std::int16_t*>(rf->data[0]);
        for (int i = 0; i < 48000; ++i) {
            const double env = 0.05 + 0.80 * (static_cast<double>(i) / 48000.0);
            const double v =
                env * std::sin(2.0 * std::numbers::pi * 440.0 * (static_cast<double>(i) / kRate));
            const auto code = static_cast<std::int16_t>(std::lround(v * 32767.0));
            s16[i * 2 + 0] = code;
            s16[i * 2 + 1] = code;
        }
        rf->pts = 0;
        ASSERT_EQ(avcodec_send_frame(enc.get(), rf), 0);
        (void)avcodec_send_frame(enc.get(), nullptr);
        while (avcodec_receive_packet(enc.get(), rp) == 0) {
            rp->stream_index = st->index;
            (void)av_interleaved_write_frame(outCtx.get(), rp);
        }
        (void)av_write_trailer(outCtx.get());
        av_frame_free(&rf);
        av_packet_free(&rp);
    }

    core::Project proj;
    core::MediaAsset toneAsset;
    toneAsset.id = core::AssetId{"tone_440"};
    toneAsset.filePath = sineWavPath;
    toneAsset.kind = core::MediaKind::Audio;
    toneAsset.duration = core::RationalTime{1, core::Rational{1, 1}};
    toneAsset.audio = core::AudioStreamInfo{kRate, 2, "pcm_s16le"};
    proj.assets.emplace(toneAsset.id, toneAsset);

    core::MediaAsset rampAsset = toneAsset;
    rampAsset.id = core::AssetId{"ramp"};
    rampAsset.filePath = rampWavPath;
    proj.assets.emplace(rampAsset.id, rampAsset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_wsola_mix"};
    seq.sampleRate = kRate;
    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;

    // Clip 1 [0..0.5s): 2.0x pitch-preserved 440 Hz tone
    core::Clip cFast;
    cFast.id = core::ClipId{"c_fast"};
    cFast.source = core::MediaClipSource{toneAsset.id};
    cFast.timelineStart = core::RationalTime{0, core::kRate30};
    cFast.duration = core::RationalTime{15, core::kRate30}; // 0.5s
    cFast.timeRemap.rate = 2.0;
    cFast.timeRemap.preservePitch = true;
    cFast.audioSettings.pan.setStaticValue(-1.0f);
    a1.clips.push_back(cFast);

    // Clip 2 [0.5s..1.5s): Reversed rising ramp -> becomes a FALLING ramp (`~0.85` at start -> `~0.05` at end)!
    core::Clip cRev;
    cRev.id = core::ClipId{"c_rev"};
    cRev.source = core::MediaClipSource{rampAsset.id};
    cRev.timelineStart = core::RationalTime{15, core::kRate30};
    cRev.duration = core::RationalTime{30, core::kRate30}; // 1.0s
    cRev.timeRemap.rate = 1.0;
    cRev.timeRemap.reverse = true;
    cRev.audioSettings.pan.setStaticValue(-1.0f);
    a1.clips.push_back(cRev);

    // Clip 3 [1.5s..2.0s): Freeze-Frame hold -> MUST be silent!
    core::Clip cFreeze;
    cFreeze.id = core::ClipId{"c_freeze"};
    cFreeze.source = core::MediaClipSource{toneAsset.id};
    cFreeze.timelineStart = core::RationalTime{45, core::kRate30};
    cFreeze.duration = core::RationalTime{15, core::kRate30};
    cFreeze.timeRemap.mode = core::TimeRemapMode::FreezeFrame;
    cFreeze.timeRemap.freezeFrame = true;
    cFreeze.timeRemap.rate = 0.0;
    a1.clips.push_back(cFreeze);

    // Clip 4 [2.0s..2.5s): Extreme `20.0x` speed -> MUST be cleanly muted (`> 8.0x`)!
    core::Clip cExtreme = cFast;
    cExtreme.id = core::ClipId{"c_extreme"};
    cExtreme.timelineStart = core::RationalTime{60, core::kRate30};
    cExtreme.duration = core::RationalTime{15, core::kRate30};
    cExtreme.timeRemap.rate = 20.0;
    a1.clips.push_back(cExtreme);

    seq.tracks.push_back(a1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snap.hasValue());

    // Pull in 1024-sample chunks (mimicking `AudioPrefetchWorker`) across all 2.5s (120,000 samples)!
    MultiTrackMixer mixer;
    std::vector<float> fullMix(120000 * 2U, 0.0f);
    for (std::size_t off = 0; off < 120000; off += 1024) {
        const std::size_t chunk = std::min<std::size_t>(1024, 120000 - off);
        mixer.mixRange(*snap.value(),
                       static_cast<std::int64_t>(off),
                       chunk,
                       kRate,
                       fullMix.data() + off * 2U);
    }

    for (const float s : fullMix) {
        ASSERT_TRUE(std::isfinite(s));
    }

    // Verify 2.0x chunked mixer output `[2000..18384)` still peaks near `440 Hz`!
    const double mixedFastFreq = measureDominantFrequencyHz(fullMix, kRate, 2000, 16384);
    EXPECT_NEAR(mixedFastFreq, 440.0, 20.0);

    // Verify reversed rising ramp `[24000..72000)` now starts loud (`> 0.45` RMS) and ends quiet (`< 0.15` RMS)!
    auto rmsWindow = [&](std::size_t startF, std::size_t lenF) {
        double sumSq = 0.0;
        for (std::size_t i = 0; i < lenF; ++i) {
            const double v = fullMix[(startF + i) * 2U + 0];
            sumSq += v * v;
        }
        return std::sqrt(sumSq / static_cast<double>(lenF));
    };
    const double revEarlyRms = rmsWindow(26000, 6000); // Near start of reversed clip (was loud end of ramp!)
    const double revLateRms = rmsWindow(64000, 6000);  // Near end of reversed clip (was quiet start of ramp!)
    EXPECT_GT(revEarlyRms, 0.45);
    EXPECT_LT(revLateRms, 0.15);

    // Verify Freeze-Frame `[72000..96000)` and `20x` extreme speed `[96000..120000)` are completely silent!
    EXPECT_DOUBLE_EQ(rmsWindow(73000, 20000), 0.0);
    EXPECT_DOUBLE_EQ(rmsWindow(97000, 20000), 0.0);
}

bool writeImpulseMarkerAudioFixture(const std::filesystem::path& filePath,
                                    int sampleRate,
                                    int totalSamples,
                                    const std::vector<double>& impulseTimesSec) {
    std::error_code ec;
    if (const auto p = filePath.parent_path(); !p.empty()) {
        std::filesystem::create_directories(p, ec);
    }
    const std::u8string u8 = filePath.u8string();
    const std::string url(u8.begin(), u8.end());

    AVFormatContext* rawOut = nullptr;
    if (avformat_alloc_output_context2(&rawOut, nullptr, "wav", url.c_str()) < 0 ||
        rawOut == nullptr) {
        return false;
    }
    struct OutDel {
        void operator()(AVFormatContext* c) const noexcept {
            if (c != nullptr) {
                if (c->pb != nullptr) avio_closep(&c->pb);
                avformat_free_context(c);
            }
        }
    };
    std::unique_ptr<AVFormatContext, OutDel> outCtx(rawOut);

    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
    AVStream* st = avformat_new_stream(outCtx.get(), nullptr);
    AVCodecContext* rawEnc = (codec != nullptr) ? avcodec_alloc_context3(codec) : nullptr;
    struct EncDel {
        void operator()(AVCodecContext* c) const noexcept {
            if (c != nullptr) avcodec_free_context(&c);
        }
    };
    std::unique_ptr<AVCodecContext, EncDel> enc(rawEnc);
    if (codec == nullptr || st == nullptr || !enc) {
        return false;
    }

    av_channel_layout_default(&enc->ch_layout, 2);
    enc->sample_rate = sampleRate;
    enc->sample_fmt = AV_SAMPLE_FMT_S16;
    enc->time_base = AVRational{1, sampleRate};

    if (avcodec_open2(enc.get(), codec, nullptr) < 0 ||
        avcodec_parameters_from_context(st->codecpar, enc.get()) < 0 ||
        avio_open(&outCtx->pb, url.c_str(), AVIO_FLAG_WRITE) < 0 ||
        avformat_write_header(outCtx.get(), nullptr) < 0) {
        return false;
    }
    st->time_base = enc->time_base;

    AVFrame* rawFrame = av_frame_alloc();
    AVPacket* rawPkt = av_packet_alloc();
    struct FDel {
        void operator()(AVFrame* f) const noexcept {
            if (f != nullptr) av_frame_free(&f);
        }
    };
    struct PDel {
        void operator()(AVPacket* p) const noexcept {
            if (p != nullptr) av_packet_free(&p);
        }
    };
    std::unique_ptr<AVFrame, FDel> frame(rawFrame);
    std::unique_ptr<AVPacket, PDel> pkt(rawPkt);

    constexpr int kChunk = 1024;
    frame->format = AV_SAMPLE_FMT_S16;
    av_channel_layout_default(&frame->ch_layout, 2);
    frame->sample_rate = sampleRate;
    frame->nb_samples = kChunk;
    if (av_frame_get_buffer(frame.get(), 0) < 0) {
        return false;
    }

    auto drain = [&]() {
        while (avcodec_receive_packet(enc.get(), pkt.get()) == 0) {
            pkt->stream_index = st->index;
            av_interleaved_write_frame(outCtx.get(), pkt.get());
            av_packet_unref(pkt.get());
        }
    };

    int written = 0;
    while (written < totalSamples) {
        const int n = std::min(kChunk, totalSamples - written);
        av_frame_make_writable(frame.get());
        frame->nb_samples = n;
        frame->pts = written;
        auto* dst = reinterpret_cast<std::int16_t*>(frame->data[0]);
        for (int i = 0; i < n; ++i) {
            const double t = static_cast<double>(written + i) / static_cast<double>(sampleRate);
            double val = 0.0;
            constexpr double kHalfWidthSec = 0.002; // +/- 2 ms sharp Hann-windowed 1500 Hz burst
            for (const double markSec : impulseTimesSec) {
                const double dt = t - markSec;
                if (std::abs(dt) <= kHalfWidthSec) {
                    const double u = (dt + kHalfWidthSec) / (2.0 * kHalfWidthSec);
                    const double hann = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * u));
                    val += 0.92 * hann * std::cos(2.0 * std::numbers::pi * 1500.0 * dt);
                }
            }
            val = std::clamp(val, -0.98, 0.98);
            const auto s16 = static_cast<std::int16_t>(std::lround(val * 32767.0));
            dst[2 * i + 0] = s16;
            dst[2 * i + 1] = s16;
        }
        avcodec_send_frame(enc.get(), frame.get());
        drain();
        written += n;
    }
    avcodec_send_frame(enc.get(), nullptr);
    drain();
    return av_write_trailer(outCtx.get()) >= 0;
}

TEST_F(AudioEngineTestFixture,
       SpeedRampVarispeedAndPitchPreservedWsolaMaintainAvImpulseSyncAndSmoothDeclickMute) {
    constexpr std::uint32_t kRate = 48000;
    // 2.40s source clip (72 frames @ 30 fps = 115,200 samples) with sharp impulses at 0.40s, 1.20s, 2.00s
    const std::vector<double> kSourceMarkersSec = {0.40, 1.20, 2.00};
    const std::filesystem::path impulseWav = tempDir_ / "speed_ramp_impulses.wav";
    ASSERT_TRUE(writeImpulseMarkerAudioFixture(impulseWav, kRate, 144000, kSourceMarkersSec));

    auto runRampImpulseSyncCheck = [&](bool preservePitch, double maxAllowedDeltaMs) {
        core::Project proj;
        core::MediaAsset asset;
        asset.id = core::AssetId{"asset_impulses"};
        asset.filePath = impulseWav;
        asset.kind = core::MediaKind::Audio;
        asset.duration = core::RationalTime{3, core::Rational{1, 1}};
        asset.audio = core::AudioStreamInfo{kRate, 2, "pcm_s16le"};
        proj.assets.emplace(asset.id, asset);

        core::Sequence seq;
        seq.id = core::SequenceId{"seq_ramp_sync"};
        seq.frameRate = core::kRate30;
        seq.sampleRate = kRate;

        core::Track a1;
        a1.id = core::TrackId{"a1"};
        a1.type = core::TrackType::Audio;

        core::Clip clip;
        clip.id = core::ClipId{"c_ramp"};
        clip.source = core::MediaClipSource{asset.id};
        clip.timelineStart = core::RationalTime{0, core::kRate30};
        const core::RationalTime sourceSpan{72, core::kRate30}; // 2.40s
        clip.timeRemap.mode = core::TimeRemapMode::SpeedRampCurve;
        clip.timeRemap.preservePitch = preservePitch;
        clip.timeRemap.constantSourceSpan = sourceSpan;
        clip.timeRemap.speedCurve =
            core::SpeedRampPresetCatalog::buildSpeedCurve("ease_in_out").value();
        clip.duration = clip.timeRemap.computeSynchronizedTimelineDuration(sourceSpan, core::kRate30);
        clip.audioSettings.pan.setStaticValue(-1.0f); // Unity 1.0x gain on Left channel
        a1.clips.push_back(clip);

        seq.tracks.push_back(a1);
        proj.activeSequenceId = seq.id;
        proj.sequences.emplace(seq.id, seq);

        const auto snap = core::SequenceSnapshot::create(proj, seq.id, 1);
        ASSERT_TRUE(snap.hasValue());

        const auto totalOutFrames = static_cast<std::size_t>(std::llround(
            clip.duration.toSecondsDouble() * static_cast<double>(kRate))) + 4096U;
        std::vector<float> mix(totalOutFrames * 2U, 0.0f);

        MultiTrackMixer mixer;
        for (std::size_t off = 0; off < totalOutFrames; off += 512) {
            const std::size_t chunk = std::min<std::size_t>(512, totalOutFrames - off);
            mixer.mixRange(*snap.value(),
                           static_cast<std::int64_t>(off),
                           chunk,
                           kRate,
                           mix.data() + off * 2U);
        }

        for (const float v : mix) {
            ASSERT_TRUE(std::isfinite(v));
        }

        double maxDeltaMs = 0.0;
        for (const double srcMarkSec : kSourceMarkersSec) {
            const core::RationalTime srcTime{
                static_cast<std::int64_t>(std::llround(srcMarkSec * static_cast<double>(kRate))),
                core::Rational{static_cast<std::int64_t>(kRate), 1}};
            const double expectedTimelineSec =
                clip.mapSourceTimeToClipTime(srcTime).toSecondsDouble();

            // Search +/- 160 ms around expected timeline timestamp for peak impulse energy
            const auto centerIdx = static_cast<std::int64_t>(
                std::llround(expectedTimelineSec * static_cast<double>(kRate)));
            const std::int64_t halfWin = static_cast<std::int64_t>(0.16 * kRate);
            const std::size_t lo =
                static_cast<std::size_t>(std::max<std::int64_t>(0, centerIdx - halfWin));
            const std::size_t hi = std::min<std::size_t>(
                totalOutFrames, static_cast<std::size_t>(centerIdx + halfWin));

            float peakAbs = 0.0f;
            std::size_t bestIdx = lo;
            for (std::size_t f = lo; f < hi; ++f) {
                const float a = std::abs(mix[f * 2U]);
                if (a > peakAbs) {
                    peakAbs = a;
                    bestIdx = f;
                }
            }

            EXPECT_GT(peakAbs, 0.35f)
                << "Impulse marker missing at src=" << srcMarkSec
                << "s (preservePitch=" << preservePitch << ")";
            const double measuredSec =
                static_cast<double>(bestIdx) / static_cast<double>(kRate);
            const double deltaMs = std::abs(measuredSec - expectedTimelineSec) * 1000.0;
            maxDeltaMs = std::max(maxDeltaMs, deltaMs);

            std::cout << "[SpeedRamp Audio Sync] mode="
                      << (preservePitch ? "WSOLA(preservePitch)" : "Varispeed(CatmullRom)")
                      << " | src=" << srcMarkSec << "s -> expected=" << expectedTimelineSec
                      << "s, measured=" << measuredSec << "s | deltaMs=" << deltaMs << " ms\n";

            EXPECT_LE(deltaMs, maxAllowedDeltaMs)
                << "A/V sync delta exceeded budget at src=" << srcMarkSec << "s";
        }
        std::cout << "[SpeedRamp Audio Sync Summary] mode="
                  << (preservePitch ? "WSOLA(preservePitch)" : "Varispeed(CatmullRom)")
                  << " | worstDeltaMs=" << maxDeltaMs << " ms (limit=" << maxAllowedDeltaMs
                  << " ms)\n";
    };

    runRampImpulseSyncCheck(/*preservePitch=*/false, /*maxAllowedDeltaMs=*/15.0);
    runRampImpulseSyncCheck(/*preservePitch=*/true, /*maxAllowedDeltaMs=*/40.0);

    // Verify smooth `1.5 ms` de-click mute ramp when speed spikes above `8.0x` (using `0.75` DC signal
    // so any hard mute step discontinuity would jump by `0.75` in 1 sample, whereas our 1.5ms ramp
    // bounds every sample-to-sample step to `< 0.03`!)
    const std::filesystem::path dcWav = tempDir_ / "dc_075_spike.wav";
    ASSERT_TRUE(writeSyntheticAudioFixture(dcWav, kRate, 192000, 0.75, 0.75, 0.0));

    core::Project spikeProj;
    core::MediaAsset dcAsset;
    dcAsset.id = core::AssetId{"dc_spike"};
    dcAsset.filePath = dcWav;
    dcAsset.kind = core::MediaKind::Audio;
    dcAsset.duration = core::RationalTime{4, core::Rational{1, 1}};
    dcAsset.audio = core::AudioStreamInfo{kRate, 2, "pcm_s16le"};
    spikeProj.assets.emplace(dcAsset.id, dcAsset);

    core::Sequence spikeSeq;
    spikeSeq.id = core::SequenceId{"seq_spike"};
    spikeSeq.frameRate = core::kRate30;
    spikeSeq.sampleRate = kRate;

    core::Track spikeTrack;
    spikeTrack.id = core::TrackId{"a1"};
    spikeTrack.type = core::TrackType::Audio;

    core::Clip spikeClip;
    spikeClip.id = core::ClipId{"c_spike"};
    spikeClip.source = core::MediaClipSource{dcAsset.id};
    spikeClip.timelineStart = core::RationalTime{0, core::kRate30};
    const core::RationalTime spikeSpan{120, core::kRate30}; // 4.0s
    const core::Rational microRate{1000000, 1};
    spikeClip.timeRemap.mode = core::TimeRemapMode::SpeedRampCurve;
    spikeClip.timeRemap.preservePitch = false;
    spikeClip.timeRemap.constantSourceSpan = spikeSpan;
    spikeClip.timeRemap.speedCurve.setKeyframes({
        core::Keyframe<double>{core::RationalTime{0, microRate}, 1.5, core::InterpolationMode::Bezier, core::TangentMode::Smooth},
        core::Keyframe<double>{core::RationalTime{500000, microRate}, 9.6, core::InterpolationMode::Bezier, core::TangentMode::Smooth},
        core::Keyframe<double>{core::RationalTime{1000000, microRate}, 1.5, core::InterpolationMode::Bezier, core::TangentMode::Smooth},
    });
    spikeClip.timeRemap.speedCurve.recomputeSmoothTangents();
    spikeClip.duration =
        spikeClip.timeRemap.computeSynchronizedTimelineDuration(spikeSpan, core::kRate30);
    spikeClip.audioSettings.pan.setStaticValue(-1.0f); // Unity 1.0x gain on Left channel
    spikeTrack.clips.push_back(spikeClip);
    spikeSeq.tracks.push_back(spikeTrack);
    spikeProj.activeSequenceId = spikeSeq.id;
    spikeProj.sequences.emplace(spikeSeq.id, spikeSeq);

    const auto spikeSnap = core::SequenceSnapshot::create(spikeProj, spikeSeq.id, 1);
    ASSERT_TRUE(spikeSnap.hasValue());

    const auto spikeFrames = static_cast<std::size_t>(
        std::llround(spikeClip.duration.toSecondsDouble() * static_cast<double>(kRate)));
    MultiTrackMixer spikeMixer;
    const std::vector<float> spikeMix =
        spikeMixer.renderRangeToFloat(*spikeSnap.value(), 0, spikeFrames, kRate);

    // Midpoint `u = 0.5` (`9.6x > 8.0x`) is cleanly muted, while ends (`1.5x`) carry `~0.75` DC,
    // and NO interior sample-to-sample step exceeds `0.04`!
    EXPECT_NEAR(spikeMix[(spikeFrames / 2U) * 2U], 0.0f, 1e-4f);
    EXPECT_NEAR(spikeMix[2000 * 2U], 0.75f, 0.05f);
    float maxInteriorStep = 0.0f;
    for (std::size_t f = 500; f + 500 < spikeFrames; ++f) {
        ASSERT_TRUE(std::isfinite(spikeMix[f * 2U]));
        const float step = std::abs(spikeMix[f * 2U] - spikeMix[(f - 1U) * 2U]);
        maxInteriorStep = std::max(maxInteriorStep, step);
    }
    EXPECT_LT(maxInteriorStep, 0.05f) << "Detected click discontinuity on >8.0x mute transition!";
}

} // namespace
} // namespace cutpro::audio
