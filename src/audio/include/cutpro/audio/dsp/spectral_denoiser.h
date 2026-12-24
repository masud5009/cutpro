#pragma once

#include <cutpro/core/model/audio_model.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace cutpro::audio {

// Abstract real-time-safe denoiser backend seam so optional permissive neural speech-enhancement
// backends (`.onnx` / `RNNoise` when available) plug in behind the exact same zero-allocation API.
// Note: `vcpkg` port `rnnoise` specifies `"supports": "!windows & !arm"`; when `mode == AiOnnx`
// has no external neural backend attached, `SpectralDenoiser` serves as the deterministic fallback.
class IDenoiserBackend {
public:
    virtual ~IDenoiserBackend() = default;
    virtual void reset() noexcept = 0;
    virtual void processBlock(float* interleavedStereo,
                              std::size_t frameCount,
                              float strength01,
                              std::uint32_t sampleRate) noexcept = 0;
    [[nodiscard]] virtual std::size_t latencySamples() const noexcept = 0;
};

// Pure-C++20 zero-allocation stereo phase-coherent STFT overlap-add spectral noise reducer:
// - `N = 512`, `Hop = 128` (`75%` 4x COLA overlap with `sqrt(Hann)` analysis & synthesis windows)
// - Precomputed radix-2 Cooley-Tukey FFT/IFFT twiddle & bit-reversal tables (zero allocations!)
// - Hybrid cross-bin quantile + per-bin minimum-statistics noise PSD estimator + decision-directed
//   Ephraïm-Malah / Wiener gain with 3-tap spectral smoothing to prevent musical noise.
class SpectralDenoiser final : public IDenoiserBackend {
public:
    static constexpr std::size_t kFftSize = 512;
    static constexpr std::size_t kHopSize = 128;
    static constexpr std::size_t kNumBins = kFftSize / 2U + 1U; // 257
    static constexpr std::size_t kOutRingSize = 1024;
    static constexpr std::size_t kMinStatsSlots = 4;
    static constexpr std::size_t kHopsPerMinSlot = 16;

    SpectralDenoiser() noexcept;

    void reset() noexcept override;

    void processBlock(float* interleavedStereo,
                      std::size_t frameCount,
                      float strength01,
                      std::uint32_t sampleRate) noexcept override;

    // Constant algorithmic STFT framing latency (`kFftSize = 512` samples = `10.67 ms` @ 48 kHz).
    [[nodiscard]] std::size_t latencySamples() const noexcept override {
        return kFftSize;
    }

    // Optional pluggable neural denoiser delegate (`nullptr` = built-in `SpectralDenoiser`).
    void setExternalAiBackend(IDenoiserBackend* backend) noexcept {
        externalAiBackend_ = backend;
    }

    void processWithSettings(float* interleavedStereo,
                             std::size_t frameCount,
                             const core::NoiseReductionSettings& settings,
                             std::uint32_t sampleRate) noexcept;

private:
    void processOneStftHop(float strength01) noexcept;
    void fft512(std::array<float, kFftSize>& re,
                std::array<float, kFftSize>& im,
                bool inverse) const noexcept;

    std::array<float, kFftSize> sqrtHann_{};
    std::array<std::uint16_t, kFftSize> bitRev_{};
    std::array<float, kFftSize / 2U> twiddleCos_{};
    std::array<float, kFftSize / 2U> twiddleSin_{};

    // Pre-allocated streaming STFT input & overlap-add output ring buffers
    std::array<float, kFftSize> inFifoL_{};
    std::array<float, kFftSize> inFifoR_{};
    std::array<float, kOutRingSize> outRingL_{};
    std::array<float, kOutRingSize> outRingR_{};
    std::size_t inWriteCount_ = 0; // Counts toward `kHopSize` (`128`)
    std::size_t outReadPos_ = 0;
    std::size_t outWritePos_ = 0;

    // Pre-allocated FFT & spectral estimation work buffers (zero heap allocations in `processBlock`!)
    std::array<float, kFftSize> fftReL_{};
    std::array<float, kFftSize> fftImL_{};
    std::array<float, kFftSize> fftReR_{};
    std::array<float, kFftSize> fftImR_{};
    std::array<float, kNumBins> curPower_{};
    std::array<float, kNumBins> quantileScratch_{};
    std::array<float, kNumBins> rawGain_{};
    std::array<float, kNumBins> smoothGain_{};

    // Adaptive noise PSD & decision-directed clean power history
    bool noiseInitialized_ = false;
    float broadbandNoisePsd_ = 1e-7f;
    std::array<float, kNumBins> noisePsd_{};
    std::array<float, kNumBins> prevCleanPower_{};
    std::array<std::array<float, kNumBins>, kMinStatsSlots> minStatsSubWins_{};
    std::size_t minStatsSlotIdx_ = 0;
    std::size_t minStatsHopCounter_ = 0;

    IDenoiserBackend* externalAiBackend_ = nullptr;
};

} // namespace cutpro::audio
