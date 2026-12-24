#include <cutpro/audio/dsp/fft.h>

#include <bit>
#include <cassert>
#include <cmath>
#include <numbers>
#include <utility>

namespace cutpro::audio {

Fft::Fft(std::size_t size) : bitReversed_(size), cos_(size / 2U), sin_(size / 2U) {
    assert(std::has_single_bit(size) && size >= 2U);
    const int bits = std::countr_zero(size);
    for (std::size_t i = 0; i < size; ++i) {
        std::uint32_t reversed = 0;
        for (int b = 0; b < bits; ++b) {
            reversed = (reversed << 1U) | static_cast<std::uint32_t>((i >> b) & 1U);
        }
        bitReversed_[i] = reversed;
    }
    for (std::size_t k = 0; k < size / 2U; ++k) {
        const double angle = 2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(size);
        cos_[k] = static_cast<float>(std::cos(angle));
        sin_[k] = static_cast<float>(-std::sin(angle));
    }
}

void Fft::transform(std::span<float> re, std::span<float> im, bool inverse) const noexcept {
    const std::size_t n = size();
    assert(re.size() == n && im.size() == n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t j = bitReversed_[i];
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    const float sign = inverse ? -1.0f : 1.0f;
    for (std::size_t len = 2; len <= n; len <<= 1U) {
        const std::size_t half = len / 2U;
        const std::size_t step = n / len;
        for (std::size_t base = 0; base < n; base += len) {
            for (std::size_t k = 0; k < half; ++k) {
                const float wr = cos_[k * step];
                const float wi = sin_[k * step] * sign;
                const std::size_t a = base + k;
                const std::size_t b = a + half;
                const float vr = re[b] * wr - im[b] * wi;
                const float vi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - vr;
                im[b] = im[a] - vi;
                re[a] += vr;
                im[a] += vi;
            }
        }
    }
    if (inverse) {
        const float scale = 1.0f / static_cast<float>(n);
        for (std::size_t i = 0; i < n; ++i) {
            re[i] *= scale;
            im[i] *= scale;
        }
    }
}

} // namespace cutpro::audio
