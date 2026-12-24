#include "library/synth.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::audio::synth {

namespace {

constexpr std::size_t kTable = 2048;
constexpr double kTau = 2.0 * std::numbers::pi;

using Table = std::array<float, kTable + 1U>;

[[nodiscard]] Table makeTable(Timbre timbre) {
    std::array<double, 24> partials{}; // Level of each harmonic, 1-based
    for (std::size_t h = 1; h < partials.size(); ++h) {
        const auto n = static_cast<double>(h);
        switch (timbre) {
            case Timbre::Sine: partials[h] = h == 1U ? 1.0 : 0.0; break;
            case Timbre::Soft: partials[h] = h <= 8U ? 1.0 / (n * n) : 0.0; break;
            case Timbre::Saw: partials[h] = 1.0 / n; break;
            case Timbre::Square: partials[h] = h % 2U == 1U ? 1.0 / n : 0.0; break;
            case Timbre::Keys:
                partials[h] = h == 1U ? 1.0 : h == 2U ? 0.35 : h == 3U ? 0.2 : h == 4U ? 0.28 : h == 7U ? 0.08 : 0.0;
                break;
            case Timbre::Organ:
                partials[h] = h == 1U ? 1.0 : h == 2U ? 0.7 : h == 3U ? 0.45 : h == 4U ? 0.3 : h == 8U ? 0.15 : 0.0;
                break;
            case Timbre::Bell:
                partials[h] = h == 1U ? 1.0 : h == 3U ? 0.5 : h == 5U ? 0.35 : h == 9U ? 0.25 : h == 13U ? 0.15 : 0.0;
                break;
            case Timbre::Count: break;
        }
    }
    Table t{};
    double peak = 0.0;
    std::array<double, kTable> raw{};
    for (std::size_t i = 0; i < kTable; ++i) {
        for (std::size_t h = 1; h < partials.size(); ++h) {
            raw[i] += partials[h] * std::sin(kTau * static_cast<double>(h * i) / kTable);
        }
        peak = std::max(peak, std::abs(raw[i]));
    }
    for (std::size_t i = 0; i <= kTable; ++i) {
        t[i] = static_cast<float>(raw[i % kTable] / peak);
    }
    return t;
}

[[nodiscard]] const Table& table(Timbre timbre) {
    static const auto kTables = [] {
        std::array<Table, static_cast<std::size_t>(Timbre::Count)> all{};
        for (std::size_t i = 0; i < all.size(); ++i) {
            all[i] = makeTable(static_cast<Timbre>(i));
        }
        return all;
    }();
    return kTables[static_cast<std::size_t>(timbre)];
}

[[nodiscard]] float lookUp(const Table& t, double phase) noexcept {
    const double at = phase * kTable;
    const auto i = static_cast<std::size_t>(at);
    const auto f = static_cast<float>(at - static_cast<double>(i));
    return t[i] + f * (t[i + 1U] - t[i]);
}

} // namespace

StateFilter::Out StateFilter::run(float x, float hz, float damping) noexcept {
    const float f = 2.0f * std::sin(std::numbers::pi_v<float> *
                                    std::min(hz, 9000.0f) / static_cast<float>(kRate));
    low += f * band;
    const float high = x - low - damping * band;
    band += f * high;
    return {low, band, high};
}

Canvas::Canvas(double seconds, bool wrap)
    : samples(static_cast<std::size_t>(std::llround(seconds * kRate)) * 2U), wraps(wrap) {}

void Canvas::add(std::int64_t frame, float left, float right) noexcept {
    const auto n = static_cast<std::int64_t>(frames());
    if (wraps) {
        frame %= n;
        if (frame < 0) {
            frame += n;
        }
    } else if (frame < 0 || frame >= n) {
        return;
    }
    samples[static_cast<std::size_t>(frame) * 2U] += left;
    samples[static_cast<std::size_t>(frame) * 2U + 1U] += right;
}

double noteHz(int midi) noexcept {
    return 440.0 * std::exp2((midi - 69) / 12.0);
}

