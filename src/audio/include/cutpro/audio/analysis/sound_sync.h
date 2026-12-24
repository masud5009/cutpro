#pragma once

#include <cutpro/audio/dsp/fft.h>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace cutpro::audio {

// How the loudness of four frequency ranges changes over time, 100 values a second each. It is
// about the same for every microphone in a room, however loud or clear its recording is.
class SoundPrint {
public:
    static constexpr std::size_t kSampleRate = 48000;
    static constexpr std::size_t kBands = 4;
    static constexpr double kStepSeconds = 0.01;
    static constexpr double kMaxSeconds = 3.0 * 3600.0; // Longer recordings are cut off here

    SoundPrint();

    // Interleaved stereo at `kSampleRate`
    void addFrames(const float* interleavedStereo, std::size_t frameCount);
    // Evens out the ranges. Call once, after the last frames.
    void finish();

    [[nodiscard]] std::size_t length() const noexcept { return changes_[0].size(); }
    [[nodiscard]] const std::vector<float>& band(std::size_t b) const noexcept { return changes_[b]; }
    // False for silence and recordings under a second
    [[nodiscard]] bool usable() const noexcept { return usable_; }

private:
    static constexpr std::size_t kFftSize = 1024;
    static constexpr std::size_t kHop = 480;

    void analyzeStep();

    Fft fft_{kFftSize};
    std::vector<float> window_;
    std::vector<float> input_;
    std::vector<float> re_, im_;
    std::size_t filled_ = 0;
    bool usable_ = false;
    std::array<std::vector<float>, kBands> changes_; // Levels until `finish`
};

struct SoundMatch {
    double startsAfterSeconds = 0.0; // When `other` started, counted from the start of `reference`
    double strength = 0.0;           // Peak over chance level; `kSureStrength` and up is a match
    static constexpr double kSureStrength = 7.0;
};

// Finds the shift at which both recordings hear the same thing. Empty when there is no clear one,
// as with recordings of different events.
[[nodiscard]] std::optional<SoundMatch> matchSoundPrints(const SoundPrint& reference, const SoundPrint& other);

// Start of every recording on a shared clock. The first usable one starts at 0, others may start
// before it. A recording is matched against all placed ones, so cameras that never ran at the same
// time are still lined up through a third. Empty for those that match nothing.
[[nodiscard]] std::vector<std::optional<double>> alignBySound(std::span<const SoundPrint> prints,
                                                              std::stop_token stop = {});

} // namespace cutpro::audio
