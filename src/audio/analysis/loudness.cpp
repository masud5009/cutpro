#include <cutpro/audio/analysis/loudness.h>

#include "dsp/k_weighting.h"

#include <algorithm>
#include <cmath>

namespace cutpro::audio {

namespace {

constexpr float kSilenceDb = -100.0f;

[[nodiscard]] double lufs(double meanSquare) noexcept {
    return meanSquare > 1e-12 ? -0.691 + 10.0 * std::log10(meanSquare) : -100.0;
}

} // namespace

double IntegratedLoudness::Stage::run(double x, std::size_t c) noexcept {
    const double y = b0 * x + z1[c];
    z1[c] = b1 * x - a1 * y + z2[c];
    z2[c] = b2 * x - a2 * y;
    return y;
}

IntegratedLoudness::IntegratedLoudness(std::uint32_t sampleRate)
    : slotFrames_(std::max<std::size_t>(1U, sampleRate / 10U)) {
    const KWeighting w = designKWeighting(static_cast<double>(sampleRate));
    shelf_ = {w.shelf[0], w.shelf[1], w.shelf[2], w.shelf[3], w.shelf[4]};
    highPass_ = {w.highPass[0], w.highPass[1], w.highPass[2], w.highPass[3], w.highPass[4]};
}

void IntegratedLoudness::addFrames(const float* interleavedStereo, std::size_t frameCount) {
    for (std::size_t i = 0; i < frameCount; ++i) {
        for (std::size_t c = 0; c < 2U; ++c) {
            const float x = interleavedStereo[i * 2U + c];
            if (!std::isfinite(x)) {
                continue;
            }
            peak_ = std::max(peak_, std::abs(x));
            const double y = highPass_.run(shelf_.run(x, c), c);
            slotSum_ += y * y;
        }
        if (++slotFill_ == slotFrames_) {
            slots_.push_back(static_cast<float>(slotSum_ / static_cast<double>(slotFrames_)));
            slotFill_ = 0;
            slotSum_ = 0.0;
        }
    }
}

LoudnessReport IntegratedLoudness::report() const {
    LoudnessReport out;
    if (peak_ > 1e-5f) {
        out.peakDb = 20.0f * std::log10(peak_);
    }
    // 400 ms blocks every 100 ms. A shorter recording counts as one block.
    std::vector<double> blocks;
    if (slots_.size() < 4U) {
        double sum = slotSum_;
        for (const float s : slots_) {
            sum += static_cast<double>(s) * static_cast<double>(slotFrames_);
        }
        const std::size_t frames = slots_.size() * slotFrames_ + slotFill_;
        blocks.push_back(frames > 0U ? sum / static_cast<double>(frames) : 0.0);
    }
    for (std::size_t i = 0; i + 4U <= slots_.size(); ++i) {
        blocks.push_back(0.25 * (static_cast<double>(slots_[i]) + slots_[i + 1U] + slots_[i + 2U] +
                                 slots_[i + 3U]));
    }
    const auto gatedMean = [&](double gate) {
        double sum = 0.0;
        std::size_t n = 0;
        for (const double b : blocks) {
            if (lufs(b) > gate) {
                sum += b;
                ++n;
            }
        }
        return n > 0U ? sum / static_cast<double>(n) : 0.0;
    };
    const double first = gatedMean(-70.0);
    const double result = first > 0.0 ? lufs(gatedMean(std::max(-70.0, lufs(first) - 10.0))) : -100.0;
    out.integratedLufs = std::max(kSilenceDb, static_cast<float>(result));
    return out;
}

float normalizationGainDb(const LoudnessReport& report, float targetLufs) noexcept {
    if (report.integratedLufs <= -70.0f) {
        return 0.0f; // Silence stays silence
    }
    return std::clamp(std::min(targetLufs - report.integratedLufs, -1.0f - report.peakDb), -40.0f, 40.0f);
}

} // namespace cutpro::audio