void playNote(Canvas& out, double start, double length, double hz, const Voice& v) {
    const Table& rich = table(v.timbre);
    const Table& plain = table(Timbre::Sine);
    const auto first = std::llround(start * kRate);
    const auto total = std::llround((length + v.release) * kRate);
    const double stepA = hz * std::exp2(-v.detune / 2400.0) / kRate;
    const double stepB = hz * std::exp2(v.detune / 2400.0) / kRate;
    // Overtones above hearing range would fold back, so high notes are played plainer
    const float limit = static_cast<float>(std::clamp(1.6 - hz / 1300.0, 0.0, 1.0));
    double a = 0.0;
    double b = 0.37;
    for (std::int64_t i = 0; i < total; ++i) {
        const double t = static_cast<double>(i) / kRate;
        double env = std::min(1.0, t / v.attack);
        if (v.decay > 0.0) {
            env *= std::exp(-t / v.decay);
        }
        if (t > length) {
            env *= std::max(0.0, 1.0 - (t - length) / v.release);
        }
        const float open =
            limit * v.bright *
            (v.darken > 0.0 ? static_cast<float>(0.15 + 0.85 * std::exp(-t / v.darken)) : 1.0f);
        const float oscA = lookUp(plain, a) + open * (lookUp(rich, a) - lookUp(plain, a));
        const float oscB = lookUp(plain, b) + open * (lookUp(rich, b) - lookUp(plain, b));
        const float amp = v.level * static_cast<float>(env) * 0.5f;
        const float mid = (oscA + oscB) * amp;
        const float side = (oscA - oscB) * amp * v.spread;
        out.add(first + i, (mid + side) * (1.0f - std::max(0.0f, v.pan)),
                (mid - side) * (1.0f + std::min(0.0f, v.pan)));
        a += stepA;
        a -= std::floor(a);
        b += stepB;
        b -= std::floor(b);
    }
}

void playDrum(Canvas& out, double start, Drum drum, float level, float pan) {
    const auto first = std::llround(start * kRate);
    Noise noise(static_cast<std::uint32_t>(drum) + 17U);
    StateFilter filter;
    double length = 0.3;
    switch (drum) {
        case Drum::Kick:
        case Drum::SoftKick: length = 0.45; break;
        case Drum::Hat:
        case Drum::Rim:
        case Drum::Shaker: length = 0.1; break;
        case Drum::OpenHat: length = 0.35; break;
        case Drum::Tom: length = 0.5; break;
        case Drum::Crash: length = 1.8; break;
        default: break;
    }
    const auto total = std::llround(length * kRate);
    double phase = 0.0;
    for (std::int64_t i = 0; i < total; ++i) {
        const double t = static_cast<double>(i) / kRate;
        const float n = noise.next();
        float x = 0.0f;
        const auto env = [t](double decay) { return static_cast<float>(std::exp(-t / decay)); };
        const auto sweep = [&](double from, double to, double decay) {
            phase += (to + (from - to) * std::exp(-t / decay)) / kRate;
            return static_cast<float>(std::sin(kTau * phase));
        };
        switch (drum) {
            case Drum::Kick: x = sweep(170.0, 48.0, 0.035) * env(0.16) * 1.1f + 0.25f * n * env(0.003); break;
            case Drum::SoftKick: x = sweep(110.0, 45.0, 0.03) * env(0.14); break;
            case Drum::Snare:
                x = 0.45f * sweep(260.0, 185.0, 0.02) * env(0.07) +
                    0.75f * filter.run(n, 1800.0f, 0.9f).high * env(0.09);
                break;
            case Drum::Clap: {
                const double burst = t < 0.03 ? std::fmod(t, 0.01) : t - 0.03;
                x = 1.6f * filter.run(n, 1500.0f, 0.5f).band *
                    static_cast<float>(std::exp(-burst / (t < 0.03 ? 0.004 : 0.07)));
                break;
            }
            case Drum::Rim: x = sweep(1700.0, 1650.0, 0.01) * env(0.012) + 0.3f * n * env(0.004); break;
            case Drum::Hat: x = 0.5f * filter.run(n, 8000.0f, 0.7f).high * env(0.022); break;
            case Drum::OpenHat: x = 0.45f * filter.run(n, 7500.0f, 0.7f).high * env(0.11); break;
            case Drum::Shaker:
                x = 0.45f * filter.run(n, 6000.0f, 0.8f).high *
                    static_cast<float>(std::sin(std::min(1.0, t / 0.07) * std::numbers::pi));
                break;
            case Drum::Tom: x = sweep(190.0, 95.0, 0.06) * env(0.16) + 0.06f * n * env(0.03); break;
            case Drum::Crash: x = 0.4f * filter.run(n, 5000.0f, 0.9f).high * env(0.5); break;
        }
        x *= level * static_cast<float>(std::min(1.0, static_cast<double>(total - i) / 240.0));
        out.add(first + i, x * (1.0f - std::max(0.0f, pan)), x * (1.0f + std::min(0.0f, pan)));
    }
}

