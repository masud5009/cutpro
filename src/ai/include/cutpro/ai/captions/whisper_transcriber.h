#pragma once

#include <cutpro/ai/captions/audio_extractor_16k.h>
#include <cutpro/ai/captions/whisper_backend.h>
#include <cutpro/ai/captions/word_level_aligner.h>
#include <cutpro/ai/runtime/ephemeral_model_manager.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::ai {

enum class TranscribePhase : std::uint8_t {
    ExtractingAudio = 0,
    Transcribing = 1,
    AligningWords = 2,
    Completed = 3,
};

struct TranscribeProgress {
    TranscribePhase phase = TranscribePhase::ExtractingAudio;
    double overallProgress01 = 0.0;
};

struct TranscribeJobRequest {
    std::filesystem::path modelPath;
    TranscriptionOptions options{};
    CaptionSegmentationConfig segmentation{};

    // Source mode A: transcribe a `SequenceSnapshot` (optional sub-range; defaults to full timeline)
    std::shared_ptr<const core::SequenceSnapshot> sequenceSnapshot;
    std::optional<core::TimeRange> sequenceRange;
    audio::AudioMediaPathResolver mediaPathResolver;

    // Source mode B: transcribe a standalone media file range directly
    std::filesystem::path directMediaFilePath;
    std::optional<core::TimeRange> directMediaSourceRange;
    core::RationalTime directTimelineOffset{0, core::Rational{1000, 1}};
};

struct TranscribeJobResult {
    std::vector<core::TimedCaptionCue> cues;
    std::size_t extractedMono16kSamples = 0;
};

// High-level off-UI-thread Auto Captions orchestrator (`AudioExtractor16k` -> ephemeral
// `ITranscriptionBackend` -> `WordLevelAligner` -> immediate RAM release).
class WhisperTranscriber {
public:
    using ProgressCallback = std::function<void(const TranscribeProgress&)>;
    using CompletionCallback = std::function<void(core::Result<TranscribeJobResult>)>;

    explicit WhisperTranscriber(EphemeralModelManager& modelManager,
                                std::shared_ptr<ITranscriptionBackend> backend = nullptr);
    ~WhisperTranscriber();

    WhisperTranscriber(const WhisperTranscriber&) = delete;
    WhisperTranscriber& operator=(const WhisperTranscriber&) = delete;

    void setBackend(std::shared_ptr<ITranscriptionBackend> backend);

    // Synchronous execution (ideal for headless tests & background worker threads)
    [[nodiscard]] core::Result<TranscribeJobResult> run(
        const TranscribeJobRequest& request,
        ProgressCallback onProgress = {},
        std::stop_token stopToken = {});

    // Asynchronous execution on a dedicated `std::jthread` (never blocks UI thread)
    bool startAsync(TranscribeJobRequest request,
                    ProgressCallback onProgress,
                    CompletionCallback onComplete);

    void cancelAsync();
    void waitForIdle();
    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    EphemeralModelManager& modelManager_;
    std::shared_ptr<ITranscriptionBackend> backend_;
    std::atomic<bool> running_{false};
    std::jthread worker_;
};

} // namespace cutpro::ai
