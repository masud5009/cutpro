#include <cutpro/ai/captions/audio_extractor_16k.h>
#include <cutpro/ai/captions/whisper_backend.h>
#include <cutpro/ai/captions/whisper_transcriber.h>
#include <cutpro/ai/captions/word_level_aligner.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/model/project.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/media/probe/media_prober.h>

#include "../media/synthetic_media_builder.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace cutpro::ai {
namespace {

struct DummyWhisperHandle {
    int magic = 0x57485350;
};

class ScriptedMockTranscriptionBackend final : public ITranscriptionBackend {
public:
    enum class Behavior {
        Succeed,
        FailMidRun,
        BlockUntilCancelled,
    };

    explicit ScriptedMockTranscriptionBackend(Behavior behavior,
                                              std::vector<RawWhisperToken> scriptedTokens = {})
        : behavior_(behavior),
          scriptedTokens_(std::move(scriptedTokens)) {}

    core::Result<std::vector<RawWhisperToken>> transcribe(
        const std::filesystem::path&,
        std::span<const float> monoPcm16k,
        const TranscriptionOptions&,
        EphemeralModelManager& modelManager,
        TranscriptionProgressFn onProgress,
        std::stop_token stopToken) override {
        lastSampleCount.store(monoPcm16k.size(), std::memory_order_release);

        auto leaseRes = modelManager.acquireCustomModel<DummyWhisperHandle>(
            60ULL * 1024ULL * 1024ULL,
            []() -> core::Result<DummyWhisperHandle*> { return new DummyWhisperHandle{}; },
            [](DummyWhisperHandle* h) noexcept { delete h; });
        if (!leaseRes) {
            return core::Err(leaseRes.error().code, leaseRes.error().message);
        }

        sawLoadedInsideBackend.store(modelManager.isLoaded(), std::memory_order_release);
        sawLoadedBytesInsideBackend.store(modelManager.loadedBytes(), std::memory_order_release);

        if (onProgress) {
            onProgress(0.5);
        }

        if (behavior_ == Behavior::FailMidRun) {
            return core::Err(core::ErrorCode::DecodeError, "Simulated backend failure");
        }

        if (behavior_ == Behavior::BlockUntilCancelled) {
            enteredBlockingLoop.store(true, std::memory_order_release);
            const auto deadline =
                std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!stopToken.stop_requested() &&
                   std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (stopToken.stop_requested()) {
                return core::Err(core::ErrorCode::Cancelled, "Cancelled inside mock backend");
            }
        }

        return scriptedTokens_;
    }

    std::atomic<bool> sawLoadedInsideBackend{false};
    std::atomic<std::uint64_t> sawLoadedBytesInsideBackend{0};
    std::atomic<bool> enteredBlockingLoop{false};
    std::atomic<std::size_t> lastSampleCount{0};

private:
    Behavior behavior_;
    std::vector<RawWhisperToken> scriptedTokens_;
};

class WhisperCaptionsTest : public ::testing::Test {
protected:
    void SetUp() override {
        static std::atomic<std::uint64_t> sSeq{1};
        const auto tag = std::to_string(sSeq.fetch_add(1)) + "_" +
                         std::to_string(
                             std::chrono::steady_clock::now().time_since_epoch().count());
        tempDir_ = std::filesystem::temp_directory_path() / ("cutpro_step31_ai_" + tag);
        std::filesystem::create_directories(tempDir_);
    }

    void TearDown() override {
        std::error_code ec;
        std::filesystem::remove_all(tempDir_, ec);
    }

    std::filesystem::path createSynthetic48kStereoClip(const std::string& filename,
                                                       int durationSeconds = 2) {
        media::test::SyntheticVideoConfig cfg;
        cfg.width = 320;
        cfg.height = 180;
        cfg.timeBase = AVRational{1, 30};
        cfg.nominalFps = AVRational{30, 1};
        cfg.includeStereoAudio = true;
        cfg.audioSampleRate = 48000;
        cfg.totalAudioSamples = 48000 * durationSeconds;

        std::vector<media::test::SyntheticFrameSpec> frames;
        for (int i = 0; i < 30 * durationSeconds; ++i) {
            frames.push_back({i, 1, 90, 128, 128});
        }
        const auto p = tempDir_ / filename;
        EXPECT_TRUE(media::test::writeSyntheticFfv1Mkv(p, cfg, frames));
        return p;
    }

