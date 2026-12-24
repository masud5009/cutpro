#include <cutpro/core/math/audio_dsp_math.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace cutpro::core {

bool isEqBandActive(const ParametricEqBand& band) noexcept {
    if (!band.enabled) {
        return false;
    }
    switch (band.type) {
        case EqFilterType::HighPass:
        case EqFilterType::LowPass:
            return true;
        case EqFilterType::LowShelf:
        case EqFilterType::Peaking:
        case EqFilterType::HighShelf:
            return std::isfinite(band.gainDb) && std::abs(band.gainDb) > 1e-4f;
    }
    return false;
}

BiquadCoefficients computeRbjBiquadCoefficients(const ParametricEqBand& band,
                                                double sampleRate) noexcept {
    BiquadCoefficients out{};
    if (!isEqBandActive(band) || !std::isfinite(sampleRate) || sampleRate < 1000.0) {
        return out;
    }

    const double nyquist = 0.495 * sampleRate;
    const double f0 = std::clamp(
        std::isfinite(band.frequencyHz) ? static_cast<double>(band.frequencyHz) : 1000.0,
        10.0,
        std::max(20.0, nyquist));
    const double q = std::clamp(
        std::isfinite(band.q) ? static_cast<double>(band.q) : 0.70710678, 0.10, 24.0);
    const double gainDb = std::clamp(
        std::isfinite(band.gainDb) ? static_cast<double>(band.gainDb) : 0.0, -30.0, 30.0);

    const double w0 = (2.0 * std::numbers::pi_v<double> * f0) / sampleRate;
    const double cosW0 = std::cos(w0);
    const double sinW0 = std::sin(w0);
    const double alpha = sinW0 / (2.0 * q);
    const double amp = std::pow(10.0, gainDb / 40.0);

    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;

    switch (band.type) {
        case EqFilterType::HighPass: {
            const double onePlusCos = 1.0 + cosW0;
            b0 = 0.5 * onePlusCos;
            b1 = -onePlusCos;
            b2 = 0.5 * onePlusCos;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha;
            break;
        }
        case EqFilterType::LowPass: {
            const double oneMinusCos = 1.0 - cosW0;
            b0 = 0.5 * oneMinusCos;
            b1 = oneMinusCos;
            b2 = 0.5 * oneMinusCos;
            a0 = 1.0 + alpha;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha;
            break;
        }
        case EqFilterType::Peaking: {
            b0 = 1.0 + alpha * amp;
            b1 = -2.0 * cosW0;
            b2 = 1.0 - alpha * amp;
            a0 = 1.0 + alpha / amp;
            a1 = -2.0 * cosW0;
            a2 = 1.0 - alpha / amp;
            break;
        }
        case EqFilterType::LowShelf: {
            const double twoSqrtAAlpha = 2.0 * std::sqrt(amp) * alpha;
            b0 = amp * ((amp + 1.0) - (amp - 1.0) * cosW0 + twoSqrtAAlpha);
            b1 = 2.0 * amp * ((amp - 1.0) - (amp + 1.0) * cosW0);
            b2 = amp * ((amp + 1.0) - (amp - 1.0) * cosW0 - twoSqrtAAlpha);
            a0 = (amp + 1.0) + (amp - 1.0) * cosW0 + twoSqrtAAlpha;
            a1 = -2.0 * ((amp - 1.0) + (amp + 1.0) * cosW0);
            a2 = (amp + 1.0) + (amp - 1.0) * cosW0 - twoSqrtAAlpha;
            break;
        }
        case EqFilterType::HighShelf: {
            const double twoSqrtAAlpha = 2.0 * std::sqrt(amp) * alpha;
            b0 = amp * ((amp + 1.0) + (amp - 1.0) * cosW0 + twoSqrtAAlpha);
            b1 = -2.0 * amp * ((amp - 1.0) + (amp + 1.0) * cosW0);
            b2 = amp * ((amp + 1.0) + (amp - 1.0) * cosW0 - twoSqrtAAlpha);
            a0 = (amp + 1.0) - (amp - 1.0) * cosW0 + twoSqrtAAlpha;
            a1 = 2.0 * ((amp - 1.0) - (amp + 1.0) * cosW0);
            a2 = (amp + 1.0) - (amp - 1.0) * cosW0 - twoSqrtAAlpha;
            break;
        }
    }

    if (std::abs(a0) < 1e-12 || !std::isfinite(a0)) {
        return out;
    }

    const double invA0 = 1.0 / a0;
    out.b0 = b0 * invA0;
    out.b1 = b1 * invA0;
    out.b2 = b2 * invA0;
    out.a1 = a1 * invA0;
    out.a2 = a2 * invA0;
    out.isIdentity = false;
    return out;
}

