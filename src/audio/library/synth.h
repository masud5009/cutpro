#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::audio::synth {

inline constexpr double kRate = 48000.0;

// Small deterministic noise source
class Noise {
public:
    explicit Noise(std::uint32_t seed) noexcept : state_(seed * 2654435761U + 1U) {}
    [[nodiscard]] float next() noexcept {
        state_ ^= state_ << 13U;
        state_ ^= state_ >> 17U;
        state_ ^= state_ << 5U;
        return static_cast<float>(state_) / 2147483648.0f - 1.0f;
    }

private:
    std::uint32_t state_;
};

// Two-pole filter with outputs for low, band and high
struct StateFilter {
    float low = 0.0f;
    float band = 0.0f;
    struct Out {
        float low, band, high;
    };
    [[nodiscard]] Out run(float x, float hz, float damping) noexcept;
};

enum class Timbre : std::uint8_t { Sine, Soft, Saw, Square, Keys, Organ, Bell, Count };

// Interleaved stereo canvas. Music canvases wrap, so tails run into the start of the loop.
struct Canvas {
    std::vector<float> samples;
    bool wraps = false;

    explicit Canvas(double seconds, bool wrap = false);
    [[nodiscard]] std::size_t frames() const noexcept { return samples.size() / 2U; }
    void add(std::int64_t frame, float left, float right) noexcept;
};

struct Voice {
    Timbre timbre = Timbre::Soft;
    double attack = 0.005;  // Seconds
    double decay = 0.3;     // Time to fall to about a third; 0 holds the level
    double release = 0.08;
    double detune = 0.0;    // Cents between the two stacked oscillators
    float bright = 1.0f;    // How much of the timbre's overtones the note starts with
    double darken = 0.25;   // Seconds for them to fade towards a sine
    float level = 0.3f;
    float pan = 0.0f;       // [-1 .. 1]
    float spread = 0.0f;    // Stereo width of the two oscillators
};

[[nodiscard]] double noteHz(int midi) noexcept;
void playNote(Canvas& out, double start, double length, double hz, const Voice& voice);

enum class Drum : std::uint8_t { Kick, SoftKick, Snare, Clap, Rim, Hat, OpenHat, Shaker, Tom, Crash };
void playDrum(Canvas& out, double start, Drum drum, float level, float pan = 0.0f);

// Adds a room to everything on the canvas.
void addReverb(Canvas& canvas, float amount, float seconds);
void addDelay(Canvas& canvas, double seconds, float feedback, float amount);

// Brings the canvas to a peak of `peak` with soft limiting of `drive`.
void finish(Canvas& canvas, float peak, float drive);

} // namespace cutpro::audio::synth
