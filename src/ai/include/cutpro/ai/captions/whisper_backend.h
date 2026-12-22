#pragma once

#include <cutpro/ai/runtime/ephemeral_model_manager.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace cutpro::ai {

struct RawWhisperToken {
    std::string text;      // UTF-8 token piece (or byte-level BPE fragment before reassembly)
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;
    float probability = 1.0f;
    bool startsSegment = false;
};

struct TranscriptionOptions {
    std::string language = "auto"; // "auto", "en", "bn", "hi", etc.
    bool translateToEnglish = false;
    int maxThreads = 0;            // 0 = auto bounded hardware_concurrency
    bool useGpuIfSupported = false;
};

using TranscriptionProgressFn = std::function<void(double progress01)>;

// Abstract speech-to-text backend interface enabling deterministic mock testing in `ctest`
// alongside the production `WhisperCppBackend`.
class ITranscriptionBackend {
public:
    virtual ~ITranscriptionBackend() = default;

    [[nodiscard]] virtual core::Result<std::vector<RawWhisperToken>> transcribe(
        const std::filesystem::path& modelPath,
        std::span<const float> monoPcm16k,
        const TranscriptionOptions& options,
        EphemeralModelManager& modelManager,
        TranscriptionProgressFn onProgress = {},
        std::stop_token stopToken = {}) = 0;
};

// Production `whisper.cpp` (`1.8.6`, MIT) backend:
// - Acquires `whisper_context*` ephemerally via `EphemeralModelManager::acquireWhisperContext`
//   and releases it immediately when `transcribe()` returns.
// - Wires `abort_callback` directly to `std::stop_token` for responsive mid-inference cancellation.
// - Reassembles byte-level BPE token fragments so multi-byte UTF-8 scripts (Bangla, Indic, Emoji)
//   never split mid-codepoint.
class WhisperCppBackend final : public ITranscriptionBackend {
public:
    WhisperCppBackend() = default;
    ~WhisperCppBackend() override = default;

    [[nodiscard]] core::Result<std::vector<RawWhisperToken>> transcribe(
        const std::filesystem::path& modelPath,
        std::span<const float> monoPcm16k,
        const TranscriptionOptions& options,
        EphemeralModelManager& modelManager,
        TranscriptionProgressFn onProgress = {},
        std::stop_token stopToken = {}) override;
};

} // namespace cutpro::ai
