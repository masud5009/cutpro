#include <cutpro/audio/analysis/sound_sync.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace cutpro::audio {

namespace {

constexpr std::array<double, SoundPrint::kBands + 1U> kEdgesHz{120.0, 500.0, 1500.0, 4000.0, 9000.0};
constexpr double kMinOverlapSeconds = 2.0;

} // namespace

SoundPrint::SoundPrint() : window_(kFftSize), input_(kFftSize), re_(kFftSize), im_(kFftSize) {
    for (std::size_t n = 0; n < kFftSize; ++n) {
        window_[n] = static_cast<float>(
            0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / static_cast<double>(kFftSize)));
    }
}

void SoundPrint::addFrames(const float* interleavedStereo, std::size_t frameCount) {
    for (std::size_t i = 0; i < frameCount; ++i) {
        const float x = 0.5f * (interleavedStereo[i * 2U] + interleavedStereo[i * 2U + 1U]);
        input_[kFftSize - kHop + filled_] = std::isfinite(x) ? x : 0.0f;
        if (++filled_ == kHop) {
            filled_ = 0;
            analyzeStep();
            std::copy(input_.begin() + kHop, input_.end(), input_.begin());
        }
    }
}

void SoundPrint::analyzeStep() {
    if (static_cast<double>(length()) * kStepSeconds >= kMaxSeconds) {
        return;
    }
    for (std::size_t n = 0; n < kFftSize; ++n) {
        re_[n] = input_[n] * window_[n];
        im_[n] = 0.0f;
    }
    fft_.transform(re_, im_, false);
    for (std::size_t b = 0; b < kBands; ++b) {
        const auto lo = static_cast<std::size_t>(kEdgesHz[b] * kFftSize / kSampleRate);
        const auto hi = static_cast<std::size_t>(kEdgesHz[b + 1U] * kFftSize / kSampleRate);
        float power = 0.0f;
        for (std::size_t k = lo; k < hi; ++k) {
            power += re_[k] * re_[k] + im_[k] * im_[k];
        }
        changes_[b].push_back(std::log(power + 1e-4f));
    }
}

void SoundPrint::finish() {
    const std::size_t n = length();
    for (std::vector<float>& v : changes_) {
        double energy = 0.0;
        for (std::size_t i = n; i-- > 0;) {
            v[i] = i >= 2U ? v[i] - v[i - 2U] : 0.0f;
            energy += static_cast<double>(v[i]) * v[i];
        }
        const double deviation = n > 0 ? std::sqrt(energy / static_cast<double>(n)) : 0.0;
        for (float& x : v) {
            // Held within limits, so a single door slam does not outweigh everything else
            x = deviation > 1e-3 ? std::clamp(static_cast<float>(x / deviation), -3.0f, 3.0f) : 0.0f;
        }
        usable_ = usable_ || (deviation > 1e-3 && static_cast<double>(n) * kStepSeconds >= 1.0);
    }
}

