#pragma once

#include <cutpro/core/result.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <stop_token>
#include <vector>

namespace cutpro::ai {

// A decoded still picture, 8-bit sRGB with straight alpha, rows top to bottom without padding.
struct Picture {
    // Larger pictures are refused so an edit stays within the memory budget
    static constexpr std::uint64_t kMaxPixels = 64ULL * 1000ULL * 1000ULL;

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;

    Picture() = default;
    Picture(std::uint32_t w, std::uint32_t h) : width(w), height(h), rgba(static_cast<std::size_t>(w) * h * 4U, 255) {}

    [[nodiscard]] bool empty() const noexcept { return width == 0 || height == 0; }
    [[nodiscard]] std::uint8_t* row(std::uint32_t y) noexcept { return rgba.data() + static_cast<std::size_t>(y) * width * 4U; }
    [[nodiscard]] const std::uint8_t* row(std::uint32_t y) const noexcept { return rgba.data() + static_cast<std::size_t>(y) * width * 4U; }
    [[nodiscard]] bool hasTransparency() const noexcept;
};

struct PictureRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] friend bool operator==(const PictureRect&, const PictureRect&) noexcept = default;
};

// One channel of a picture (or a mask) as floats.
struct Plane {
    int width = 0;
    int height = 0;
    std::vector<float> v;

    Plane() = default;
    Plane(int w, int h, float fill = 0.0f) : width(w), height(h), v(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), fill) {}

    [[nodiscard]] float& at(int x, int y) noexcept { return v[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]; }
    [[nodiscard]] float at(int x, int y) const noexcept { return v[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]; }
    [[nodiscard]] float clamped(int x, int y) const noexcept { return at(std::clamp(x, 0, width - 1), std::clamp(y, 0, height - 1)); }
    [[nodiscard]] float sample(float x, float y) const noexcept; // Bilinear, pixel centres at whole numbers
};

using PictureProgress = std::function<void(double)>;

// Runs `work(first, last)` over [0, count) on a few threads. The split does not change the result
// as long as the items are independent.
void parallelFor(int count, const std::function<void(int, int)>& work);

void boxBlur(Plane& plane, int radius);
void gaussianBlur(Plane& plane, float sigma); // Three box blurs
// Smooths `input` but keeps the edges of `guide` (values around [0 .. 1])
[[nodiscard]] Plane guidedFilter(const Plane& guide, const Plane& input, int radius, float epsilon);
[[nodiscard]] Plane resizePlane(const Plane& plane, int width, int height); // Area average down, bilinear up

[[nodiscard]] Picture cropPicture(const Picture& picture, const PictureRect& rect);
// Lanczos in linear steps per axis; averages correctly when it shrinks and respects transparency
[[nodiscard]] Picture resizePicture(const Picture& picture, std::uint32_t width, std::uint32_t height);
// The best enlargement that works without a model: Lanczos, then the details are pulled back
// towards the original and the edges are tightened without halos
[[nodiscard]] Picture enlargePicture(const Picture& picture, std::uint32_t width, std::uint32_t height, std::stop_token stop = {});

// Brightness [0 .. 1] of the picture, optionally of a smaller copy
[[nodiscard]] Plane lumaPlane(const Picture& picture);

[[nodiscard]] core::Result<void> checkPicture(const Picture& picture);

} // namespace cutpro::ai
