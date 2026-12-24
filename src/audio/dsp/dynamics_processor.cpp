#include <cutpro/audio/dsp/dynamics_processor.h>

#include <algorithm>
#include <cmath>

namespace cutpro::audio {

namespace {

[[nodiscard]] inline float fastDbToLinear(float db) noexcept {
    if (!std::isfinite(db) || db <= -120.0f) {
        return 0.0f;
    }
    return std::pow(10.0f, db * 0.05f);
}

[[nodiscard]] inline float fastLinearToDb(float lin) noexcept {
    if (!std::isfinite(lin) || lin <= 1e-6f) {
        return -120.0f;
    }
    return 20.0f * std::log10(lin);
}

[[nodiscard]] inline float timeConstantCoeff(float timeMs, std::uint32_t sampleRate) noexcept {
    const float sec = std::max(0.0001f, timeMs * 0.001f);
    const float samples = sec * static_cast<float>(std::max<std::uint32_t>(1000U, sampleRate));
    return std::exp(-1.0f / samples);
}

} // namespace

// ---- DynamicsCompressor ----

void DynamicsCompressor::reset() noexcept {
    peakEnvLinear_ = 0.0f;
    smoothedGainChangeDb_ = 0.0f;
    gainReductionDb_.store(0.0f, std::memory_order_relaxed);
}

float DynamicsCompressor::computeStaticGainChangeDb(float inputLevelDb,
                                                    float thresholdDb,
                                                    float ratio,
                                                    float kneeDb) noexcept {
    const float r = std::max(1.0f, ratio);
    if (r <= 1.0001f) {
        return 0.0f;
    }
    const float slope = (1.0f / r) - 1.0f; // Negative for compression (`r > 1`)
    const float w = std::max(0.0f, kneeDb);
    const float over = inputLevelDb - thresholdDb;

    if (w <= 1e-4f) {
        return (over > 0.0f) ? (slope * over) : 0.0f;
    }
    if (2.0f * over < -w) {
        return 0.0f;
    }
    if (2.0f * over > w) {
        return slope * over;
    }
    const float x = over + 0.5f * w;
    return slope * (x * x) / (2.0f * w);
}

void DynamicsCompressor::configure(const core::CompressorSettings& settings,
                                   std::uint32_t sampleRate) noexcept {
    if (sampleRate == sampleRate_ && settings == settings_) {
        return;
    }
    settings_ = settings;
    sampleRate_ = std::max<std::uint32_t>(1000U, sampleRate);

    // 8 ms peak-rectifier decay bridges audio half-cycles cleanly without masking `releaseMs`
    peakRectifierDecay_ = timeConstantCoeff(8.0f, sampleRate_);
    attackCoeff_ = timeConstantCoeff(std::clamp(settings_.attackMs, 0.1f, 500.0f), sampleRate_);
    releaseCoeff_ = timeConstantCoeff(std::clamp(settings_.releaseMs, 5.0f, 3000.0f), sampleRate_);
    makeupLinear_ = fastDbToLinear(std::clamp(settings_.makeupGainDb, -24.0f, 36.0f));
}

void DynamicsCompressor::processBlock(float* interleavedStereo,
                                      std::size_t frameCount) noexcept {
    if (interleavedStereo == nullptr || frameCount == 0U) {
        return;
    }
    if (!settings_.enabled) {
        gainReductionDb_.store(0.0f, std::memory_order_relaxed);
        return;
    }

    const float thresh = std::clamp(settings_.thresholdDb, -72.0f, 0.0f);
    const float ratio = std::clamp(settings_.ratio, 1.0f, 60.0f);
    const float knee = std::clamp(settings_.kneeDb, 0.0f, 24.0f);
    const float attC = attackCoeff_;
    const float relC = releaseCoeff_;
    const float rectDecay = peakRectifierDecay_;
    const float makeup = makeupLinear_;

    float peakEnv = peakEnvLinear_;
    float curGrDb = smoothedGainChangeDb_;
    float maxAttenPositiveDb = 0.0f;

    for (std::size_t i = 0; i < frameCount; ++i) {
        float sL = interleavedStereo[i * 2U + 0];
        float sR = interleavedStereo[i * 2U + 1];
        if (!std::isfinite(sL)) sL = 0.0f;
        if (!std::isfinite(sR)) sR = 0.0f;

        const float linkedAbs = std::max(std::abs(sL), std::abs(sR));
        if (linkedAbs >= peakEnv) {
            peakEnv = linkedAbs;
        } else {
            peakEnv = peakEnv * rectDecay;
            if (peakEnv < 1e-12f) peakEnv = 0.0f;
        }

        const float envDb = fastLinearToDb(peakEnv);
        const float targetGrDb = computeStaticGainChangeDb(envDb, thresh, ratio, knee);

        if (targetGrDb < curGrDb) {
            // More attenuation needed -> Attack time constant
            curGrDb = attC * curGrDb + (1.0f - attC) * targetGrDb;
        } else {
            // Recovering toward 0 dB -> Release time constant
            curGrDb = relC * curGrDb + (1.0f - relC) * targetGrDb;
            if (curGrDb > -1e-5f) curGrDb = 0.0f;
        }

        maxAttenPositiveDb = std::max(maxAttenPositiveDb, -curGrDb);
        const float totalGain = fastDbToLinear(curGrDb) * makeup;
        interleavedStereo[i * 2U + 0] = sL * totalGain;
        interleavedStereo[i * 2U + 1] = sR * totalGain;
    }

    peakEnvLinear_ = peakEnv;
    smoothedGainChangeDb_ = curGrDb;
    gainReductionDb_.store(maxAttenPositiveDb, std::memory_order_relaxed);
}

// ---- BrickwallLimiter ----

void BrickwallLimiter::reset() noexcept {
    envGain_ = 1.0f;
    gainReductionDb_.store(0.0f, std::memory_order_relaxed);
}

void BrickwallLimiter::configure(const core::LimiterSettings& settings,
                                 std::uint32_t sampleRate) noexcept {
    if (sampleRate == sampleRate_ && settings == settings_) {
        return;
    }
    settings_ = settings;
    sampleRate_ = std::max<std::uint32_t>(1000U, sampleRate);
    ceilingLinear_ = fastDbToLinear(std::clamp(settings_.ceilingDb, -36.0f, 0.0f));
    releaseCoeff_ = timeConstantCoeff(std::clamp(settings_.releaseMs, 5.0f, 1500.0f), sampleRate_);
}

void BrickwallLimiter::processBlock(float* interleavedStereo,
                                    std::size_t frameCount) noexcept {
    if (interleavedStereo == nullptr || frameCount == 0U) {
        return;
    }
    if (!settings_.enabled) {
        gainReductionDb_.store(0.0f, std::memory_order_relaxed);
        return;
    }

    const float ceiling = ceilingLinear_;
    const float relC = releaseCoeff_;
    float g = envGain_;
    float minGainInBlock = 1.0f;

    for (std::size_t i = 0; i < frameCount; ++i) {
        float sL = interleavedStereo[i * 2U + 0];
        float sR = interleavedStereo[i * 2U + 1];
        if (!std::isfinite(sL)) sL = 0.0f;
        if (!std::isfinite(sR)) sR = 0.0f;

        const float peak = std::max(std::abs(sL), std::abs(sR));
        const float reqGain = (peak > ceiling && peak > 1e-9f) ? (ceiling / peak) : 1.0f;

        if (reqGain < g) {
            // Instantaneous brickwall catch -> zero inter-sample ceiling overshoot
            g = reqGain;
        } else {
            g = relC * g + (1.0f - relC) * reqGain;
            if (g > 0.99999f) g = 1.0f;
        }

        minGainInBlock = std::min(minGainInBlock, g);
        interleavedStereo[i * 2U + 0] = std::clamp(sL * g, -ceiling, ceiling);
        interleavedStereo[i * 2U + 1] = std::clamp(sR * g, -ceiling, ceiling);
    }

    envGain_ = g;
    const float grDb = (minGainInBlock < 0.9999f) ? (-fastLinearToDb(minGainInBlock)) : 0.0f;
    gainReductionDb_.store(std::max(0.0f, grDb), std::memory_order_relaxed);
}

void SidechainDucker::reset() noexcept {
    keyEnvelope_ = 0.0f;
    reductionDb_ = 0.0f;
    holdLeft_ = 0;
}

void SidechainDucker::processBlock(float* interleavedStereo,
                                   const float* keyPower,
                                   std::size_t frameCount,
                                   const core::DuckingSettings& settings,
                                   std::uint32_t sampleRate) noexcept {
    if (interleavedStereo == nullptr || keyPower == nullptr || sampleRate == 0U) {
        return;
    }
    const auto rate = static_cast<float>(sampleRate);
    const auto smoothing = [rate](float ms) {
        // Reaches 95 % of the way in `ms`
        return 1.0f - std::exp(-3000.0f / (std::max(1.0f, ms) * rate));
    };
    const float follow = smoothing(20.0f);
    const float attack = smoothing(settings.attackMs);
    const float release = smoothing(settings.releaseMs);
    const float threshold = std::pow(10.0f, settings.thresholdDb / 10.0f);
    const float amount = std::clamp(settings.amountDb, 0.0f, 36.0f);
    const auto hold = static_cast<std::uint32_t>(0.25f * rate);
    constexpr std::size_t kStep = 16;
    float gain = std::pow(10.0f, -reductionDb_ / 20.0f);
    for (std::size_t done = 0; done < frameCount; done += kStep) {
        const std::size_t count = std::min(kStep, frameCount - done);
        for (std::size_t i = 0; i < count; ++i) {
            const float key = keyPower[done + i];
            keyEnvelope_ += follow * ((std::isfinite(key) ? key : 0.0f) - keyEnvelope_);
            if (keyEnvelope_ > threshold) {
                holdLeft_ = hold;
            } else if (holdLeft_ > 0U) {
                --holdLeft_;
            }
            const float target = holdLeft_ > 0U ? amount : 0.0f;
            reductionDb_ += (target > reductionDb_ ? attack : release) * (target - reductionDb_);
        }
        const float next = std::pow(10.0f, -reductionDb_ / 20.0f);
        const float slope = (next - gain) / static_cast<float>(count);
        for (std::size_t i = 0; i < count; ++i) {
            gain += slope;
            interleavedStereo[(done + i) * 2U] *= gain;
            interleavedStereo[(done + i) * 2U + 1U] *= gain;
        }
        gain = next;
    }
}

} // namespace cutpro::audio