std::optional<SoundMatch> matchSoundPrints(const SoundPrint& reference, const SoundPrint& other) {
    if (!reference.usable() || !other.usable()) {
        return std::nullopt;
    }
    const std::size_t na = reference.length();
    const std::size_t nb = other.length();
    const std::size_t size = std::bit_ceil(na + nb);
    const Fft fft(size);
    std::vector<float> re(size);
    std::vector<float> im(size);
    std::vector<float> sumRe(size, 0.0f);
    std::vector<float> sumIm(size, 0.0f);
    std::vector<double> energyA(na + 1U, 0.0);
    std::vector<double> energyB(nb + 1U, 0.0);
    for (std::size_t b = 0; b < SoundPrint::kBands; ++b) {
        const std::vector<float>& x = reference.band(b);
        const std::vector<float>& y = other.band(b);
        for (std::size_t i = 0; i < na; ++i) energyA[i + 1U] += static_cast<double>(x[i]) * x[i];
        for (std::size_t i = 0; i < nb; ++i) energyB[i + 1U] += static_cast<double>(y[i]) * y[i];
        // Both real signals in one transform: x + iy
        std::fill(re.begin(), re.end(), 0.0f);
        std::fill(im.begin(), im.end(), 0.0f);
        std::copy(x.begin(), x.end(), re.begin());
        std::copy(y.begin(), y.end(), im.begin());
        fft.transform(re, im, false);
        for (std::size_t k = 0; k < size; ++k) {
            const std::size_t m = (size - k) & (size - 1U);
            const float xr = 0.5f * (re[k] + re[m]);
            const float xi = 0.5f * (im[k] - im[m]);
            const float yr = 0.5f * (im[k] + im[m]);
            const float yi = 0.5f * (re[m] - re[k]);
            sumRe[k] += xr * yr + xi * yi; // X times the conjugate of Y
            sumIm[k] += xi * yr - xr * yi;
        }
    }
    fft.transform(sumRe, sumIm, true);
    for (std::size_t i = 0; i < na; ++i) energyA[i + 1U] += energyA[i];
    for (std::size_t i = 0; i < nb; ++i) energyB[i + 1U] += energyB[i];

    // Likeness at every shift, weighed by how long both were recording
    const auto shortest = static_cast<std::ptrdiff_t>(std::min(na, nb));
    const std::ptrdiff_t minOverlap = std::max<std::ptrdiff_t>(
        1, std::min(shortest / 2, static_cast<std::ptrdiff_t>(kMinOverlapSeconds / SoundPrint::kStepSeconds)));
    const std::ptrdiff_t firstShift = minOverlap - static_cast<std::ptrdiff_t>(nb);
    const std::ptrdiff_t lastShift = static_cast<std::ptrdiff_t>(na) - minOverlap;
    std::vector<float> score(static_cast<std::size_t>(lastShift - firstShift + 1));
    double squares = 0.0;
    for (std::ptrdiff_t shift = firstShift; shift <= lastShift; ++shift) {
        const auto a0 = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, shift));
        const auto a1 = static_cast<std::size_t>(
            std::min(static_cast<std::ptrdiff_t>(na), static_cast<std::ptrdiff_t>(nb) + shift));
        const auto b0 = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(a0) - shift);
        const std::size_t b1 = b0 + (a1 - a0);
        const double energy = (energyA[a1] - energyA[a0]) * (energyB[b1] - energyB[b0]);
        const auto at = static_cast<std::size_t>(shift < 0 ? shift + static_cast<std::ptrdiff_t>(size) : shift);
        const double s = energy > 1e-6 ? sumRe[at] / std::sqrt(energy) * std::sqrt(static_cast<double>(a1 - a0)) : 0.0;
        score[static_cast<std::size_t>(shift - firstShift)] = static_cast<float>(s);
        squares += s * s;
    }
    const auto best = static_cast<std::size_t>(std::max_element(score.begin(), score.end()) - score.begin());
    constexpr std::size_t kNear = 30; // 0.3 s around the peak belong to it
    float runnerUp = 0.0f;
    std::size_t others = 0;
    for (std::size_t i = 0; i < score.size(); ++i) {
        if (i + kNear < best || i > best + kNear) {
            runnerUp = std::max(runnerUp, score[i]);
            ++others;
        } else {
            squares -= static_cast<double>(score[i]) * score[i];
        }
    }
    const double chance = others > 0 ? std::sqrt(std::max(1e-12, squares / static_cast<double>(others))) : 1.0;
    SoundMatch match;
    match.strength = score[best] / chance;
    // Music on a loop matches itself at many shifts; none of them can be trusted
    if (match.strength < SoundMatch::kSureStrength || runnerUp > 0.95f * score[best]) {
        return std::nullopt;
    }
    double exact = static_cast<double>(static_cast<std::ptrdiff_t>(best) + firstShift);
    if (best > 0 && best + 1U < score.size()) {
        const double l = score[best - 1U];
        const double c = score[best];
        const double r = score[best + 1U];
        const double curve = l - 2.0 * c + r;
        exact += curve < -1e-9 ? std::clamp(0.5 * (l - r) / curve, -0.5, 0.5) : 0.0;
    }
    match.startsAfterSeconds = exact * SoundPrint::kStepSeconds;
    return match;
}

std::vector<std::optional<double>> alignBySound(std::span<const SoundPrint> prints, std::stop_token stop) {
    std::vector<std::optional<double>> starts(prints.size());
    const auto first = std::find_if(prints.begin(), prints.end(), [](const SoundPrint& p) { return p.usable(); });
    if (first == prints.end()) {
        return starts;
    }
    std::vector<std::size_t> placed{static_cast<std::size_t>(first - prints.begin())};
    starts[placed.front()] = 0.0;
    // Every newly placed recording gets one try with each of the remaining ones
    for (std::size_t p = 0; p < placed.size(); ++p) {
        for (std::size_t i = 0; i < prints.size(); ++i) {
            if (starts[i].has_value() || stop.stop_requested()) {
                continue;
            }
            if (const auto match = matchSoundPrints(prints[placed[p]], prints[i])) {
                starts[i] = *starts[placed[p]] + match->startsAfterSeconds;
                placed.push_back(i);
            }
        }
    }
    return starts;
}

} // namespace cutpro::audio
