#pragma once

#include <cutpro/core/model/audio_model.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

// Normalized Direct Form I / II biquad transfer-function coefficients (`a0 == 1.0`):
//   H(z) = (b0 + b1 * z^-1 + b2 * z^-2) / (1 + a1 * z^-1 + a2 * z^-2)
struct BiquadCoefficients {
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
    bool isIdentity = true;
};

// Returns true when `band` acts as a non-identity filter stage.
[[nodiscard]] bool isEqBandActive(const ParametricEqBand& band) noexcept;

// Computes exact RBJ Audio EQ Cookbook biquad coefficients for `band` at `sampleRate`.
[[nodiscard]] BiquadCoefficients computeRbjBiquadCoefficients(const ParametricEqBand& band,
                                                              double sampleRate) noexcept;

// Evaluates exact analytical magnitude response `20 * log10(|H(e^{j*w})|)` in dB for a single band.
[[nodiscard]] double computeBiquadMagnitudeDb(const BiquadCoefficients& coeffs,
                                              double freqHz,
                                              double sampleRate) noexcept;

[[nodiscard]] double computeEqBandMagnitudeDb(const ParametricEqBand& band,
                                              double freqHz,
                                              double sampleRate) noexcept;

// Evaluates cascaded magnitude response (in dB) across all active bands of a parametric EQ.
[[nodiscard]] double computeEqMagnitudeResponseDb(std::span<const ParametricEqBand> bands,
                                                  bool eqEnabled,
                                                  double freqHz,
                                                  double sampleRate = 48000.0) noexcept;

[[nodiscard]] double computeEqMagnitudeResponseDb(const AudioChannelStrip& strip,
                                                  double freqHz,
                                                  double sampleRate = 48000.0) noexcept;

// Samples `sampleCount` logarithmically spaced points across `[minFreqHz, maxFreqHz]` in dB.
[[nodiscard]] std::vector<float> sampleEqResponseCurveDb(const AudioChannelStrip& strip,
                                                         std::size_t sampleCount = 96,
                                                         double sampleRate = 48000.0,
                                                         double minFreqHz = 20.0,
                                                         double maxFreqHz = 20000.0);

// Returns a standard 5-band parametric EQ layout (`80Hz HPF [off]`, `120Hz LowShelf`, `650Hz Peak`,
// `3.2kHz Peak`, `10kHz HighShelf`) whose initial response is exact `0.0 dB` flat pass-through.
[[nodiscard]] std::vector<ParametricEqBand> makeDefaultFiveBandEq();

// Ensures `strip.eqBands` has exactly 5 bands (padding missing bands with defaults or truncating).
void ensureFiveBandEq(AudioChannelStrip& strip);

// Fast-path check: returns true if `strip` has any active non-trivial DSP (Denoise, EQ, Compressor, or Limiter).
[[nodiscard]] bool hasActiveChannelStripDsp(const AudioChannelStrip& strip) noexcept;

struct AudioStripPresetSpec {
    std::string id;
    std::string displayName;
    std::string description;
};

class AudioChannelStripPresetCatalog {
public:
    [[nodiscard]] static const std::vector<AudioStripPresetSpec>& builtInPresets();
    [[nodiscard]] static std::optional<AudioChannelStrip> buildPreset(
        std::string_view presetId,
        const AudioChannelStrip* preserveFaderPanFrom = nullptr);
};

} // namespace cutpro::core
