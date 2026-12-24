#include <cutpro/ai/captions/whisper_backend.h>

#include <cutpro/ai/captions/word_level_aligner.h>

#pragma warning(push, 0)
#include <whisper.h>
#pragma warning(pop)

#include <algorithm>
#include <cstring>
#include <thread>

namespace cutpro::ai {

namespace {

struct WhisperCallbackContext {
    std::stop_token stopToken;
    TranscriptionProgressFn onProgress;
};

bool whisperAbortCallback(void* userData) {
    if (userData == nullptr) {
        return false;
    }
    const auto* cb = static_cast<const WhisperCallbackContext*>(userData);
    return cb->stopToken.stop_requested();
}

void whisperProgressCallback(whisper_context*,
                             whisper_state*,
                             int progressPercent,
                             void* userData) {
    if (userData == nullptr) {
        return;
    }
    const auto* cb = static_cast<const WhisperCallbackContext*>(userData);
    if (cb->onProgress) {
        cb->onProgress(std::clamp(static_cast<double>(progressPercent) / 100.0, 0.0, 1.0));
    }
}

} // namespace

core::Result<std::vector<RawWhisperToken>> WhisperCppBackend::transcribe(
    const std::filesystem::path& modelPath,
    std::span<const float> monoPcm16k,
    const TranscriptionOptions& options,
    EphemeralModelManager& modelManager,
    TranscriptionProgressFn onProgress,
    std::stop_token stopToken) {
    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Transcription cancelled before model load");
    }
    if (monoPcm16k.empty()) {
        return std::vector<RawWhisperToken>{};
    }

    // Ephemeral RAII load: `ctxLease` automatically calls `whisper_free` on scope exit!
    auto ctxLeaseRes =
        modelManager.acquireWhisperContext(modelPath, options.useGpuIfSupported);
    if (!ctxLeaseRes) {
        return core::Err(ctxLeaseRes.error().code, ctxLeaseRes.error().message);
    }
    EphemeralModelManager::WhisperContextLease ctxLease = std::move(ctxLeaseRes.value());
    whisper_context* ctx = ctxLease.get();

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Transcription cancelled after model load");
    }

    whisper_full_params wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    const unsigned int hwThreads = std::max(1U, std::thread::hardware_concurrency());
    const int autoThreads = static_cast<int>(std::clamp(hwThreads > 1U ? hwThreads - 1U : 1U, 1U, 8U));
    wparams.n_threads = (options.maxThreads > 0) ? options.maxThreads : autoThreads;
    wparams.translate = options.translateToEnglish;
    wparams.print_special = false;
    wparams.print_progress = false;
    wparams.print_realtime = false;
    wparams.print_timestamps = false;
    wparams.token_timestamps = true;
    wparams.suppress_nst = true; // No "[Music]" and note signs
    wparams.detect_language = false; // Keep false so `"auto"` both detects language AND transcribes

    const std::string lang = options.language.empty() ? std::string("auto") : options.language;
    wparams.language = lang.c_str();

    WhisperCallbackContext cbCtx{stopToken, std::move(onProgress)};
    wparams.abort_callback = whisperAbortCallback;
    wparams.abort_callback_user_data = &cbCtx;
    wparams.progress_callback = whisperProgressCallback;
    wparams.progress_callback_user_data = &cbCtx;

    const int rc = whisper_full(
        ctx, wparams, monoPcm16k.data(), static_cast<int>(monoPcm16k.size()));

    if (stopToken.stop_requested()) {
        return core::Err(core::ErrorCode::Cancelled, "Whisper transcription cancelled");
    }
    if (rc != 0) {
        return core::Err(core::ErrorCode::DecodeError,
                         "whisper_full inference failed with code " + std::to_string(rc));
    }

    const whisper_token eotToken = whisper_token_eot(ctx);
    const int segmentCount = whisper_full_n_segments(ctx);

    std::vector<RawWhisperToken> rawByteTokens;
    for (int i = 0; i < segmentCount; ++i) {
        const int tokenCount = whisper_full_n_tokens(ctx, i);
        bool firstTextTokenInSegment = true;

        for (int j = 0; j < tokenCount; ++j) {
            const whisper_token_data tdata = whisper_full_get_token_data(ctx, i, j);
            if (tdata.id >= eotToken) {
                continue; // Skip `[_BEG_]`, `[_TT_...]`, `<|...|>` control tokens
            }
            const char* piece = whisper_full_get_token_text(ctx, i, j);
            if (piece == nullptr || piece[0] == '\0') {
                continue;
            }

            rawByteTokens.push_back(RawWhisperToken{
                .text = std::string(piece),
                .startMs = static_cast<std::int64_t>(tdata.t0) * 10LL,
                .endMs = static_cast<std::int64_t>(tdata.t1) * 10LL,
                .probability = tdata.p,
                .startsSegment = firstTextTokenInSegment,
            });
            firstTextTokenInSegment = false;
        }
    }

    // Reassemble multi-byte UTF-8 BPE pieces (e.g. Bangla / Indic / Emoji) before returning
    // (and `ctxLease` frees `whisper_context*` immediately upon return!).
    return WordLevelAligner::reassembleValidUtf8Tokens(rawByteTokens);
}

} // namespace cutpro::ai
