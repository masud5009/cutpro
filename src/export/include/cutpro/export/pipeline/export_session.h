#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/presets/export_settings.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>

namespace cutpro::export_engine {

enum class ExportPhase : std::uint8_t {
    Initializing = 0,
    Encoding = 1,
    Finalizing = 2,
    Completed = 3,
    Cancelled = 4,
    Failed = 5,
};

struct ExportProgress {
    ExportPhase phase = ExportPhase::Initializing;
    double progress01 = 0.0;
    std::uint64_t currentFrame = 0;
    std::uint64_t totalFrames = 0;
    double elapsedSeconds = 0.0;
    int attempt = 1; // Above 1 while a file that came out too large is made again
};

struct ExportResult {
    std::filesystem::path outputPath;
    std::string videoEncoderName;
    std::string audioEncoderName;
    std::uint64_t encodedVideoFrames = 0;
    std::uint64_t encodedAudioSamples = 0;
    double elapsedMs = 0.0;
    bool bypassedProxies = true;
    std::uint64_t fileBytes = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t videoBitrateBps = 0; // Asked of the encoder
    bool withinMaxFileBytes = true;
};

using ExportProgressCallback = std::function<void(const ExportProgress&)>;
using ExportCompletionCallback = std::function<void(core::Result<ExportResult>)>;

struct ExportRuntimeHooks {
    // Returns true during active timeline playback so background encoding slows down.
    std::function<bool()> shouldThrottle;
    // Optional override for available disk bytes (used in deterministic unit tests).
    std::function<std::optional<std::uint64_t>(const std::filesystem::path&)> queryAvailableBytes;
    int throttleSleepMs = 20;
};

// Headless off-UI-thread export session combining:
// - `MediaSourceResolver` (`ResolveMode::Export` — strictly bypassing proxy files per Rule 3)
// - `DecoderPool` + bounded `FrameCache` + `RenderGraphCompiler` + offscreen `QRhi` `Compositor`
// - Bounded-RAM chunked offline audio bounce via `MultiTrackMixer` + `swresample` + `AVAudioFifo`
// - LGPL/OS hardware & software encoding (`HwSwEncoderSelector`) + interleaved muxing (`+faststart`)
// - Atomic sibling `.tmp.<id>` output publishing so target files are never left half-written.
class ExportSession {
public:
    ExportSession() = default;
    ~ExportSession();

    ExportSession(const ExportSession&) = delete;
    ExportSession& operator=(const ExportSession&) = delete;

    // Synchronous export execution (safe to run directly in tests or worker threads).
    [[nodiscard]] static core::Result<ExportResult> run(
        const core::SequenceSnapshot& snapshot,
        const ExportSettings& settings,
        const ExportProgressCallback& onProgress = {},
        std::stop_token stopToken = {},
        const ExportRuntimeHooks& hooks = {});

    // Asynchronous background export on a dedicated `std::jthread`.
    bool startAsync(std::shared_ptr<const core::SequenceSnapshot> snapshot,
                    ExportSettings settings,
                    ExportProgressCallback onProgress,
                    ExportCompletionCallback onComplete,
                    ExportRuntimeHooks hooks = {});

    void cancel() noexcept;
    void wait();
    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    [[nodiscard]] static core::Result<ExportResult> runOnce(
        const core::SequenceSnapshot& snapshot,
        const ExportSettings& settings,
        const ExportProgressCallback& onProgress,
        std::stop_token stopToken,
        const ExportRuntimeHooks& hooks,
        std::uint64_t* tooLargeBytes);

    std::atomic<bool> running_{false};
    std::jthread worker_;
};

} // namespace cutpro::export_engine