    std::filesystem::path tempDir_;
};

TEST_F(WhisperCaptionsTest, EphemeralModelManagerUnloadsImmediatelyOnSuccessFailureAndCancellation) {
    EphemeralModelManager manager(tempDir_ / "models" / "whisper");
    EXPECT_FALSE(manager.isLoaded());
    EXPECT_EQ(manager.loadedBytes(), 0u);
    EXPECT_EQ(EphemeralModelManager::builtInWhisperPresets().size(), 3u);

    const auto mediaPath = createSynthetic48kStereoClip("speech_fixture.mkv", 1);

    // 1. Normal completion: `false -> true (inside progress callback) -> false`
    {
        auto okBackend = std::make_shared<ScriptedMockTranscriptionBackend>(
            ScriptedMockTranscriptionBackend::Behavior::Succeed,
            std::vector<RawWhisperToken>{
                RawWhisperToken{" Hello", 0, 400, 0.98f, true},
                RawWhisperToken{" world", 420, 900, 0.96f, false},
            });
        WhisperTranscriber transcriber(manager, okBackend);

        bool observedLoadedDuringJob = false;
        TranscribeJobRequest req;
        req.directMediaFilePath = mediaPath;
        req.directMediaSourceRange = core::TimeRange{
            core::RationalTime{0, core::Rational{1, 1}},
            core::RationalTime{1, core::Rational{1, 1}},
        };

        const auto res = transcriber.run(req, [&](const TranscribeProgress& p) {
            if (p.phase == TranscribePhase::Transcribing && manager.isLoaded()) {
                observedLoadedDuringJob = true;
            }
        });
        ASSERT_TRUE(res.hasValue()) << res.error().message;
        EXPECT_TRUE(okBackend->sawLoadedInsideBackend.load());
        EXPECT_GT(okBackend->sawLoadedBytesInsideBackend.load(), 50ULL * 1024ULL * 1024ULL);
        EXPECT_TRUE(observedLoadedDuringJob);

        // Model MUST be unloaded the instant `run()` returns!
        EXPECT_FALSE(manager.isLoaded());
        EXPECT_EQ(manager.loadedBytes(), 0u);
        EXPECT_EQ(manager.totalLoadsCompleted(), 1u);
        EXPECT_EQ(manager.totalUnloadsCompleted(), 1u);
    }

    // 2. Backend failure: RAII lease still unloads immediately!
    {
        auto failBackend = std::make_shared<ScriptedMockTranscriptionBackend>(
            ScriptedMockTranscriptionBackend::Behavior::FailMidRun);
        WhisperTranscriber transcriber(manager, failBackend);

        TranscribeJobRequest req;
        req.directMediaFilePath = mediaPath;
        req.directMediaSourceRange = core::TimeRange{
            core::RationalTime{0, core::Rational{1, 1}},
            core::RationalTime{1, core::Rational{1, 1}},
        };

        const auto res = transcriber.run(req);
        EXPECT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, core::ErrorCode::DecodeError);
        EXPECT_FALSE(manager.isLoaded());
        EXPECT_EQ(manager.loadedBytes(), 0u);
        EXPECT_EQ(manager.totalLoadsCompleted(), 2u);
        EXPECT_EQ(manager.totalUnloadsCompleted(), 2u);
    }