double computeBiquadMagnitudeDb(const BiquadCoefficients& c,
                                double freqHz,
                                double sampleRate) noexcept {
    if (c.isIdentity || !std::isfinite(freqHz) || !std::isfinite(sampleRate) || sampleRate <= 0.0) {
        return 0.0;
    }
    const double f = std::clamp(freqHz, 1.0, 0.499 * sampleRate);
    const double w = (2.0 * std::numbers::pi_v<double> * f) / sampleRate;
    const double c1 = std::cos(w);
    const double s1 = std::sin(w);
    const double c2 = std::cos(2.0 * w);
    const double s2 = std::sin(2.0 * w);

    // H(e^{jw}) = (b0 + b1 e^{-jw} + b2 e^{-j2w}) / (1 + a1 e^{-jw} + a2 e^{-j2w})
    const double numRe = c.b0 + c.b1 * c1 + c.b2 * c2;
    const double numIm = -(c.b1 * s1 + c.b2 * s2);
    const double denRe = 1.0 + c.a1 * c1 + c.a2 * c2;
    const double denIm = -(c.a1 * s1 + c.a2 * s2);

    const double numMagSq = numRe * numRe + numIm * numIm;
    const double denMagSq = std::max(1e-24, denRe * denRe + denIm * denIm);
    const double magSq = std::max(1e-12, numMagSq / denMagSq);
    return 10.0 * std::log10(magSq);
}

double computeEqBandMagnitudeDb(const ParametricEqBand& band,
                                double freqHz,
                                double sampleRate) noexcept {
    const BiquadCoefficients coeffs = computeRbjBiquadCoefficients(band, sampleRate);
    return computeBiquadMagnitudeDb(coeffs, freqHz, sampleRate);
}

double computeEqMagnitudeResponseDb(std::span<const ParametricEqBand> bands,
                                    bool eqEnabled,
                                    double freqHz,
                                    double sampleRate) noexcept {
    if (!eqEnabled || bands.empty()) {
        return 0.0;
    }
    double sumDb = 0.0;
    for (const ParametricEqBand& band : bands) {
        if (isEqBandActive(band)) {
            sumDb += computeEqBandMagnitudeDb(band, freqHz, sampleRate);
        }
    }
    return std::clamp(sumDb, -60.0, 60.0);
}

double computeEqMagnitudeResponseDb(const AudioChannelStrip& strip,
                                    double freqHz,
                                    double sampleRate) noexcept {
    return computeEqMagnitudeResponseDb(strip.eqBands, strip.eqEnabled, freqHz, sampleRate);
}

