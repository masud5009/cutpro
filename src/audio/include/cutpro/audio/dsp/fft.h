#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace cutpro::audio {

// In-place radix-2 complex FFT of one power-of-two size. Tables are built once in the constructor;
// `transform` does not allocate.
class Fft {
public:
    explicit Fft(std::size_t size);

    [[nodiscard]] std::size_t size() const noexcept { return bitReversed_.size(); }

    // `re` and `im` must both hold `size()` values. The inverse is scaled by 1 / size.
    void transform(std::span<float> re, std::span<float> im, bool inverse) const noexcept;

private:
    std::vector<std::uint32_t> bitReversed_;
    std::vector<float> cos_;
    std::vector<float> sin_;
};

} // namespace cutpro::audio
