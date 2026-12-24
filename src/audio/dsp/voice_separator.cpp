#include <cutpro/audio/dsp/voice_separator.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::audio {

VoiceSeparator::VoiceSeparator()
    : window_(kFftSize),
      inL_(kFftSize),
      inR_(kFftSize),
      outL_(kFftSize),
      outR_(kFftSize),
      re_(kFftSize),
      im_(kFftSize),
      power_(kBins),
      centre_(kBins),
      mask_(kBins),
      steadyPower_(kBins) {
    for (std::size_t n = 0; n < kFftSize; ++n) {
        window_[n] = static_cast<float>(
            std::sin(std::numbers::pi * static_cast<double>(n) / static_cast<double>(kFftSize)));
    }
    reset();
}

void VoiceSeparator::reset() noexcept {
    for (auto* v : {&inL_, &inR_, &outL_, &outR_, &mask_, &steadyPower_}) {
        std::fill(v->begin(), v->end(), 0.0f);
    }
    hopFill_ = 0;
    sidePower_ = 0.0f;
    midPower_ = 0.0f;
    started_ = false;
}

void VoiceSeparator::processBlock(float* interleavedStereo,
                                  std::size_t frameCount,
                                  const core::StemSettings& settings,
                                  std::uint32_t sampleRate) noexcept {
    if (interleavedStereo == nullptr || sampleRate == 0U) {
        return;
    }
    constexpr std::size_t kNewest = kFftSize - kHopSize;
    for (std::size_t i = 0; i < frameCount; ++i) {
        float& left = interleavedStereo[i * 2U];
        float& right = interleavedStereo[i * 2U + 1U];
        inL_[kNewest + hopFill_] = std::isfinite(left) ? left : 0.0f;
        inR_[kNewest + hopFill_] = std::isfinite(right) ? right : 0.0f;
        left = outL_[hopFill_];
        right = outR_[hopFill_];
        if (++hopFill_ == kHopSize) {
            hopFill_ = 0;
            processHop(settings, sampleRate);
        }
    }
}

void VoiceSeparator::processHop(const core::StemSettings& settings,
                                std::uint32_t sampleRate) noexcept {
    // The first hop of output was just played: move the rest up before adding the next frame
    for (auto* v : {&outL_, &outR_}) {
        std::copy(v->begin() + kHopSize, v->end(), v->begin());
        std::fill(v->end() - kHopSize, v->end(), 0.0f);
    }
    for (std::size_t n = 0; n < kFftSize; ++n) {
        re_[n] = inL_[n] * window_[n];
        im_[n] = inR_[n] * window_[n];
    }
    for (auto* v : {&inL_, &inR_}) {
        std::copy(v->begin() + kHopSize, v->end(), v->begin());
    }
    fft_.transform(re_, im_, false);

    // Both channels were transformed at once; their spectra separate by symmetry
    float side = 0.0f;
    float mid = 0.0f;
    for (std::size_t k = 0; k < kBins; ++k) {
        const std::size_t m = (kFftSize - k) % kFftSize;
        const float lr = 0.5f * (re_[k] + re_[m]);
        const float li = 0.5f * (im_[k] - im_[m]);
        const float rr = 0.5f * (im_[k] + im_[m]);
        const float ri = 0.5f * (re_[m] - re_[k]);
        const float power = lr * lr + li * li + rr * rr + ri * ri;
        const float cross = 2.0f * (lr * rr + li * ri);
        side += std::max(0.0f, power - cross);
        mid += std::max(0.0f, power + cross);
        power_[k] = power;
        // Centre: 1 when both channels are equal, 0 once they differ by a clear margin
        const float similarity = power > 1e-12f ? cross / power : 0.0f;
        centre_[k] = std::clamp((similarity - 0.70f) / 0.25f, 0.0f, 1.0f);
    }
    midPower_ += 0.02f * (mid - midPower_);
    sidePower_ += 0.02f * (side - sidePower_);
    // 0 for a mono recording, 1 for a normal stereo mix
    const float width = std::clamp(sidePower_ / (midPower_ + 1e-9f) * 30.0f, 0.0f, 1.0f);

    const float binHz = static_cast<float>(sampleRate) / static_cast<float>(kFftSize);
    for (std::size_t k = 0; k < kBins; ++k) {
        const std::size_t lo = k >= 2U ? k - 2U : 0U;
        const std::size_t hi = std::min(kBins - 1U, k + 2U);
        float level = 0.0f;
        for (std::size_t j = lo; j <= hi; ++j) {
            level += power_[j];
        }
        level /= static_cast<float>(hi - lo + 1U);

        // Level that is always there: falls at once, takes a few seconds to rise
        float& steady = steadyPower_[k];
        if (!started_) {
            steady = level;
        } else if (level < steady) {
            steady += 0.3f * (level - steady);
        } else {
            steady = std::min(level, steady * 1.025f + 1e-9f);
        }
        const float changing =
            std::clamp(1.0f - 4.0f * steady / (level + 1e-12f), 0.0f, 1.0f);

        const float hz = static_cast<float>(k) * binHz;
        const float voiceBand = std::clamp((hz - 90.0f) / 60.0f, 0.0f, 1.0f) *
                                std::clamp((14000.0f - hz) / 4000.0f, 0.0f, 1.0f);
        const float target = voiceBand * (width * centre_[k] + (1.0f - width) * changing);
        mask_[k] += (target > mask_[k] ? 0.8f : 0.4f) * (target - mask_[k]); // Less warble
    }
    started_ = true;

    const float strength = std::clamp(settings.strength, 0.0f, 1.0f);
    const bool vocals = settings.mode == core::StemMode::Vocals;
    for (std::size_t k = 0; k < kBins; ++k) {
        const float gain = 1.0f - strength * (vocals ? 1.0f - mask_[k] : mask_[k]);
        re_[k] *= gain;
        im_[k] *= gain;
        if (k > 0U && k < kFftSize / 2U) {
            re_[kFftSize - k] *= gain;
            im_[kFftSize - k] *= gain;
        }
    }
    fft_.transform(re_, im_, true);
    for (std::size_t n = 0; n < kFftSize; ++n) {
        const float w = 0.5f * window_[n]; // Squared sine windows at 75 % overlap add up to 2
        outL_[n] += re_[n] * w;
        outR_[n] += im_[n] * w;
    }
}

} // namespace cutpro::audio
