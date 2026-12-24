#include <cutpro/render/scopes/scope_analyzer.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::render {

namespace {

[[nodiscard]] SmpteVectorTarget buildSmpteTarget(const char* label,
                                                 float r75,
                                                 float g75,
                                                 float b75) noexcept {
    const float y = 0.2126f * r75 + 0.7152f * g75 + 0.0722f * b75;
    const float cb = (b75 - y) / 1.8556f;
    const float cr = (r75 - y) / 1.5748f;
    const float nx = std::clamp(cb + 0.5f, 0.0f, 1.0f);
    const float ny = std::clamp(cr + 0.5f, 0.0f, 1.0f);
    const int bx = std::clamp(
        static_cast<int>(std::lround(nx * static_cast<float>(ScopeFrameData::kVectorscopeSize - 1U))),
        0,
        static_cast<int>(ScopeFrameData::kVectorscopeSize - 1U));
    const int by = std::clamp(
        static_cast<int>(std::lround(ny * static_cast<float>(ScopeFrameData::kVectorscopeSize - 1U))),
        0,
        static_cast<int>(ScopeFrameData::kVectorscopeSize - 1U));
    return SmpteVectorTarget{label, r75, g75, b75, cb, cr, nx, ny, bx, by};
}

void toneMapDensityGrid(const std::vector<std::uint32_t>& counts,
                        float refPeakCount,
                        std::vector<std::uint8_t>& outBytes) {
    outBytes.resize(counts.size());
    const float safeRef = std::max(1.0f, refPeakCount);
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const std::uint32_t c = counts[i];
        if (c == 0U) {
            outBytes[i] = 0U;
        } else {
            // Phosphor-style `sqrt` compression so single-scanline traces and dense bars
            // are both clearly legible without clipping subtle detail.
            const float norm = std::clamp(static_cast<float>(c) / safeRef, 0.0f, 1.0f);
            const float mapped = std::pow(norm, 0.45f);
            const auto byteVal = static_cast<int>(std::lround(36.0f + mapped * 219.0f));
            outBytes[i] = static_cast<std::uint8_t>(std::clamp(byteVal, 1, 255));
        }
    }
}

} // namespace

ScopeAnalyzer::ScopeAnalyzer() {
    downsampledRgba_.resize(
        static_cast<std::size_t>(ScopeFrameData::kSampleWidth) *
        ScopeFrameData::kSampleHeight * 4U);
    waveCounts_.resize(
        static_cast<std::size_t>(ScopeFrameData::kWaveformWidth) *
        ScopeFrameData::kWaveformHeight);
    paradeCountsR_.resize(
        static_cast<std::size_t>(ScopeFrameData::kParadeChannelWidth) *
        ScopeFrameData::kParadeHeight);
    paradeCountsG_.resize(paradeCountsR_.size());
    paradeCountsB_.resize(paradeCountsR_.size());
    vectorCounts_.resize(
        static_cast<std::size_t>(ScopeFrameData::kVectorscopeSize) *
        ScopeFrameData::kVectorscopeSize);
}

std::array<SmpteVectorTarget, 6> ScopeAnalyzer::smpte75Targets() noexcept {
    return {{
        buildSmpteTarget("R",  0.75f, 0.00f, 0.00f),
        buildSmpteTarget("Mg", 0.75f, 0.00f, 0.75f),
        buildSmpteTarget("B",  0.00f, 0.00f, 0.75f),
        buildSmpteTarget("Cy", 0.00f, 0.75f, 0.75f),
        buildSmpteTarget("G",  0.00f, 0.75f, 0.00f),
        buildSmpteTarget("Yl", 0.75f, 0.75f, 0.00f),
    }};
}

SkinToneILine ScopeAnalyzer::skinToneILine() noexcept {
    constexpr float kAngleRad = 123.0f * (std::numbers::pi_v<float> / 180.0f);
    const float dCb = std::cos(kAngleRad);
    const float dCr = std::sin(kAngleRad);
    return SkinToneILine{
        dCb,
        dCr,
        0.5f + 0.45f * dCb,
        0.5f + 0.45f * dCr,
    };
}

