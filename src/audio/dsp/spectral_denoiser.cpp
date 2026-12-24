#include <cutpro/audio/dsp/spectral_denoiser.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace cutpro::audio {

SpectralDenoiser::SpectralDenoiser() noexcept {
    constexpr double kTwoPiOverN =
        (2.0 * std::numbers::pi_v<double>) / static_cast<double>(kFftSize);
    for (std::size_t n = 0; n < kFftSize; ++n) {
        const double hann = 0.5 * (1.0 - std::cos(kTwoPiOverN * static_cast<double>(n)));
        sqrtHann_[n] = static_cast<float>(std::sqrt(std::max(0.0, hann)));
    }

    // 9-bit reversal for `N = 512` (`2^9`)
    for (std::size_t i = 0; i < kFftSize; ++i) {
        std::size_t x = i;
        std::size_t rev = 0;
        for (int b = 0; b < 9; ++b) {
            rev = (rev << 1U) | (x & 1U);
            x >>= 1U;
        }
        bitRev_[i] = static_cast<std::uint16_t>(rev);
    }

    for (std::size_t k = 0; k < kFftSize / 2U; ++k) {
        const double angle = kTwoPiOverN * static_cast<double>(k);
        twiddleCos_[k] = static_cast<float>(std::cos(angle));
        twiddleSin_[k] = static_cast<float>(-std::sin(angle));
    }

    reset();
}

void SpectralDenoiser::reset() noexcept {
    inFifoL_.fill(0.0f);
    inFifoR_.fill(0.0f);
    outRingL_.fill(0.0f);
    outRingR_.fill(0.0f);
    inWriteCount_ = 0;
    outReadPos_ = 0;
    outWritePos_ = kHopSize;

    noiseInitialized_ = false;
    broadbandNoisePsd_ = 1e-7f;
    noisePsd_.fill(1e-7f);
    prevCleanPower_.fill(0.0f);
    for (auto& slot : minStatsSubWins_) {
        slot.fill(1e12f);
    }
    minStatsSlotIdx_ = 0;
    minStatsHopCounter_ = 0;
}

void SpectralDenoiser::fft512(std::array<float, kFftSize>& re,
                              std::array<float, kFftSize>& im,
                              bool inverse) const noexcept {
    for (std::size_t i = 0; i < kFftSize; ++i) {
        const std::size_t j = bitRev_[i];
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }

    const float signFlip = inverse ? -1.0f : 1.0f;
    for (std::size_t len = 2; len <= kFftSize; len <<= 1U) {
        const std::size_t half = len >> 1U;
        const std::size_t step = kFftSize / len;
        for (std::size_t base = 0; base < kFftSize; base += len) {
            for (std::size_t k = 0; k < half; ++k) {
                const std::size_t twIdx = k * step;
                const float wRe = twiddleCos_[twIdx];
                const float wIm = twiddleSin_[twIdx] * signFlip;

                const std::size_t uIdx = base + k;
                const std::size_t vIdx = uIdx + half;

                const float vRe = re[vIdx] * wRe - im[vIdx] * wIm;
                const float vIm = re[vIdx] * wIm + im[vIdx] * wRe;

                re[vIdx] = re[uIdx] - vRe;
                im[vIdx] = im[uIdx] - vIm;
                re[uIdx] += vRe;
                im[uIdx] += vIm;
            }
        }
    }

    if (inverse) {
        constexpr float kInvN = 1.0f / static_cast<float>(kFftSize);
        for (std::size_t i = 0; i < kFftSize; ++i) {
            re[i] *= kInvN;
            im[i] *= kInvN;
        }
    }
}

