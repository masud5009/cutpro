#pragma once

#include <cstddef>
#include <cstdint>

namespace cutpro::media {

// Averages blocks of 2 x 2 samples into one. `outColumns` and `outRows` count samples of the
// result, and `components` of them lie side by side (1: brightness, 2: colour pairs).
// Source rows hold at least `2 * outColumns` samples of each component, and there are at least
// `2 * outRows` of them.
void halvePlane8(const std::uint8_t* source, std::ptrdiff_t sourceStride, std::uint8_t* out, std::ptrdiff_t outStride,
                 std::uint32_t outColumns, std::uint32_t outRows, std::uint32_t components) noexcept;
void halvePlane16(const std::uint8_t* source, std::ptrdiff_t sourceStride, std::uint8_t* out, std::ptrdiff_t outStride,
                  std::uint32_t outColumns, std::uint32_t outRows, std::uint32_t components) noexcept;

} // namespace cutpro::media
