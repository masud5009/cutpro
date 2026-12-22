#include <cutpro/ai/captions/whisper_transcriber.h>

#include <algorithm>
#include <utility>

namespace cutpro::ai {

WhisperTranscriber::WhisperTranscriber(EphemeralModelManager& modelManager,
                                       std::shared_ptr<ITranscriptionBackend> backend)
    : modelManager_(modelManager),
      backend_(backend ? std::move(backend) : std::make_shared<WhisperCppBackend>()) {}

WhisperTranscriber::~WhisperTranscriber() {
    cancelAsync();
    waitForIdle();
}

void WhisperTranscriber::setBackend(std::shared_ptr<ITranscriptionBackend> backend) {
    backend_ = backend ? std::move(backend) : std::make_shared<WhisperCppBackend>();
}

core::Result<TranscribeJobResult> WhisperTranscriber::run(const TranscribeJobRequest& request,
                                                          ProgressCallback onProgress,
                                                          std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Auto Captions cancelled");
    }
    if (!backend_) {
        return core::Err(core::ErrorCode::InvalidState, "No transcription backend configured");
    }

    if (onProgress) {
        onProgress(TranscribeProgress{TranscribePhase::ExtractingAudio, 0.02});
    }

    core::Result<ExtractedMono16kAudio> extractedRes =
        core::Err(core::ErrorCode::InvalidArgument, "No audio source specified for transcription");

    if (request.sequenceSnapshot != nullptr) {
        extractedRes = AudioExtractor16k::extractFromSequence(
            *request.sequenceSnapshot,
            request.sequenceRange,
            request.mediaPathResolver,
            stopToken,
            [&](double p) {
                if (onProgress) {
                    onProgress(TranscribeProgress{
                        TranscribePhase::ExtractingAudio,
                        0.02 + 0.23 * std::clamp(p, 0.0, 1.0),
                    });
                }
            });
    } else if (!request.directMediaFilePath.empty()) {
        extractedRes = AudioExtractor16k::extractFromMediaFile(
            request.directMediaFilePath,
            request.directMediaSourceRange,
            request.directTimelineOffset,
            stopToken,
            [&](double p) {
                if (onProgress) {
                    onProgress(TranscribeProgress{
                        TranscribePhase::ExtractingAudio,
                        0.02 + 0.23 * std::clamp(p, 0.0, 1.0),
                    });
                }
            });
    }

    if (!extractedRes) {
        return core::Err(extractedRes.error().code, extractedRes.error().message);
    }
    const ExtractedMono16kAudio extracted = std::move(extractedRes.value());

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Auto Captions cancelled after extraction");
    }

    if (onProgress) {
        onProgress(TranscribeProgress{TranscribePhase::Transcribing, 0.26});
    }

    const auto tokensRes = backend_->transcribe(
        request.modelPath,
        extracted.samples,
        request.options,
        modelManager_,
        [&](double p) {
            if (onProgress) {
                onProgress(TranscribeProgress{
                    TranscribePhase::Transcribing,
                    0.26 + 0.69 * std::clamp(p, 0.0, 1.0),
                });
            }
        },
        stopToken);

    if (!tokensRes) {
        return core::Err(tokensRes.error().code, tokensRes.error().message);
    }

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Auto Captions cancelled before alignment");
    }

    if (onProgress) {
        onProgress(TranscribeProgress{TranscribePhase::AligningWords, 0.96});
    }

    CaptionSegmentationConfig segCfg = request.segmentation;
    if (request.sequenceSnapshot != nullptr && segCfg.timelineOffset.value() == 0) {
        segCfg.timelineOffset = extracted.timelineStartOffset;
    } else if (!request.directMediaFilePath.empty() && segCfg.timelineOffset.value() == 0) {
        segCfg.timelineOffset = extracted.timelineStartOffset;
    }

    TranscribeJobResult out;
    out.extractedMono16kSamples = extracted.samples.size();
    out.cues = WordLevelAligner::alignToCues(tokensRes.value(), segCfg);

    if (onProgress) {
        onProgress(TranscribeProgress{TranscribePhase::Completed, 1.0});
    }
    return out;
}

bool WhisperTranscriber::startAsync(TranscribeJobRequest request,
                                    ProgressCallback onProgress,
                                    CompletionCallback onComplete) {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return false;
    }

    if (worker_.joinable()) {
        worker_.join();
    }

    worker_ = std::jthread([this,
                            req = std::move(request),
                            progCb = std::move(onProgress),
                            doneCb = std::move(onComplete)](std::stop_token st) mutable {
        core::Result<TranscribeJobResult> res = run(req, std::move(progCb), std::move(st));
        running_.store(false, std::memory_order_release);
        if (doneCb) {
            doneCb(std::move(res));
        }
    });
    return true;
}

void WhisperTranscriber::cancelAsync() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

void WhisperTranscriber::waitForIdle() {
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

} // namespace cutpro::ai