void SpectralDenoiser::processOneStftHop(float strength01) noexcept {
    const float strength = std::clamp(strength01, 0.0f, 1.0f);

    // 1. Window current `512`-sample frame (`sqrt(Hann)`) for L & R
    for (std::size_t n = 0; n < kFftSize; ++n) {
        const float w = sqrtHann_[n];
        fftReL_[n] = inFifoL_[n] * w;
        fftImL_[n] = 0.0f;
        fftReR_[n] = inFifoR_[n] * w;
        fftImR_[n] = 0.0f;
    }

    fft512(fftReL_, fftImL_, /*inverse=*/false);
    fft512(fftReR_, fftImR_, /*inverse=*/false);

    // 2. Compute stereo-linked power spectrum `0..256`
    for (std::size_t k = 0; k < kNumBins; ++k) {
        const float pL = fftReL_[k] * fftReL_[k] + fftImL_[k] * fftImL_[k];
        const float pR = fftReR_[k] * fftReR_[k] + fftImR_[k] * fftImR_[k];
        const float p = std::max(1e-12f, 0.5f * (pL + pR));
        curPower_[k] = p;
        quantileScratch_[k] = p;
    }

    // 3. Hybrid Noise PSD Estimator:
    //    (a) Cross-bin 35th-percentile broadband floor (`std::nth_element` on fixed array = 0 allocs!)
    //        For exponential Rayleigh-squared periodogram bins, `1 / -ln(1 - 0.35) = 2.321` converts
    //        the 35th percentile to unbiased white-noise mean PSD immediately on Hop 0!
    constexpr std::size_t kQuantileIdx = (kNumBins * 35U) / 100U;
    std::nth_element(quantileScratch_.begin(),
                     quantileScratch_.begin() + kQuantileIdx,
                     quantileScratch_.end());
    const float instantBroadband = std::max(1e-12f, quantileScratch_[kQuantileIdx] * 2.32f);

    if (!noiseInitialized_) {
        broadbandNoisePsd_ = instantBroadband;
        for (std::size_t k = 0; k < kNumBins; ++k) {
            noisePsd_[k] = instantBroadband;
            for (auto& slot : minStatsSubWins_) {
                slot[k] = curPower_[k];
            }
        }
        noiseInitialized_ = true;
    } else {
        const float bbAlpha = (instantBroadband < broadbandNoisePsd_) ? 0.70f : 0.94f;
        broadbandNoisePsd_ =
            bbAlpha * broadbandNoisePsd_ + (1.0f - bbAlpha) * instantBroadband;
    }

    //    (b) Per-bin minimum-statistics ring (`4 x 16 = 64` hops ~ 170 ms) for colored/hum noise
    auto& activeSlot = minStatsSubWins_[minStatsSlotIdx_];
    for (std::size_t k = 0; k < kNumBins; ++k) {
        activeSlot[k] = std::min(activeSlot[k], curPower_[k]);
    }
    ++minStatsHopCounter_;
    if (minStatsHopCounter_ >= kHopsPerMinSlot) {
        minStatsHopCounter_ = 0;
        minStatsSlotIdx_ = (minStatsSlotIdx_ + 1U) % kMinStatsSlots;
        minStatsSubWins_[minStatsSlotIdx_].fill(1e12f);
    }

    for (std::size_t k = 0; k < kNumBins; ++k) {
        float minAcrossWins = curPower_[k];
        for (const auto& slot : minStatsSubWins_) {
            minAcrossWins = std::min(minAcrossWins, slot[k]);
        }
        // Bound per-bin spectral tilt around `broadbandNoisePsd_` so sustained tonal notes / vowels
        // (`>> broadbandNoisePsd_`) are never misclassified as stationary noise!
        const float boundedPerBin = std::clamp(
            minAcrossWins * 1.55f, 0.35f * broadbandNoisePsd_, 2.0f * broadbandNoisePsd_);
        noisePsd_[k] = 0.88f * noisePsd_[k] + 0.12f * boundedPerBin;
    }

    // 4. Decision-Directed Ephraïm-Malah / Wiener Gain + Musical-Noise Suppression Floor
    const float overSub = 1.0f + 2.2f * strength;
    const float floorDb = -(6.0f + 22.0f * strength); // -6 dB .. -28 dB floor
    const float gMin = std::pow(10.0f, floorDb * 0.05f);
    constexpr float kDdAlpha = 0.90f;

    for (std::size_t k = 0; k < kNumBins; ++k) {
        const float nPsd = std::max(1e-12f, noisePsd_[k] * overSub);
        const float postSnr = curPower_[k] / nPsd;
        const float instPrior = std::max(0.0f, postSnr - 1.0f);
        const float priorSnr =
            kDdAlpha * (prevCleanPower_[k] / nPsd) + (1.0f - kDdAlpha) * instPrior;

        const float wiener = priorSnr / (priorSnr + 1.0f);
        rawGain_[k] = std::clamp(wiener, gMin, 1.0f);
    }

    // Peak-preserving 3-bin spectral smoothing suppresses musical noise while keeping harmonic peaks intact
    smoothGain_[0] = (rawGain_[0] > 0.70f) ? rawGain_[0] : (0.75f * rawGain_[0] + 0.25f * rawGain_[1]);
    for (std::size_t k = 1; k + 1U < kNumBins; ++k) {
        const float avg3 =
            0.20f * rawGain_[k - 1U] + 0.60f * rawGain_[k] + 0.20f * rawGain_[k + 1U];
        smoothGain_[k] = (rawGain_[k] > 0.70f) ? rawGain_[k] : avg3;
    }
    smoothGain_[kNumBins - 1U] =
        (rawGain_[kNumBins - 1U] > 0.70f)
            ? rawGain_[kNumBins - 1U]
            : (0.25f * rawGain_[kNumBins - 2U] + 0.75f * rawGain_[kNumBins - 1U]);

    // Apply conjugate-symmetric real gain to L & R spectra and update `prevCleanPower_`
    for (std::size_t k = 0; k < kNumBins; ++k) {
        const float g = smoothGain_[k];
        prevCleanPower_[k] = curPower_[k] * (g * g);

        fftReL_[k] *= g;
        fftImL_[k] *= g;
        fftReR_[k] *= g;
        fftImR_[k] *= g;

        if (k > 0U && k < kFftSize / 2U) {
            const std::size_t mirror = kFftSize - k;
            fftReL_[mirror] *= g;
            fftImL_[mirror] *= g;
            fftReR_[mirror] *= g;
            fftImR_[mirror] *= g;
        }
    }

    // 5. Inverse FFT + `sqrt(Hann)` synthesis window + 4x COLA (`sum w^2 == 2.0` -> `* 0.5f`)
    fft512(fftReL_, fftImL_, /*inverse=*/true);
    fft512(fftReR_, fftImR_, /*inverse=*/true);

    constexpr std::size_t kRingMask = kOutRingSize - 1U;
    for (std::size_t n = 0; n < kFftSize; ++n) {
        const float wSyn = sqrtHann_[n] * 0.5f;
        const std::size_t idx = (outWritePos_ + n) & kRingMask;
        outRingL_[idx] += fftReL_[n] * wSyn;
        outRingR_[idx] += fftReR_[n] * wSyn;
    }
    outWritePos_ = (outWritePos_ + kHopSize) & kRingMask;
}