void addReverb(Canvas& canvas, float amount, float seconds) {
    constexpr std::array<std::size_t, 6> kCombs{1557, 1617, 1741, 1867, 1973, 2111};
    constexpr std::array<std::size_t, 2> kAllPass{556, 225};
    const std::size_t n = canvas.frames();
    if (n == 0U) {
        return;
    }
    std::vector<float> wet(canvas.samples.size());
    for (std::size_t c = 0; c < 2U; ++c) {
        std::vector<float> sum(n);
        for (const std::size_t base : kCombs) {
            const std::size_t delay = base + c * 31U;
            const float feedback =
                std::pow(0.001f, static_cast<float>(delay) / (static_cast<float>(kRate) * seconds));
            std::vector<float> line(delay);
            float damp = 0.0f;
            // A wrapping canvas is run twice: the first pass fills the tails the second starts with
            for (int pass = canvas.wraps ? 0 : 1; pass < 2; ++pass) {
                for (std::size_t i = 0; i < n; ++i) {
                    float& cell = line[(i + static_cast<std::size_t>(pass) * n) % delay];
                    damp += 0.45f * (cell - damp);
                    const float y = cell;
                    cell = canvas.samples[i * 2U + c] + feedback * damp;
                    if (pass == 1) {
                        sum[i] += y;
                    }
                }
            }
        }
        for (const std::size_t delay : kAllPass) {
            std::vector<float> line(delay);
            for (int pass = canvas.wraps ? 0 : 1; pass < 2; ++pass) {
                std::vector<float> in = sum;
                for (std::size_t i = 0; i < n; ++i) {
                    float& cell = line[(i + static_cast<std::size_t>(pass) * n) % delay];
                    const float held = cell;
                    cell = in[i] + 0.5f * held;
                    if (pass == 1) {
                        sum[i] = held - 0.5f * cell;
                    }
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            wet[i * 2U + c] = sum[i] / static_cast<float>(kCombs.size());
        }
    }
    for (std::size_t i = 0; i < wet.size(); ++i) {
        canvas.samples[i] += amount * wet[i];
    }
}

void addDelay(Canvas& canvas, double seconds, float feedback, float amount) {
    const std::vector<float> dry = canvas.samples;
    const auto step = std::llround(seconds * kRate);
    float level = amount;
    for (int tap = 1; level > 0.01f && tap <= 12; ++tap, level *= feedback) {
        for (std::size_t i = 0; i < dry.size() / 2U; ++i) {
            // Swapped sides, so repeats bounce between the speakers
            const bool swap = tap % 2 == 1;
            const float l = dry[i * 2U + (swap ? 1U : 0U)] * level;
            const float r = dry[i * 2U + (swap ? 0U : 1U)] * level;
            canvas.add(static_cast<std::int64_t>(i) + step * tap, l, r);
        }
    }
}

void finish(Canvas& canvas, float peak, float drive) {
    float highest = 1e-6f;
    for (const float s : canvas.samples) {
        highest = std::max(highest, std::abs(s));
    }
    const float scale = drive / highest;
    const float top = std::tanh(drive);
    for (float& s : canvas.samples) {
        s = peak * std::tanh(s * scale) / top;
    }
    if (!canvas.wraps) { // No click at either end
        const std::size_t n = canvas.frames();
        const std::size_t edge = std::min<std::size_t>(n / 2U, 96U);
        for (std::size_t i = 0; i < edge; ++i) {
            const float g = static_cast<float>(i) / static_cast<float>(edge);
            for (std::size_t c = 0; c < 2U; ++c) {
                canvas.samples[i * 2U + c] *= g;
                canvas.samples[(n - 1U - i) * 2U + c] *= g;
            }
        }
    }
}

} // namespace cutpro::audio::synth
