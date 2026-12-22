#pragma once

#include <cutpro/core/result.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

namespace cutpro::audio {

using AudioMediaPathResolver =
    std::function<std::filesystem::path(const core::MediaAsset& asset)>;

// Deterministic multi-track stereo float32 audio mixer & offline bounce engine.
// - Evaluates immutable `SequenceSnapshot` timelines (including nested `SequenceClipSource` DAGs).
// - Applies clip gain (keyframed `AnimatableProperty<float>`), equal-power pan (`-1..+1`),
//   linear fade-in / fade-out envelopes, clip mute, track mute & solo precedence, track/master
//   bus gain & balance, and constant-speed `TimeRemap` resampling.
// - Sanitizes `NaN`/`Inf` and applies transparent >0.95 soft limiting into `[-1.0, +1.0]`.
class MultiTrackMixer {
public:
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

    void clearDecoderCache();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::audio
