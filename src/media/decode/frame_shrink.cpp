#include "decode/frame_shrink.h"

#include <cstring>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define CUTPRO_SHRINK_SSE2 1
#endif

namespace cutpro::media {

void halvePlane8(const std::uint8_t* source, std::ptrdiff_t sourceStride, std::uint8_t* out, std::ptrdiff_t outStride,
                 std::uint32_t outColumns, std::uint32_t outRows, std::uint32_t components) noexcept {
    const std::size_t width = static_cast<std::size_t>(outColumns) * components; // Bytes of a result row
    for (std::uint32_t y = 0; y < outRows; ++y) {
        const std::uint8_t* a = source + static_cast<std::ptrdiff_t>(y) * 2 * sourceStride;
        const std::uint8_t* b = a + sourceStride;
        std::uint8_t* to = out + static_cast<std::ptrdiff_t>(y) * outStride;
        std::size_t x = 0;
#if defined(CUTPRO_SHRINK_SSE2)
        const __m128i low = _mm_set1_epi16(0x00FF);
        const __m128i two = _mm_set1_epi16(2);
        if (components == 1) {
            const auto sums = [&](std::size_t at) {
                const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + at));
                const __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + at));
                const __m128i s = _mm_add_epi16(_mm_add_epi16(_mm_and_si128(p, low), _mm_srli_epi16(p, 8)),
                                                _mm_add_epi16(_mm_and_si128(q, low), _mm_srli_epi16(q, 8)));
                return _mm_srli_epi16(_mm_add_epi16(s, two), 2);
            };
            for (; x + 16 <= width; x += 16) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(to + x), _mm_packus_epi16(sums(2 * x), sums(2 * x + 16)));
            }
        } else if (components == 2) {
            const __m128i ones = _mm_set1_epi16(1);
            const __m128i two32 = _mm_set1_epi32(2);
            // Four colour pairs as 16-bit values from 16 bytes of both rows
            const auto pairs = [&](std::size_t at) {
                const __m128i p = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + at));
                const __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + at));
                const __m128i first = _mm_madd_epi16(_mm_add_epi16(_mm_and_si128(p, low), _mm_and_si128(q, low)), ones);
                const __m128i second = _mm_madd_epi16(_mm_add_epi16(_mm_srli_epi16(p, 8), _mm_srli_epi16(q, 8)), ones);
                return _mm_or_si128(_mm_srli_epi32(_mm_add_epi32(first, two32), 2),
                                    _mm_slli_epi32(_mm_srli_epi32(_mm_add_epi32(second, two32), 2), 16));
            };
            for (; x + 16 <= width; x += 16) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(to + x), _mm_packus_epi16(pairs(2 * x), pairs(2 * x + 16)));
            }
        }
#endif
        for (; x < width; ++x) {
            const std::size_t at = (x / components) * 2 * components + x % components;
            to[x] = static_cast<std::uint8_t>((a[at] + a[at + components] + b[at] + b[at + components] + 2) >> 2);
        }
    }
}

void halvePlane16(const std::uint8_t* source, std::ptrdiff_t sourceStride, std::uint8_t* out, std::ptrdiff_t outStride,
                  std::uint32_t outColumns, std::uint32_t outRows, std::uint32_t components) noexcept {
    const std::size_t width = static_cast<std::size_t>(outColumns) * components;
    const auto sample = [](const std::uint8_t* row, std::size_t at) {
        std::uint16_t v = 0;
        std::memcpy(&v, row + at * 2, 2);
        return static_cast<std::uint32_t>(v);
    };
    for (std::uint32_t y = 0; y < outRows; ++y) {
        const std::uint8_t* a = source + static_cast<std::ptrdiff_t>(y) * 2 * sourceStride;
        const std::uint8_t* b = a + sourceStride;
        std::uint8_t* to = out + static_cast<std::ptrdiff_t>(y) * outStride;
        for (std::size_t x = 0; x < width; ++x) {
            const std::size_t at = (x / components) * 2 * components + x % components;
            const auto v = static_cast<std::uint16_t>(
                (sample(a, at) + sample(a, at + components) + sample(b, at) + sample(b, at + components) + 2U) >> 2U);
            std::memcpy(to + x * 2, &v, 2);
        }
    }
}

} // namespace cutpro::media
