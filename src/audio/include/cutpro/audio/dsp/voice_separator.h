#pragma once

#include <cutpro/audio/dsp/fft.h>
#include <cutpro/core/model/audio_model.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::audio {

// Splits a mix into vocals and background with a spectral mask; no model file is needed.
// - In a stereo mix, lead vocals sit in the centre: both channels carry them with equal level and
//   phase. Bins that match that, inside the voice range, count as vocals.
// - A mono or near-mono recording has no such cue. There the mask keeps sound that changes from
//   moment to moment, as speech does, and drops steady sound such as hum, fans and held chords.
// The two halves add up to the original at full strength. Results on dense mixes are approximate:
// other centred sounds in the voice range stay with the vocals.
class VoiceSeparator {
public:
    static constexpr std::size_t kFftSize = 2048;
    static constexpr std::size_t kHopSize = 512;
    static constexpr std::size_t kLatencyFrames = kFftSize;

    VoiceSeparator();

    void reset() noexcept;
    // Processes interleaved stereo in place, delayed by `kLatencyFrames`. Does not allocate.
    void processBlock(float* interleavedStereo,
                      std::size_t frameCount,
                      const core::StemSettings& settings,
                      std::uint32_t sampleRate) noexcept;

private:
    static constexpr std::size_t kBins = kFftSize / 2U + 1U;

    void processHop(const core::StemSettings& settings, std::uint32_t sampleRate) noexcept;

    Fft fft_{kFftSize};
    std::vector<float> window_;
    std::vector<float> inL_, inR_;   // Last `kFftSize` input frames
    std::vector<float> outL_, outR_; // Overlap-add output, `kFftSize` frames ahead
    std::vector<float> re_, im_;     // Left in the real part, right in the imaginary part
    std::vector<float> power_, centre_, mask_, steadyPower_;
    std::size_t hopFill_ = 0;
    float sidePower_ = 0.0f;
    float midPower_ = 0.0f;
    bool started_ = false;
};

} // namespace cutpro::audio
