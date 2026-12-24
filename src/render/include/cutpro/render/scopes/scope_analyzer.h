#pragma once

#include <cutpro/core/result.h>
#include <cutpro/render/passes/compositor.h>
#include <cutpro/render/rhi/readback_helper.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace cutpro::render {

struct SmpteVectorTarget {
    const char* label = "";
    float r75 = 0.0f;
    float g75 = 0.0f;
    float b75 = 0.0f;
    float cb = 0.0f;    // Rec.709 Cb in [-0.5, +0.5]
    float cr = 0.0f;    // Rec.709 Cr in [-0.5, +0.5]
    float normX = 0.5f; // [0.0 .. 1.0] (`Cb + 0.5`)
    float normY = 0.5f; // [0.0 .. 1.0] (`Cr + 0.5`, `+Cr` up)
    int binX = 64;      // [0 .. 127]
    int binY = 64;      // [0 .. 127]
};

struct SkinToneILine {
    float dirCb = -0.544639f;  // cos(123 deg)
    float dirCr = 0.838671f;   // sin(123 deg)
    float endNormX = 0.2549f;  // 0.5 + 0.45 * dirCb
    float endNormY = 0.8774f;  // 0.5 + 0.45 * dirCr
};

struct ScopeFrameData {
    static constexpr std::uint32_t kSampleWidth = 320U;
    static constexpr std::uint32_t kSampleHeight = 180U;
    static constexpr std::uint32_t kWaveformWidth = 256U;
    static constexpr std::uint32_t kWaveformHeight = 128U;
    static constexpr std::uint32_t kParadeChannelWidth = 96U;
    static constexpr std::uint32_t kParadeHeight = 128U;
    static constexpr std::uint32_t kVectorscopeSize = 128U;
    static constexpr std::size_t kHistogramBins = 256U;

    std::uint32_t analyzedWidth = 0;
    std::uint32_t analyzedHeight = 0;
    std::uint32_t totalSamples = 0;

    // Waveform (Rec.709 Luma): `256 x 128`, row `0` = `0 IRE` (bottom) .. row `127` = `100 IRE` (top).
    std::vector<std::uint8_t> waveformLuma;

    // RGB Parade: 3 separate `96 x 128` grids (`R | G | B`), row `0` = `0%` .. row `127` = `100%`.
    std::vector<std::uint8_t> paradeR;
    std::vector<std::uint8_t> paradeG;
    std::vector<std::uint8_t> paradeB;

    // Vectorscope: `128 x 128` Cb/Cr density (`binX = Cb + 0.5`, `binY = Cr + 0.5`).
    std::vector<std::uint8_t> vectorscope;

    // 256-bin Histogram (both exact sample counts and peak-normalized `[0.0 .. 1.0]` curves).
    std::array<std::uint32_t, kHistogramBins> histCountR{};
    std::array<std::uint32_t, kHistogramBins> histCountG{};
    std::array<std::uint32_t, kHistogramBins> histCountB{};
    std::array<std::uint32_t, kHistogramBins> histCountLuma{};

    std::array<float, kHistogramBins> histNormR{};
    std::array<float, kHistogramBins> histNormG{};
    std::array<float, kHistogramBins> histNormB{};
    std::array<float, kHistogramBins> histNormLuma{};

    [[nodiscard]] std::uint8_t waveformAt(std::uint32_t colX,
                                          std::uint32_t ireBin) const noexcept {
        if (colX >= kWaveformWidth || ireBin >= kWaveformHeight ||
            waveformLuma.size() != kWaveformWidth * kWaveformHeight) {
            return 0U;
        }
        return waveformLuma[static_cast<std::size_t>(ireBin) * kWaveformWidth + colX];
    }

    [[nodiscard]] std::uint8_t vectorscopeAt(std::uint32_t binCb,
                                             std::uint32_t binCr) const noexcept {
        if (binCb >= kVectorscopeSize || binCr >= kVectorscopeSize ||
            vectorscope.size() != kVectorscopeSize * kVectorscopeSize) {
            return 0U;
        }
        return vectorscope[static_cast<std::size_t>(binCr) * kVectorscopeSize + binCb];
    }
};

// Bounded-memory real-time video scope analyzer operating on `320x180` downsampled frames.
// Reuses internal accumulation buffers across frames for zero per-frame heap churn.
class ScopeAnalyzer {
public:
    ScopeAnalyzer();

    // Computes Waveform, RGB Parade, Vectorscope, and Histogram from `frame`
    // (automatically downsampling to `320x180` if `frame` exceeds `320x180`).
    void analyzeRgbaFrameInto(const ReadbackRgbaFrame& frame, ScopeFrameData& outData);
    [[nodiscard]] ScopeFrameData analyzeRgbaFrame(const ReadbackRgbaFrame& frame);

    // GPU downsampled `320x180` scope evaluation via `Compositor` (`QRhi` offscreen pass).
    [[nodiscard]] core::Result<ScopeFrameData> analyzeDescriptorOffscreen(
        Compositor& compositor,
        const RenderFrameDescriptor& fullDescriptor);

    // Exact Rec.709 SMPTE 75% Color Bar target coordinates (`R, Mg, B, Cy, G, Yl`).
    [[nodiscard]] static std::array<SmpteVectorTarget, 6> smpte75Targets() noexcept;

    // Standard `123 deg` skin-tone I-line reference endpoint on the Vectorscope.
    [[nodiscard]] static SkinToneILine skinToneILine() noexcept;

private:
    std::mutex mutex_;
    std::vector<std::uint8_t> downsampledRgba_;
    std::vector<std::uint32_t> waveCounts_;
    std::vector<std::uint32_t> paradeCountsR_;
    std::vector<std::uint32_t> paradeCountsG_;
    std::vector<std::uint32_t> paradeCountsB_;
    std::vector<std::uint32_t> vectorCounts_;
};

} // namespace cutpro::render