std::vector<float> sampleEqResponseCurveDb(const AudioChannelStrip& strip,
                                           std::size_t sampleCount,
                                           double sampleRate,
                                           double minFreqHz,
                                           double maxFreqHz) {
    const std::size_t n = std::max<std::size_t>(2U, sampleCount);
    std::vector<float> out(n, 0.0f);
    if (!strip.eqEnabled || strip.eqBands.empty()) {
        return out;
    }

    // Precompute active biquads once for all `n` frequency points
    std::vector<BiquadCoefficients> active;
    active.reserve(strip.eqBands.size());
    for (const ParametricEqBand& b : strip.eqBands) {
        const BiquadCoefficients c = computeRbjBiquadCoefficients(b, sampleRate);
        if (!c.isIdentity) {
            active.push_back(c);
        }
    }
    if (active.empty()) {
        return out;
    }

    const double lo = std::max(10.0, minFreqHz);
    const double hi = std::max(lo + 10.0, maxFreqHz);
    const double logRatio = std::log(hi / lo);

    for (std::size_t i = 0; i < n; ++i) {
        const double u = static_cast<double>(i) / static_cast<double>(n - 1U);
        const double freq = lo * std::exp(u * logRatio);
        double db = 0.0;
        for (const BiquadCoefficients& c : active) {
            db += computeBiquadMagnitudeDb(c, freq, sampleRate);
        }
        out[i] = static_cast<float>(std::clamp(db, -36.0, 36.0));
    }
    return out;
}

std::vector<ParametricEqBand> makeDefaultFiveBandEq() {
    return {
        ParametricEqBand{false, EqFilterType::HighPass, 80.0f, 0.0f, 0.707f},
        ParametricEqBand{true, EqFilterType::LowShelf, 120.0f, 0.0f, 0.707f},
        ParametricEqBand{true, EqFilterType::Peaking, 650.0f, 0.0f, 1.0f},
        ParametricEqBand{true, EqFilterType::Peaking, 3200.0f, 0.0f, 1.0f},
        ParametricEqBand{true, EqFilterType::HighShelf, 10000.0f, 0.0f, 0.707f},
    };
}

void ensureFiveBandEq(AudioChannelStrip& strip) {
    const auto defaults = makeDefaultFiveBandEq();
    if (strip.eqBands.size() < defaults.size()) {
        for (std::size_t i = strip.eqBands.size(); i < defaults.size(); ++i) {
            strip.eqBands.push_back(defaults[i]);
        }
    } else if (strip.eqBands.size() > defaults.size()) {
        strip.eqBands.resize(defaults.size());
    }
}

bool hasActiveChannelStripDsp(const AudioChannelStrip& strip) noexcept {
    if (strip.denoise.isEnabled() || strip.compressor.enabled || strip.limiter.enabled) {
        return true;
    }
    if (strip.eqEnabled) {
        for (const ParametricEqBand& b : strip.eqBands) {
            if (isEqBandActive(b)) {
                return true;
            }
        }
    }
    return false;
}

const std::vector<AudioStripPresetSpec>& AudioChannelStripPresetCatalog::builtInPresets() {
    static const std::vector<AudioStripPresetSpec> kPresets = {
        {"reset", "Flat / Reset", "Neutral flat 5-band EQ with dynamics & noise reduction off"},
        {"voice_clarity",
         "Voice Clarity",
         "85 Hz rumble cut, mud cleanup, +3.5 dB vocal presence, 3:1 leveling & -1 dB limiter"},
        {"podcast_warm",
         "Podcast Warm",
         "Warm 140 Hz body shelf, smooth 3.5:1 broadcast compression & -1 dB ceiling"},
        {"de_hum_80hz",
         "De-Hum & Clean",
         "100 Hz high-pass, narrow 60 Hz hum notch & adaptive spectral noise reduction"},
        {"broadcast_14_lufs",
         "Broadcast -14 LUFS",
         "Tight 4:1 compressor with +3.5 dB makeup & -1.0 dBFS true brickwall ceiling"},
    };
    return kPresets;
}