void ScopeAnalyzer::analyzeRgbaFrameInto(const ReadbackRgbaFrame& frame, ScopeFrameData& outData) {
    outData.histCountR.fill(0U);
    outData.histCountG.fill(0U);
    outData.histCountB.fill(0U);
    outData.histCountLuma.fill(0U);
    outData.histNormR.fill(0.0f);
    outData.histNormG.fill(0.0f);
    outData.histNormB.fill(0.0f);
    outData.histNormLuma.fill(0.0f);

    if (frame.width == 0 || frame.height == 0 || frame.pixels.empty()) {
        outData.analyzedWidth = 0;
        outData.analyzedHeight = 0;
        outData.totalSamples = 0;
        outData.waveformLuma.assign(
            ScopeFrameData::kWaveformWidth * ScopeFrameData::kWaveformHeight, 0U);
        outData.paradeR.assign(
            ScopeFrameData::kParadeChannelWidth * ScopeFrameData::kParadeHeight, 0U);
        outData.paradeG = outData.paradeR;
        outData.paradeB = outData.paradeR;
        outData.vectorscope.assign(
            ScopeFrameData::kVectorscopeSize * ScopeFrameData::kVectorscopeSize, 0U);
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    const std::uint8_t* samplePixels = frame.pixels.data();
    std::uint32_t sampleW = frame.width;
    std::uint32_t sampleH = frame.height;
    std::uint32_t sampleStride =
        (frame.strideBytes >= frame.width * 4U) ? frame.strideBytes : (frame.width * 4U);

    // Downsample frames larger than `320x180` into reusable `downsampledRgba_` scratch buffer
    if (frame.width > ScopeFrameData::kSampleWidth ||
        frame.height > ScopeFrameData::kSampleHeight) {
        const std::uint32_t inStride = sampleStride;
        sampleW = ScopeFrameData::kSampleWidth;
        sampleH = ScopeFrameData::kSampleHeight;
        sampleStride = sampleW * 4U;

        for (std::uint32_t y = 0; y < sampleH; ++y) {
            const std::uint32_t srcY =
                (y * frame.height + sampleH / 2U) / sampleH;
            const std::uint32_t clampedSrcY = std::min(srcY, frame.height - 1U);
            const std::uint8_t* srcRow =
                frame.pixels.data() + static_cast<std::size_t>(clampedSrcY) * inStride;
            std::uint8_t* dstRow =
                downsampledRgba_.data() + static_cast<std::size_t>(y) * sampleStride;

            for (std::uint32_t x = 0; x < sampleW; ++x) {
                const std::uint32_t srcX =
                    (x * frame.width + sampleW / 2U) / sampleW;
                const std::uint32_t clampedSrcX = std::min(srcX, frame.width - 1U);
                const std::size_t sOff = static_cast<std::size_t>(clampedSrcX) * 4U;
                const std::size_t dOff = static_cast<std::size_t>(x) * 4U;
                dstRow[dOff + 0] = srcRow[sOff + 0];
                dstRow[dOff + 1] = srcRow[sOff + 1];
                dstRow[dOff + 2] = srcRow[sOff + 2];
                dstRow[dOff + 3] = srcRow[sOff + 3];
            }
        }
        samplePixels = downsampledRgba_.data();
    }

    outData.analyzedWidth = sampleW;
    outData.analyzedHeight = sampleH;
    outData.totalSamples = sampleW * sampleH;

    std::fill(waveCounts_.begin(), waveCounts_.end(), 0U);
    std::fill(paradeCountsR_.begin(), paradeCountsR_.end(), 0U);
    std::fill(paradeCountsG_.begin(), paradeCountsG_.end(), 0U);
    std::fill(paradeCountsB_.begin(), paradeCountsB_.end(), 0U);
    std::fill(vectorCounts_.begin(), vectorCounts_.end(), 0U);

    constexpr float kInv255 = 1.0f / 255.0f;
    constexpr int kWaveMaxRow = static_cast<int>(ScopeFrameData::kWaveformHeight - 1U);
    constexpr int kParadeMaxRow = static_cast<int>(ScopeFrameData::kParadeHeight - 1U);
    constexpr int kVecMaxBin = static_cast<int>(ScopeFrameData::kVectorscopeSize - 1U);

    for (std::uint32_t y = 0; y < sampleH; ++y) {
        const std::uint8_t* rowPtr =
            samplePixels + static_cast<std::size_t>(y) * sampleStride;

        for (std::uint32_t x = 0; x < sampleW; ++x) {
            const std::uint8_t r8 = rowPtr[x * 4U + 0];
            const std::uint8_t g8 = rowPtr[x * 4U + 1];
            const std::uint8_t b8 = rowPtr[x * 4U + 2];

            const float rf = static_cast<float>(r8) * kInv255;
            const float gf = static_cast<float>(g8) * kInv255;
            const float bf = static_cast<float>(b8) * kInv255;

            const float luma = std::clamp(0.2126f * rf + 0.7152f * gf + 0.0722f * bf, 0.0f, 1.0f);
            const auto luma8 = static_cast<std::uint8_t>(
                std::clamp(static_cast<int>(std::lround(luma * 255.0f)), 0, 255));

            // 1. Histogram
            ++outData.histCountR[r8];
            ++outData.histCountG[g8];
            ++outData.histCountB[b8];
            ++outData.histCountLuma[luma8];

            // 2. Waveform (Luma)
            const std::uint32_t waveCol =
                std::min<std::uint32_t>((x * ScopeFrameData::kWaveformWidth) / sampleW,
                                        ScopeFrameData::kWaveformWidth - 1U);
            const int waveRow = std::clamp(
                static_cast<int>(std::lround(luma * static_cast<float>(kWaveMaxRow))),
                0,
                kWaveMaxRow);
            ++waveCounts_[static_cast<std::size_t>(waveRow) * ScopeFrameData::kWaveformWidth +
                          waveCol];

            // 3. RGB Parade
            const std::uint32_t paradeCol =
                std::min<std::uint32_t>((x * ScopeFrameData::kParadeChannelWidth) / sampleW,
                                        ScopeFrameData::kParadeChannelWidth - 1U);
            const int rRow = std::clamp(
                static_cast<int>(std::lround(rf * static_cast<float>(kParadeMaxRow))),
                0,
                kParadeMaxRow);
            const int gRow = std::clamp(
                static_cast<int>(std::lround(gf * static_cast<float>(kParadeMaxRow))),
                0,
                kParadeMaxRow);
            const int bRow = std::clamp(
                static_cast<int>(std::lround(bf * static_cast<float>(kParadeMaxRow))),
                0,
                kParadeMaxRow);
            ++paradeCountsR_[static_cast<std::size_t>(rRow) *
                                 ScopeFrameData::kParadeChannelWidth +
                             paradeCol];
            ++paradeCountsG_[static_cast<std::size_t>(gRow) *
                                 ScopeFrameData::kParadeChannelWidth +
                             paradeCol];
            ++paradeCountsB_[static_cast<std::size_t>(bRow) *
                                 ScopeFrameData::kParadeChannelWidth +
                             paradeCol];

            // 4. Vectorscope (Rec.709 Cb / Cr)
            const float cb = (bf - luma) / 1.8556f;
            const float cr = (rf - luma) / 1.5748f;
            const int vecX = std::clamp(
                static_cast<int>(std::lround((cb + 0.5f) * static_cast<float>(kVecMaxBin))),
                0,
                kVecMaxBin);
            const int vecY = std::clamp(
                static_cast<int>(std::lround((cr + 0.5f) * static_cast<float>(kVecMaxBin))),
                0,
                kVecMaxBin);
            ++vectorCounts_[static_cast<std::size_t>(vecY) * ScopeFrameData::kVectorscopeSize +
                            static_cast<std::size_t>(vecX)];
        }
    }

    const float colAvgHeight = static_cast<float>(sampleH) * 0.35f;
    toneMapDensityGrid(waveCounts_, colAvgHeight, outData.waveformLuma);
    toneMapDensityGrid(paradeCountsR_, colAvgHeight, outData.paradeR);
    toneMapDensityGrid(paradeCountsG_, colAvgHeight, outData.paradeG);
    toneMapDensityGrid(paradeCountsB_, colAvgHeight, outData.paradeB);

    const float vecPeak = static_cast<float>(
        *std::max_element(vectorCounts_.begin(), vectorCounts_.end()));
    toneMapDensityGrid(
        vectorCounts_, std::max(4.0f, vecPeak * 0.35f), outData.vectorscope);

    auto normalizeHist = [](const std::array<std::uint32_t, ScopeFrameData::kHistogramBins>& src,
                            std::array<float, ScopeFrameData::kHistogramBins>& dst) noexcept {
        const std::uint32_t maxVal = *std::max_element(src.begin(), src.end());
        if (maxVal == 0U) {
            dst.fill(0.0f);
            return;
        }
        const float invMax = 1.0f / static_cast<float>(maxVal);
        for (std::size_t i = 0; i < ScopeFrameData::kHistogramBins; ++i) {
            dst[i] = static_cast<float>(src[i]) * invMax;
        }
    };

    normalizeHist(outData.histCountR, outData.histNormR);
    normalizeHist(outData.histCountG, outData.histNormG);
    normalizeHist(outData.histCountB, outData.histNormB);
    normalizeHist(outData.histCountLuma, outData.histNormLuma);
}

ScopeFrameData ScopeAnalyzer::analyzeRgbaFrame(const ReadbackRgbaFrame& frame) {
    ScopeFrameData out;
    analyzeRgbaFrameInto(frame, out);
    return out;
}

core::Result<ScopeFrameData> ScopeAnalyzer::analyzeDescriptorOffscreen(
    Compositor& compositor,
    const RenderFrameDescriptor& fullDescriptor) {
    RenderFrameDescriptor scopeDesc = fullDescriptor;
    scopeDesc.targetWidth = ScopeFrameData::kSampleWidth;
    scopeDesc.targetHeight = ScopeFrameData::kSampleHeight;

    auto readbackRes = compositor.renderToRgba8(scopeDesc);
    if (!readbackRes) {
        return core::Err(readbackRes.error().code, readbackRes.error().message);
    }
    return analyzeRgbaFrame(readbackRes.value());
}

} // namespace cutpro::render