void SpectralDenoiser::processBlock(float* interleavedStereo,
                                    std::size_t frameCount,
                                    float strength01,
                                    std::uint32_t sampleRate) noexcept {
    (void)sampleRate;
    if (interleavedStereo == nullptr || frameCount == 0U) {
        return;
    }
    const float strength = std::clamp(strength01, 0.0f, 1.0f);
    if (strength <= 1e-4f) {
        return;
    }

    constexpr std::size_t kRingMask = kOutRingSize - 1U;
    constexpr std::size_t kKeepTail = kFftSize - kHopSize; // 384

    for (std::size_t i = 0; i < frameCount; ++i) {
        float inL = interleavedStereo[i * 2U + 0];
        float inR = interleavedStereo[i * 2U + 1];
        if (!std::isfinite(inL)) inL = 0.0f;
        if (!std::isfinite(inR)) inR = 0.0f;

        // Read earliest synthesized sample from overlap-add ring (constant `384`-sample framing delay)
        const float outL = outRingL_[outReadPos_];
        const float outR = outRingR_[outReadPos_];
        outRingL_[outReadPos_] = 0.0f;
        outRingR_[outReadPos_] = 0.0f;
        outReadPos_ = (outReadPos_ + 1U) & kRingMask;

        interleavedStereo[i * 2U + 0] = std::isfinite(outL) ? outL : 0.0f;
        interleavedStereo[i * 2U + 1] = std::isfinite(outR) ? outR : 0.0f;

        inFifoL_[kKeepTail + inWriteCount_] = inL;
        inFifoR_[kKeepTail + inWriteCount_] = inR;
        ++inWriteCount_;

        if (inWriteCount_ == kHopSize) {
            processOneStftHop(strength);
            std::memmove(inFifoL_.data(), inFifoL_.data() + kHopSize, kKeepTail * sizeof(float));
            std::memmove(inFifoR_.data(), inFifoR_.data() + kHopSize, kKeepTail * sizeof(float));
            inWriteCount_ = 0;
        }
    }
}

void SpectralDenoiser::processWithSettings(float* interleavedStereo,
                                           std::size_t frameCount,
                                           const core::NoiseReductionSettings& settings,
                                           std::uint32_t sampleRate) noexcept {
    if (!settings.isEnabled() || interleavedStereo == nullptr || frameCount == 0U) {
        return;
    }
    if (settings.mode == core::NoiseReductionMode::AiOnnx && externalAiBackend_ != nullptr) {
        externalAiBackend_->processBlock(
            interleavedStereo, frameCount, settings.strength, sampleRate);
        return;
    }
    processBlock(interleavedStereo, frameCount, settings.strength, sampleRate);
}

} // namespace cutpro::audio