std::optional<AudioChannelStrip> AudioChannelStripPresetCatalog::buildPreset(
    std::string_view presetId,
    const AudioChannelStrip* preserveFaderPanFrom) {
    AudioChannelStrip s;
    s.eqEnabled = true;
    s.eqBands = makeDefaultFiveBandEq();
    if (preserveFaderPanFrom != nullptr) {
        s.muted = preserveFaderPanFrom->muted;
        s.gainDb = preserveFaderPanFrom->gainDb;
        s.pan = preserveFaderPanFrom->pan;
    }

    if (presetId == "reset") {
        s.muted = false;
        s.gainDb.clearKeyframes();
        s.gainDb.setStaticValue(0.0f);
        s.pan.clearKeyframes();
        s.pan.setStaticValue(0.0f);
        return s;
    }

    if (presetId == "voice_clarity") {
        s.eqBands = {
            ParametricEqBand{true, EqFilterType::HighPass, 85.0f, 0.0f, 0.707f},
            ParametricEqBand{true, EqFilterType::Peaking, 240.0f, -2.5f, 1.4f},
            ParametricEqBand{true, EqFilterType::Peaking, 1200.0f, 1.0f, 1.0f},
            ParametricEqBand{true, EqFilterType::Peaking, 3500.0f, 3.5f, 1.2f},
            ParametricEqBand{true, EqFilterType::HighShelf, 10000.0f, 2.0f, 0.707f},
        };
        s.compressor = CompressorSettings{true, -20.0f, 3.0f, 8.0f, 90.0f, 4.0f, 2.5f};
        s.limiter = LimiterSettings{true, -1.0f, 50.0f};
        return s;
    }

    if (presetId == "podcast_warm") {
        s.eqBands = {
            ParametricEqBand{true, EqFilterType::HighPass, 75.0f, 0.0f, 0.707f},
            ParametricEqBand{true, EqFilterType::LowShelf, 140.0f, 2.5f, 0.707f},
            ParametricEqBand{true, EqFilterType::Peaking, 420.0f, -2.0f, 1.5f},
            ParametricEqBand{true, EqFilterType::Peaking, 3800.0f, 2.5f, 1.1f},
            ParametricEqBand{true, EqFilterType::HighShelf, 11000.0f, 1.5f, 0.707f},
        };
        s.compressor = CompressorSettings{true, -19.0f, 3.5f, 10.0f, 110.0f, 4.0f, 2.5f};
        s.limiter = LimiterSettings{true, -1.0f, 50.0f};
        return s;
    }

    if (presetId == "de_hum_80hz") {
        s.eqBands = {
            ParametricEqBand{true, EqFilterType::HighPass, 100.0f, 0.0f, 0.85f},
            ParametricEqBand{true, EqFilterType::Peaking, 60.0f, -14.0f, 6.0f},
            ParametricEqBand{true, EqFilterType::Peaking, 650.0f, 0.0f, 1.0f},
            ParametricEqBand{true, EqFilterType::Peaking, 3200.0f, 1.5f, 1.1f},
            ParametricEqBand{true, EqFilterType::LowPass, 14500.0f, 0.0f, 0.707f},
        };
        s.denoise = NoiseReductionSettings{NoiseReductionMode::Spectral, 0.45f, {}};
        return s;
    }

    if (presetId == "broadcast_14_lufs") {
        s.eqBands = {
            ParametricEqBand{true, EqFilterType::HighPass, 80.0f, 0.0f, 0.707f},
            ParametricEqBand{true, EqFilterType::LowShelf, 130.0f, 1.0f, 0.707f},
            ParametricEqBand{true, EqFilterType::Peaking, 300.0f, -1.5f, 1.3f},
            ParametricEqBand{true, EqFilterType::Peaking, 3200.0f, 2.0f, 1.1f},
            ParametricEqBand{true, EqFilterType::HighShelf, 9500.0f, 1.5f, 0.707f},
        };
        s.compressor = CompressorSettings{true, -18.0f, 4.0f, 6.0f, 80.0f, 3.0f, 3.5f};
        s.limiter = LimiterSettings{true, -1.0f, 45.0f};
        return s;
    }

    return std::nullopt;
}

} // namespace cutpro::core
