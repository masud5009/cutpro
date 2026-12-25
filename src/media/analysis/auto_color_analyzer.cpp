#include <cutpro/media/analysis/auto_color_analyzer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace cutpro::media {

namespace {

constexpr std::uint32_t kMaxSamplesX = 256U;
constexpr std::uint32_t kMaxSamplesY = 144U;

struct YuvToRgbCoefficients {
    float crToR;
    float cbToG;
    float crToG;
    float cbToB;
};

[[nodiscard]] YuvToRgbCoefficients coefficientsFor(core::MatrixCoefficients m) noexcept {
    switch (m) {
        case core::MatrixCoefficients::BT601:
            return {1.402f, 0.344136286f, 0.714136286f, 1.772f};
        case core::MatrixCoefficients::BT2020NCL:
            return {1.4746f, 0.164553127f, 0.571353127f, 1.8814f};
        case core::MatrixCoefficients::BT709:
        case core::MatrixCoefficients::IdentityRGB:
        default:
            return {1.5748f, 0.187324273f, 0.468124273f, 1.8556f};
    }
}

} // namespace

core::AutoColorHistogram buildAutoColorHistogram(const VideoFrame& frame,
                                                 core::EvaluatedInputColor inputColor) noexcept {
    core::AutoColorHistogram hist;
    const bool is10Bit = frame.format == VideoPixelFormat::P010LE;
    const std::size_t bytes = is10Bit ? 2U : 1U;
    const std::size_t chromaW = (static_cast<std::size_t>(frame.width) + 1U) / 2U;
    const std::size_t chromaH = (static_cast<std::size_t>(frame.height) + 1U) / 2U;
    if (frame.width == 0U || frame.height == 0U || frame.strideY < frame.width * bytes ||
        frame.strideUV < chromaW * 2U * bytes ||
        frame.planeY.size() <
            static_cast<std::size_t>(frame.strideY) * (frame.height - 1U) + frame.width * bytes ||
        frame.planeUV.size() <
            static_cast<std::size_t>(frame.strideUV) * (chromaH - 1U) + chromaW * 2U * bytes) {
        return hist;
    }

    // Component as `0..1` of its full 8-bit or P010 code range
    const auto read = [bytes](const std::vector<std::uint8_t>& plane, std::size_t offset) noexcept {
        if (bytes == 1U) {
            return static_cast<float>(plane[offset]) / 255.0f;
        }
        const auto word = static_cast<std::uint32_t>(plane[offset]) |
                          (static_cast<std::uint32_t>(plane[offset + 1U]) << 8U);
        return static_cast<float>(word) / 65472.0f;
    };

    const bool fullRange = frame.colorSpace.range == core::ColorRange::Full;
    const float maxCode = is10Bit ? 1023.0f : 255.0f;
    const float codeScale = is10Bit ? 4.0f : 1.0f;
    const float lumaBlack = fullRange ? 0.0f : 16.0f * codeScale / maxCode;
    const float lumaGain = fullRange ? 1.0f : maxCode / (219.0f * codeScale);
    const float chromaZero = 128.0f * codeScale / maxCode;
    const float chromaGain = fullRange ? 1.0f : maxCode / (224.0f * codeScale);
    const YuvToRgbCoefficients k = coefficientsFor(frame.colorSpace.matrix);

    const std::uint32_t samplesX = std::min(frame.width, kMaxSamplesX);
    const std::uint32_t samplesY = std::min(frame.height, kMaxSamplesY);
    for (std::uint32_t sy = 0; sy < samplesY; ++sy) {
        const std::size_t py =
            (static_cast<std::size_t>(sy) * 2U + 1U) * frame.height / (2U * samplesY);
        const std::size_t rowY = py * frame.strideY;
        const std::size_t rowUV = (py / 2U) * frame.strideUV;
        for (std::uint32_t sx = 0; sx < samplesX; ++sx) {
            const std::size_t px =
                (static_cast<std::size_t>(sx) * 2U + 1U) * frame.width / (2U * samplesX);
            const std::size_t uv = rowUV + (px / 2U) * 2U * bytes;
            const float y = inputColor.active()
                                ? ((read(frame.planeY, rowY + px * bytes) - lumaBlack) * lumaGain)
                                : std::clamp(
                                      (read(frame.planeY, rowY + px * bytes) - lumaBlack) * lumaGain,
                                      0.0f,
                                      1.0f);
            const float cb = (read(frame.planeUV, uv) - chromaZero) * chromaGain;
            const float cr = (read(frame.planeUV, uv + bytes) - chromaZero) * chromaGain;
            core::Vec3 rgb{
                y + k.crToR * cr,
                y - k.cbToG * cb - k.crToG * cr,
                y + k.cbToB * cb,
            };
            if (inputColor.active()) {
                rgb = core::evaluateInputColorTransform(
                    rgb, inputColor.profile, inputColor.exposureEv);
            }
            hist.addSample(rgb);
        }
    }
    return hist;
}

core::AutoColorCorrection computeAutoColorCorrection(
    const VideoFrame& frame,
    core::EvaluatedInputColor inputColor) noexcept {
    return core::computeAutoColorCorrection(buildAutoColorHistogram(frame, inputColor));
}

} // namespace cutpro::media