    // 3. Responsive mid-job `std::stop_token` cancellation via `startAsync` / `cancelAsync`
    {
        auto slowBackend = std::make_shared<ScriptedMockTranscriptionBackend>(
            ScriptedMockTranscriptionBackend::Behavior::BlockUntilCancelled);
        WhisperTranscriber transcriber(manager, slowBackend);

        TranscribeJobRequest req;
        req.directMediaFilePath = mediaPath;
        req.directMediaSourceRange = core::TimeRange{
            core::RationalTime{0, core::Rational{1, 1}},
            core::RationalTime{1, core::Rational{1, 1}},
        };

        std::atomic<bool> done{false};
        core::ErrorCode finalErr = core::ErrorCode::None;

        ASSERT_TRUE(transcriber.startAsync(
            std::move(req),
            {},
            [&](core::Result<TranscribeJobResult> r) {
                if (!r) {
                    finalErr = r.error().code;
                }
                done.store(true, std::memory_order_release);
            }));

        // Wait until backend has loaded the model and entered inference
        const auto waitStart = std::chrono::steady_clock::now();
        while (!slowBackend->enteredBlockingLoop.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() - waitStart < std::chrono::seconds(3)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        EXPECT_TRUE(manager.isLoaded());

        const auto cancelStart = std::chrono::steady_clock::now();
        transcriber.cancelAsync();
        transcriber.waitForIdle();
        const auto cancelMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - cancelStart)
                                  .count();

        EXPECT_TRUE(done.load());
        EXPECT_EQ(finalErr, core::ErrorCode::Cancelled);
        EXPECT_LT(cancelMs, 300);
        EXPECT_FALSE(manager.isLoaded());
        EXPECT_EQ(manager.loadedBytes(), 0u);
        EXPECT_EQ(manager.totalLoadsCompleted(), 3u);
        EXPECT_EQ(manager.totalUnloadsCompleted(), 3u);
    }
}

TEST_F(WhisperCaptionsTest, Sequence16kExtractionBanglaBpeUtf8ReassemblyAndTimelineOffsetAlignment) {
    const auto avPath = createSynthetic48kStereoClip("bangla_clip.mkv", 2);
    const auto probed = media::MediaProber::probeFile(avPath, core::AssetId{"asset_bn"});
    ASSERT_TRUE(probed.hasValue()) << probed.error().message;

    core::Project proj;
    proj.assets.emplace(probed->asset.id, probed->asset);

    core::Sequence seq;
    seq.id = core::SequenceId{"seq_main"};
    seq.frameRate = core::kRate30;
    seq.sampleRate = 48000;

    core::Track a1;
    a1.id = core::TrackId{"a1"};
    a1.type = core::TrackType::Audio;

    // Place the 2.0s clip starting at timeline offset `5.0s` (frame 150 @ 30fps)!
    core::Clip clip;
    clip.id = core::ClipId{"c_speech"};
    clip.source = core::MediaClipSource{probed->asset.id};
    clip.timelineStart = core::RationalTime{150, core::kRate30}; // 5.0s
    clip.duration = core::RationalTime{60, core::kRate30};       // 2.0s
    a1.clips.push_back(clip);
    seq.tracks.push_back(a1);
    proj.activeSequenceId = seq.id;
    proj.sequences.emplace(seq.id, seq);

    const auto snapRes = core::SequenceSnapshot::create(proj, seq.id, 1);
    ASSERT_TRUE(snapRes.hasValue());

    // Verify `AudioExtractor16k::extractFromSequence` on the selected clip range `[5.0s, 7.0s)`:
    // 2.0s @ 16 kHz = ~32,000 mono float32 samples with clean sinusoidal RMS!
    const auto extractedRes = AudioExtractor16k::extractFromSequence(
        *snapRes.value(), clip.timelineRange());
    ASSERT_TRUE(extractedRes.hasValue()) << extractedRes.error().message;
    EXPECT_NEAR(static_cast<double>(extractedRes->samples.size()), 32000.0, 256.0);

    double energySum = 0.0;
    for (const float s : extractedRes->samples) {
        energySum += static_cast<double>(s) * static_cast<double>(s);
    }
    const double rms =
        std::sqrt(energySum / static_cast<double>(std::max<std::size_t>(1, extractedRes->samples.size())));
    EXPECT_GT(rms, 0.10);

    // Simulate Whisper byte-level BPE splitting 3-byte Bangla UTF-8 `"স্বাগতম"` (`E0 A6 B8 E0 A7 8D E0 A6 AC ...`)
    // mid-codepoint across consecutive tokens, followed by a 700ms pause and `"বন্ধু"`!
    const std::string banglaWelcome = reinterpret_cast<const char*>(u8"স্বাগতম");
    const std::string banglaFriend = reinterpret_cast<const char*>(u8"বন্ধু");
    ASSERT_GE(banglaWelcome.size(), 9u);

    std::vector<RawWhisperToken> splitBpeTokens = {
        RawWhisperToken{" " + banglaWelcome.substr(0, 2), 100, 220, 0.90f, true}, // Truncated 3-byte UTF-8!
        RawWhisperToken{banglaWelcome.substr(2, 3), 220, 340, 0.92f, false},      // Truncated again!
        RawWhisperToken{banglaWelcome.substr(5), 340, 500, 0.94f, false},         // Completes "স্বাগতম"!
        RawWhisperToken{" Cut", 520, 700, 0.99f, false},
        RawWhisperToken{"Pro", 700, 900, 0.99f, false},                           // Subword joins -> "CutPro"!
        // 700ms silence gap (> 450ms threshold) -> triggers Cue #2!
        RawWhisperToken{" " + banglaFriend, 1600, 1950, 0.95f, false},
    };

    EphemeralModelManager manager(tempDir_ / "models" / "whisper");
    auto mockBackend = std::make_shared<ScriptedMockTranscriptionBackend>(
        ScriptedMockTranscriptionBackend::Behavior::Succeed, splitBpeTokens);
    WhisperTranscriber transcriber(manager, mockBackend);

    TranscribeJobRequest req;
    req.sequenceSnapshot = snapRes.value();
    req.sequenceRange = clip.timelineRange();
    req.segmentation.timelineOffset = clip.timelineStart; // +5.0s

    const auto jobRes = transcriber.run(req);
    ASSERT_TRUE(jobRes.hasValue()) << jobRes.error().message;
    ASSERT_EQ(jobRes->cues.size(), 2u);

    // Cue 0: `"স্বাগতম CutPro"` starting at `5.0s + 0.1s = 5.1s`!
    EXPECT_EQ(jobRes->cues[0].text, banglaWelcome + " CutPro");
    EXPECT_NEAR(jobRes->cues[0].startTime.toSecondsDouble(), 5.10, 0.02);
    ASSERT_EQ(jobRes->cues[0].words.size(), 2u);
    EXPECT_EQ(jobRes->cues[0].words[0].text, banglaWelcome);
    EXPECT_EQ(jobRes->cues[0].words[1].text, "CutPro");

    // Cue 1: `"বন্ধু"` starting at `5.0s + 1.6s = 6.6s`!
    EXPECT_EQ(jobRes->cues[1].text, banglaFriend);
    EXPECT_NEAR(jobRes->cues[1].startTime.toSecondsDouble(), 6.60, 0.02);
}

