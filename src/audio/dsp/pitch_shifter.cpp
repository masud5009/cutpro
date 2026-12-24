#include <cutpro/audio/dsp/pitch_shifter.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::audio {

namespace {

constexpr int kFadeFrames = 480;
constexpr int kMinJump = 240;  // 200 Hz at 48 kHz
constexpr int kMaxJump = 1000; // 48 Hz
constexpr int kCompareFrames = 512;

} // namespace

PitchShifter::PitchShifter() : line_(kCapacity * 2U) {}

void PitchShifter::reset() noexcept {
    std::fill(line_.begin(), line_.end(), 0.0f);
    written_ = 0;
    readPos_ = -static_cast<double>(latencyFrames());
    fadePos_ = 0.0;
    fadeLeft_ = 0;
    lowL_ = 0.0f;
    lowR_ = 0.0f;
}

void PitchShifter::configure(float semitones, std::uint32_t sampleRate) noexcept {
    const float wanted = std::isfinite(semitones)
                             ? std::clamp(semitones, -kMaxSemitones, kMaxSemitones)
                             : 0.0f;
    if (wanted == semitones_ || sampleRate == 0U) {
        return;
    }
    semitones_ = wanted;
    ratio_ = std::exp2(static_cast<double>(wanted) / 12.0);
    smooth_ = ratio_ > 1.05 ? static_cast<float>(
                                  1.0 - std::exp(-2.0 * std::numbers::pi * 0.42 / ratio_))
                            : 1.0f;
}

std::size_t PitchShifter::latencyFrames() const noexcept {
    if (semitones_ == 0.0f) {
        return 0;
    }
    // Middle of the range the delay moves in: the closest allowed distance plus half a jump
    const double closest = kCompareFrames + 16.0 + std::max(0.0, ratio_ - 1.0) * kFadeFrames;
    return static_cast<std::size_t>(closest + (kMinJump + kMaxJump) * 0.25);
}

float PitchShifter::sampleAt(double position, std::size_t channel) const noexcept {
    const double base = std::floor(position);
    const auto f = static_cast<float>(position - base);
    const auto i = static_cast<std::int64_t>(base);
    const auto at = [&](std::int64_t n) {
        return line_[(static_cast<std::size_t>(n) & (kCapacity - 1U)) * 2U + channel];
    };
    const float a = at(i - 1);
    const float b = at(i);
    const float c = at(i + 1);
    const float d = at(i + 2);
    return b + 0.5f * f * (c - a + f * (2.0f * a - 5.0f * b + 4.0f * c - d + f * (3.0f * (b - c) + d - a)));
}

double PitchShifter::bestJump(double from, int direction) const noexcept {
    const auto base = static_cast<std::int64_t>(from);
    const auto mono = [&](std::int64_t n) {
        const std::size_t i = (static_cast<std::size_t>(n) & (kCapacity - 1U)) * 2U;
        return line_[i] + line_[i + 1U];
    };
    const auto score = [&](int jump, int step) {
        double dot = 0.0;
        double energy = 1e-9;
        for (int n = 0; n < kCompareFrames; n += step) {
            const float a = mono(base + n);
            const float b = mono(base + n + direction * jump);
            dot += static_cast<double>(a) * b;
            energy += static_cast<double>(b) * b;
        }
        return dot / std::sqrt(energy);
    };
    int best = kMinJump;
    double bestScore = -1e30;
    for (int jump = kMinJump; jump <= kMaxJump; jump += 6) {
        if (const double s = score(jump, 4); s > bestScore) {
            bestScore = s;
            best = jump;
        }
    }
    bestScore = -1e30;
    const int middle = best;
    for (int jump = std::max(kMinJump, middle - 6); jump <= std::min(kMaxJump, middle + 6); ++jump) {
        if (const double s = score(jump, 1); s > bestScore) {
            bestScore = s;
            best = jump;
        }
    }
    return static_cast<double>(best);
}

void PitchShifter::processBlock(float* interleavedStereo, std::size_t frameCount) noexcept {
    if (interleavedStereo == nullptr || semitones_ == 0.0f) {
        return;
    }
    const double closest = kCompareFrames + 16.0 + std::max(0.0, ratio_ - 1.0) * kFadeFrames;
    const double farthest = closest + kMaxJump + 32.0;
    for (std::size_t i = 0; i < frameCount; ++i) {
        float& left = interleavedStereo[i * 2U];
        float& right = interleavedStereo[i * 2U + 1U];
        lowL_ += smooth_ * ((std::isfinite(left) ? left : 0.0f) - lowL_);
        lowR_ += smooth_ * ((std::isfinite(right) ? right : 0.0f) - lowR_);
        const std::size_t w = (static_cast<std::size_t>(written_) & (kCapacity - 1U)) * 2U;
        line_[w] = lowL_;
        line_[w + 1U] = lowR_;
        ++written_;

        if (fadeLeft_ == 0) {
            const double delay = static_cast<double>(written_) - readPos_;
            if (ratio_ > 1.0 && delay < closest) {
                fadePos_ = readPos_;
                readPos_ -= bestJump(readPos_, -1);
                fadeLeft_ = kFadeFrames;
            } else if (ratio_ < 1.0 && delay > farthest) {
                fadePos_ = readPos_;
                readPos_ += bestJump(readPos_, 1);
                fadeLeft_ = kFadeFrames;
            }
        }
        float outL = sampleAt(readPos_, 0);
        float outR = sampleAt(readPos_, 1);
        if (fadeLeft_ > 0) {
            const float old = static_cast<float>(fadeLeft_) / static_cast<float>(kFadeFrames);
            outL += old * (sampleAt(fadePos_, 0) - outL);
            outR += old * (sampleAt(fadePos_, 1) - outR);
            fadePos_ += ratio_;
            --fadeLeft_;
        }
        readPos_ += ratio_;
        left = outL;
        right = outR;
    }
}

} // namespace cutpro::audio
