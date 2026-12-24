#pragma once

#include <cutpro/audio/dsp/fft.h>
#include <cutpro/core/model/media_asset.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace cutpro::audio {

// Finds the beats of a piece of music: note onsets from the change in the spectrum, the tempo from
// how regularly they repeat, then the sequence of beats that best follows both. One steady tempo
// with small drift is assumed. Input is stereo at `core::BeatGrid::kSampleRate`.
class BeatDetector {
public:
    BeatDetector();

    void addFrames(const float* interleavedStereo, std::size_t frameCount);

    // Empty when no regular beat was found, as in speech or silence.
    [[nodiscard]] std::optional<core::BeatGrid> finish() const;

private:
    static constexpr std::size_t kFftSize = 1024;
    static constexpr std::size_t kHop = 512;
    static constexpr std::size_t kBands = 24;

    void analyzeFrame();

    Fft fft_{kFftSize};
    std::vector<float> window_;
    std::vector<float> input_;
    std::vector<float> re_, im_;
    std::vector<std::size_t> bandEdges_;
    std::vector<float> previousBands_;
    std::size_t filled_ = 0;
    std::vector<float> onsets_; // One value per hop
};

} // namespace cutpro::audio
