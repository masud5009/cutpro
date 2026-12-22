#pragma once

#include <cutpro/core/result.h>
#include <cutpro/render/rhi/rhi_headers.h>

#include <array>
#include <cstdint>
#include <vector>

namespace cutpro::render {

struct ReadbackRgbaFrame {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t strideBytes = 0;
    std::vector<std::uint8_t> pixels; // Tightly packed top-down RGBA8 (4 bytes/px)

    [[nodiscard]] std::array<std::uint8_t, 4> pixelAt(std::uint32_t x,
                                                      std::uint32_t y) const noexcept {
        if (x >= width || y >= height) {
            return {0, 0, 0, 0};
        }
        const std::size_t idx =
            static_cast<std::size_t>(y) * strideBytes + static_cast<std::size_t>(x) * 4U;
        return {pixels[idx + 0], pixels[idx + 1], pixels[idx + 2], pixels[idx + 3]};
    }
};

class ReadbackHelper {
public:
    // Executes an offscreen GPU readback of `texture` (created with `UsedAsTransferSource`)
    // into a tightly packed top-down CPU `RGBA8` buffer.
    [[nodiscard]] static core::Result<ReadbackRgbaFrame> readbackTexture(QRhi* rhi,
                                                                         QRhiTexture* texture);
};

} // namespace cutpro::render
