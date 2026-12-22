#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/export/presets/export_preset_registry.h>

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
};

struct ExportResult {
    std::filesystem::path outputPath;
    std::string videoEncoderName;
    std::string audioEncoderName;
    std::uint64_t encodedVideoFrames = 0;
    std::uint64_t encodedAudioSamples = 0;
    double elapsedMs = 0.0;
    bool bypassedProxies = true;
};

using ExportProgressCallback = std::function<void(const ExportProgress&)>;
using ExportCompletionCallback = std::function<void(core::Result<ExportResult>)>;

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
        std::stop_token stopToken = {});

    // Asynchronous background export on a dedicated `std::jthread`.
    bool startAsync(std::shared_ptr<const core::SequenceSnapshot> snapshot,
                    ExportSettings settings,
                    ExportProgressCallback onProgress,
                    ExportCompletionCallback onComplete);

    void cancel() noexcept;
    void wait();
    [[nodiscard]] bool isRunning() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

private:
    std::atomic<bool> running_{false};
    std::jthread worker_;
};

} // namespace cutpro::export_engine
