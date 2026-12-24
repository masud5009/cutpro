#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::audio {

// Changes pitch without changing length. A read head runs through a short delay line at the pitch
// ratio; when it gets too close to or too far from the write head it jumps by whole waveform
// periods, found by correlation, with a crossfade. Stereo is kept in phase.
class PitchShifter {
public:
    static constexpr float kMaxSemitones = 24.0f;

    PitchShifter();

    void reset() noexcept;
    void configure(float semitones, std::uint32_t sampleRate) noexcept;

    // Average delay at the current setting. 0 when the pitch is unchanged.
    [[nodiscard]] std::size_t latencyFrames() const noexcept;

    // Processes interleaved stereo in place. Does not allocate.
    void processBlock(float* interleavedStereo, std::size_t frameCount) noexcept;

private:
    static constexpr std::size_t kCapacity = 16384; // Frames, power of two

    [[nodiscard]] float sampleAt(double position, std::size_t channel) const noexcept;
    [[nodiscard]] double bestJump(double from, int direction) const noexcept;

    std::vector<float> line_; // Interleaved stereo ring
    std::int64_t written_ = 0;
    double readPos_ = 0.0;
    double fadePos_ = 0.0; // Outgoing read head during a crossfade
    int fadeLeft_ = 0;
    double ratio_ = 1.0;
    float semitones_ = 0.0f;
    // Low-pass against aliasing when shifting up
    float smooth_ = 1.0f;
    float lowL_ = 0.0f;
    float lowR_ = 0.0f;
};

} // namespace cutpro::audio
