#include <cutpro/audio/analysis/beat_detector.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::audio {

namespace {

constexpr double kFramesPerSecond = static_cast<double>(core::BeatGrid::kSampleRate) / 512.0;
constexpr double kMinBpm = 60.0;
constexpr double kMaxBpm = 190.0;

} // namespace

BeatDetector::BeatDetector()
    : window_(kFftSize), input_(kFftSize), re_(kFftSize), im_(kFftSize), previousBands_(kBands) {
    for (std::size_t n = 0; n < kFftSize; ++n) {
        window_[n] = static_cast<float>(
            0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / kFftSize));
    }
    // Bands of equal musical width from 40 Hz to 14 kHz
    for (std::size_t b = 0; b <= kBands; ++b) {
        const double hz = 40.0 * std::pow(350.0, static_cast<double>(b) / kBands);
        const auto bin = static_cast<std::size_t>(hz * kFftSize / core::BeatGrid::kSampleRate);
        bandEdges_.push_back(std::max(bin, bandEdges_.empty() ? 1U : bandEdges_.back() + 1U));
    }
}

void BeatDetector::addFrames(const float* interleavedStereo, std::size_t frameCount) {
    for (std::size_t i = 0; i < frameCount; ++i) {
        const float x = 0.5f * (interleavedStereo[i * 2U] + interleavedStereo[i * 2U + 1U]);
        input_[kFftSize - kHop + filled_] = std::isfinite(x) ? x : 0.0f;
        if (++filled_ == kHop) {
            filled_ = 0;
            analyzeFrame();
            std::copy(input_.begin() + kHop, input_.end(), input_.begin());
        }
    }
}

void BeatDetector::analyzeFrame() {
    for (std::size_t n = 0; n < kFftSize; ++n) {
        re_[n] = input_[n] * window_[n];
        im_[n] = 0.0f;
    }
    fft_.transform(re_, im_, false);
    float rise = 0.0f;
    for (std::size_t b = 0; b < kBands; ++b) {
        float power = 0.0f;
        for (std::size_t k = bandEdges_[b]; k < bandEdges_[b + 1U]; ++k) {
            power += re_[k] * re_[k] + im_[k] * im_[k];
        }
        const float level = std::log10(1.0f + 10.0f * std::sqrt(power));
        rise += std::max(0.0f, level - previousBands_[b]);
        previousBands_[b] = level;
    }
    onsets_.push_back(onsets_.empty() ? 0.0f : rise);
}