TEST_F(WhisperCaptionsTest, RealWhisperCppBackendLinksCleanlyAndHandlesMissingOrInvalidModelFiles) {
    const std::string sysInfo = EphemeralModelManager::whisperSystemInfo();
    std::cout << "[WhisperCpp System Info] " << sysInfo << "\n";
    EXPECT_FALSE(sysInfo.empty());

    EphemeralModelManager manager(tempDir_ / "models" / "whisper");
    WhisperCppBackend realBackend;
    const std::vector<float> dummySamples(16000, 0.0f);

    // 1. Missing `.bin` file -> clean `ErrorCode::NotFound`, zero crash, zero leaked residency
    const auto missingRes = realBackend.transcribe(
        tempDir_ / "does_not_exist.bin", dummySamples, TranscriptionOptions{}, manager);
    EXPECT_FALSE(missingRes.hasValue());
    EXPECT_EQ(missingRes.error().code, core::ErrorCode::NotFound);
    EXPECT_FALSE(manager.isLoaded());
    EXPECT_EQ(manager.loadedBytes(), 0u);

    // 2. Corrupt non-GGML `.bin` file -> clean `ErrorCode::DecodeError`, zero crash, zero leaked residency
    const auto corruptBinPath = tempDir_ / "invalid_header.bin";
    {
        std::ofstream ofs(corruptBinPath, std::ios::binary);
        const std::string junk(512, 'X');
        ofs.write(junk.data(), static_cast<std::streamsize>(junk.size()));
    }
    const auto corruptRes =
        realBackend.transcribe(corruptBinPath, dummySamples, TranscriptionOptions{}, manager);
    EXPECT_FALSE(corruptRes.hasValue());
    EXPECT_EQ(corruptRes.error().code, core::ErrorCode::DecodeError);
    EXPECT_FALSE(manager.isLoaded());
    EXPECT_EQ(manager.loadedBytes(), 0u);
}

} // namespace
} // namespace cutpro::ai
