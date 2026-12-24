#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace cutpro::media {

enum class VideoPixelFormat : std::uint8_t {
    NV12 = 0,   // 8-bit 4:2:0 semi-planar (Y plane + interleaved UV plane, 1.5 bytes/px)
    P010LE = 1, // 10-bit 4:2:0 semi-planar in 16-bit LE words (3.0 bytes/px)
};

enum class HwAccelMode : std::uint8_t {
    Auto = 0,         // Priority: D3D11VA -> QSV -> AMF -> Software
    ForceSoftware = 1,
    ForceD3D11VA = 2,
    ForceQSV = 3,
    ForceAMF = 4,
};

enum class ActiveDecodeBackend : std::uint8_t {
    None = 0,
    Software = 1,
    D3D11VA = 2,
    QSV = 3,
    AMF = 4,
};

// Immutable system-memory video frame payload (never stores uncompressed RGBA8).
struct VideoFrame {
    VideoPixelFormat format = VideoPixelFormat::NV12;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t strideY = 0;
    std::uint32_t strideUV = 0;
    std::vector<std::uint8_t> planeY;
    std::vector<std::uint8_t> planeUV;
    // 8-bit straight alpha, `width` bytes per row. Empty when the picture is opaque.
    std::vector<std::uint8_t> planeA;

    core::RationalTime pts{0, core::Rational{1, 1}};
    core::RationalTime duration{0, core::Rational{1, 1}};
    core::ColorSpace colorSpace = core::ColorSpace::bt709Limited();

    bool usedHardwareDecode = false;
    ActiveDecodeBackend backend = ActiveDecodeBackend::Software;

    [[nodiscard]] std::size_t byteSize() const noexcept {
        return planeY.size() + planeUV.size() + planeA.size();
    }
};

[[nodiscard]] constexpr const char* toString(ActiveDecodeBackend backend) noexcept {
    switch (backend) {
        case ActiveDecodeBackend::None: return "None";
        case ActiveDecodeBackend::Software: return "Software";
        case ActiveDecodeBackend::D3D11VA: return "D3D11VA";
        case ActiveDecodeBackend::QSV: return "QSV";
        case ActiveDecodeBackend::AMF: return "AMF";
    }
    return "Unknown";
}

} // namespace cutpro::media
