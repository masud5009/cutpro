#pragma once

#include <cutpro/audio/dsp/level_meter.h>
#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace cutpro::audio {

using AudioMediaPathResolver =
    std::function<std::filesystem::path(const core::MediaAsset& asset)>;

// Deterministic multi-track stereo float32 audio mixer, real-time DSP rack & offline bounce engine.
// - Evaluates immutable `SequenceSnapshot` timelines (including nested `SequenceClipSource` DAGs).
// - Per-track pre-allocated DSP chain: `SpectralDenoiser -> 5-band BiquadEQ -> DynamicsCompressor ->
//   BrickwallLimiter -> Fader/Balance -> LevelMeter (Peak/RMS/LUFS/GR)`.
// - Master bus pre-allocated DSP chain: `SpectralDenoiser -> 5-band BiquadEQ -> DynamicsCompressor ->
//   Master Fader/Balance -> BrickwallLimiter -> Master LevelMeter (Peak/RMS/ITU-R BS.1770-4 LUFS/GR)`.
// - Exposes lock-free `readMasterMeter()` / `readTrackMeter()` snapshots safe for UI polling.
class MultiTrackMixer {
public:
    // Clips are panned with constant power, so one in the centre plays this much below its file
    static constexpr float kCentrePanDb = -3.0103f;

    explicit MultiTrackMixer(std::size_t maxCachedDecoders = 12,
                             AudioMediaPathResolver pathResolver = {});
    ~MultiTrackMixer();

    MultiTrackMixer(const MultiTrackMixer&) = delete;
    MultiTrackMixer& operator=(const MultiTrackMixer&) = delete;

    // Mixes `frameCount` stereo frames starting at `startSample` (at `sampleRate`) into
    // caller-provided `outInterleavedStereo` (`frameCount * 2` floats).
    void mixRange(const core::SequenceSnapshot& snapshot,
                  std::int64_t startSample,
                  std::size_t frameCount,
                  std::uint32_t sampleRate,
                  float* outInterleavedStereo);

    // Offline bounce helper returning interleaved stereo float32 samples for `[startSample, startSample + frameCount)`.
    [[nodiscard]] std::vector<float> renderRangeToFloat(const core::SequenceSnapshot& snapshot,
                                                        std::int64_t startSample,
                                                        std::size_t frameCount,
                                                        std::uint32_t sampleRate);

    // Lock-free meter readouts (wait-free atomic loads; safe to call from UI thread at 30 Hz).
    [[nodiscard]] BusMeterSnapshot readMasterMeter() const noexcept;
    [[nodiscard]] BusMeterSnapshot readTrackMeter(std::string_view trackId) const noexcept;
    void resetAllMeters() noexcept;
    void resetClipAndHoldIndicators() noexcept;

    void clearDecoderCache();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::audio