std::optional<core::BeatGrid> BeatDetector::finish() const {
    const std::size_t n = onsets_.size();
    if (static_cast<double>(n) < 3.0 * kFramesPerSecond) {
        return std::nullopt;
    }

    // Take away the local average, then bring to unit variance
    std::vector<double> onset(n);
    constexpr std::size_t kHalf = 24;
    double running = 0.0;
    std::vector<double> sums(n + 1U, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        sums[i + 1U] = sums[i] + onsets_[i];
    }
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t lo = i >= kHalf ? i - kHalf : 0U;
        const std::size_t hi = std::min(n, i + kHalf + 1U);
        const double mean = (sums[hi] - sums[lo]) / static_cast<double>(hi - lo);
        onset[i] = std::max(0.0, onsets_[i] - mean);
        running += onset[i] * onset[i];
    }
    const double deviation = std::sqrt(running / static_cast<double>(n));
    if (deviation < 1e-3) {
        return std::nullopt;
    }
    for (double& o : onset) {
        o /= deviation;
    }

    // Tempo: how well the onsets match themselves one beat later, also two and four beats later,
    // with a mild preference for tempos near 120
    const auto correlation = [&](double lag) {
        const auto whole = static_cast<std::size_t>(lag);
        const double f = lag - static_cast<double>(whole);
        if (whole + 2U >= n) {
            return 0.0;
        }
        double sum = 0.0;
        for (std::size_t i = 0; i + whole + 1U < n; ++i) {
            sum += onset[i] * ((1.0 - f) * onset[i + whole] + f * onset[i + whole + 1U]);
        }
        return sum / static_cast<double>(n - whole);
    };
    double bestBpm = 0.0;
    double bestScore = 0.0;
    double bestRaw = 0.0;
    const auto tryTempo = [&](double bpm) {
        const double lag = 60.0 * kFramesPerSecond / bpm;
        const double raw = correlation(lag);
        const double octaves = std::log2(bpm / 120.0) / 1.0;
        const double score = (raw + 0.5 * correlation(2.0 * lag) + 0.25 * correlation(4.0 * lag)) *
                             std::exp(-0.5 * octaves * octaves);
        if (score > bestScore) {
            bestScore = score;
            bestBpm = bpm;
            bestRaw = raw;
        }
    };
    for (double bpm = kMinBpm; bpm <= kMaxBpm; bpm *= 1.01) {
        tryTempo(bpm);
    }
    const double coarse = bestBpm;
    for (double bpm = coarse * 0.985; bpm <= coarse * 1.015; bpm += 0.1) {
        tryTempo(bpm);
    }
    const double self = correlation(0.0);
    if (bestBpm <= 0.0 || self <= 0.0 || bestRaw / self < 0.12) {
        return std::nullopt;
    }

    // Best chain of beats: strong onsets, spaced close to one beat apart
    const double period = 60.0 * kFramesPerSecond / bestBpm;
    constexpr double kTightness = 100.0;
    std::vector<double> score(n);
    std::vector<std::ptrdiff_t> previous(n, -1);
    for (std::size_t i = 0; i < n; ++i) {
        double best = 0.0;
        const auto from = static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(2.0 * period);
        const auto to = static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(0.5 * period);
        for (std::ptrdiff_t j = std::max<std::ptrdiff_t>(0, from); j <= to; ++j) {
            const double stretch =
                std::log((static_cast<double>(i) - static_cast<double>(j)) / period);
            const double s = score[static_cast<std::size_t>(j)] - kTightness * stretch * stretch;
            if (s > best) {
                best = s;
                previous[i] = j;
            }
        }
        score[i] = onset[i] + best;
    }
    const auto tail = score.end() - static_cast<std::ptrdiff_t>(
                                        std::min<std::size_t>(n, static_cast<std::size_t>(period) + 1U));
    std::vector<std::size_t> beats;
    for (std::ptrdiff_t at = std::max_element(tail, score.end()) - score.begin(); at >= 0;
         at = previous[static_cast<std::size_t>(at)]) {
        beats.push_back(static_cast<std::size_t>(at));
    }
    std::reverse(beats.begin(), beats.end());

    // Leave out beats placed in silence before the first or after the last note
    const auto strongNear = [&](std::size_t at) {
        double peak = 0.0;
        for (std::size_t i = at >= 3U ? at - 3U : 0U; i < std::min(n, at + 4U); ++i) {
            peak = std::max(peak, onset[i]);
        }
        return peak > 0.5;
    };
    while (!beats.empty() && !strongNear(beats.back())) {
        beats.pop_back();
    }
    while (!beats.empty() && !strongNear(beats.front())) {
        beats.erase(beats.begin());
    }
    // Notes must stand out in absolute terms too; ripples of a held tone do not count
    double rise = 0.0;
    for (const std::size_t at : beats) {
        rise += onset[at] * deviation;
    }
    if (beats.size() < 4U || rise / static_cast<double>(beats.size()) < 0.3) {
        return std::nullopt;
    }

    core::BeatGrid grid;
    grid.bpm = std::round(bestBpm * 10.0) / 10.0;
    for (const std::size_t at : beats) {
        // Peak position between hops, then from analysis frame to time: the frame with the biggest
        // rise is the one whose window centre has just passed the onset
        double shift = 0.0;
        if (at > 0U && at + 1U < n) {
            const double a = onset[at - 1U];
            const double b = onset[at];
            const double c = onset[at + 1U];
            const double curve = a - 2.0 * b + c;
            if (curve < -1e-9) {
                shift = std::clamp(0.5 * (a - c) / curve, -0.5, 0.5);
            }
        }
        const double sample = (static_cast<double>(at) + shift) * kHop;
        grid.beatSamples.push_back(std::max<std::int64_t>(0, std::llround(sample)));
        if (grid.beatSamples.size() == core::BeatGrid::kMaxBeats) {
            break;
        }
    }
    grid.beatSamples.erase(std::unique(grid.beatSamples.begin(), grid.beatSamples.end()),
                           grid.beatSamples.end());
    return grid;
}

} // namespace cutpro::audio
