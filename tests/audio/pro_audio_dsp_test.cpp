#include <cutpro/audio/dsp/biquad_eq.h>
#include <cutpro/audio/dsp/dynamics_processor.h>
#include <cutpro/audio/dsp/level_meter.h>
#include <cutpro/audio/dsp/spectral_denoiser.h>
#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <numbers>
#include <vector>

// Thread-local global `operator new` / `operator new[]` instrumentation for verifying
// strict ZERO heap allocations inside real-time DSP `processBlock()` and `renderCallback()`!
namespace {

thread_local bool gCountHeapAllocations = false;
thread_local std::size_t gHeapAllocationCount = 0;

struct ScopedAllocationTracker {
    ScopedAllocationTracker() noexcept {
        gHeapAllocationCount = 0;
        gCountHeapAllocations = true;
    }
    ~ScopedAllocationTracker() noexcept { gCountHeapAllocations = false; }

    [[nodiscard]] std::size_t count() const noexcept { return gHeapAllocationCount; }
    void reset() noexcept { gHeapAllocationCount = 0; }
};

} // namespace

void* operator new(std::size_t size) {
    if (gCountHeapAllocations) {
        ++gHeapAllocationCount;
    }
    if (void* p = std::malloc(size == 0U ? 1U : size)) {
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    if (gCountHeapAllocations) {
        ++gHeapAllocationCount;
    }
    if (void* p = std::malloc(size == 0U ? 1U : size)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete[](void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace cutpro::audio {
namespace {

// Measures steady-state dB gain of `BiquadEQ` on a pure stereo sine wave at `freqHz`.
[[nodiscard]] double measureBiquadSteadyStateGainDb(BiquadEQ& eq,
                                                    double freqHz,
                                                    std::uint32_t sampleRate = 48000) {
    eq.reset();
    constexpr std::size_t kTotalFrames = 12000; // 250 ms
    constexpr std::size_t kMeasureStart = 4800; // Skip first 100 ms filter transient
    constexpr float kAmp = 0.25f;

    std::vector<float> buf(kTotalFrames * 2U, 0.0f);
    const double w = (2.0 * std::numbers::pi_v<double> * freqHz) / static_cast<double>(sampleRate);
    double inSqSum = 0.0;
    for (std::size_t i = 0; i < kTotalFrames; ++i) {
        const float s = static_cast<float>(kAmp * std::sin(w * static_cast<double>(i)));
        buf[i * 2U + 0] = s;
        buf[i * 2U + 1] = s;
        if (i >= kMeasureStart) {
            inSqSum += static_cast<double>(s) * static_cast<double>(s);
        }
    }

    eq.processBlock(buf.data(), kTotalFrames);

    double outSqSum = 0.0;
    for (std::size_t i = kMeasureStart; i < kTotalFrames; ++i) {
        const double y = buf[i * 2U + 0];
        outSqSum += y * y;
    }
    return 10.0 * std::log10(std::max(1e-20, outSqSum / std::max(1e-20, inSqSum)));
}

TEST(ProAudioDspTest, BiquadEqFrequencyResponseAndDenormalStability) {
    BiquadEQ eq;

    // 1. Peaking `+6.0 dB @ 1000 Hz (Q = 2.0)`
    const std::array<core::ParametricEqBand, 1> peakBands = {
        core::ParametricEqBand{true, core::EqFilterType::Peaking, 1000.0f, 6.0f, 2.0f},
    };
    eq.configure(peakBands, true, 48000);
    const double peakAt1k = measureBiquadSteadyStateGainDb(eq, 1000.0);
    const double peakAt100 = measureBiquadSteadyStateGainDb(eq, 100.0);
    const double peakAt10k = measureBiquadSteadyStateGainDb(eq, 10000.0);

    // 2. HighPass `@ 200 Hz (Q = 0.7071)`
    const std::array<core::ParametricEqBand, 1> hpfBands = {
        core::ParametricEqBand{true, core::EqFilterType::HighPass, 200.0f, 0.0f, 0.7071f},
    };
    eq.configure(hpfBands, true, 48000);
    const double hpfAt50 = measureBiquadSteadyStateGainDb(eq, 50.0);
    const double hpfAt2k = measureBiquadSteadyStateGainDb(eq, 2000.0);

    // 3. LowShelf `+6 dB @ 150 Hz` & HighShelf `-6 dB @ 8000 Hz`
    const std::array<core::ParametricEqBand, 2> shelfBands = {
        core::ParametricEqBand{true, core::EqFilterType::LowShelf, 150.0f, 6.0f, 0.7071f},
        core::ParametricEqBand{true, core::EqFilterType::HighShelf, 8000.0f, -6.0f, 0.7071f},
    };
    eq.configure(shelfBands, true, 48000);
    const double shelfAt30 = measureBiquadSteadyStateGainDb(eq, 30.0);
    const double shelfAt16k = measureBiquadSteadyStateGainDb(eq, 16000.0);

    std::cout << "[AudioDSP EQ] Peaking(+6dB@1kHz,Q=2): 100Hz=" << peakAt100
              << " dB, 1kHz=" << peakAt1k << " dB, 10kHz=" << peakAt10k
              << " dB | HPF(200Hz): 50Hz=" << hpfAt50 << " dB, 2kHz=" << hpfAt2k
              << " dB | Shelves: 30Hz=" << shelfAt30 << " dB, 16kHz=" << shelfAt16k << " dB\n";

    EXPECT_NEAR(peakAt1k, 6.0, 0.25);
    EXPECT_NEAR(peakAt100, 0.0, 0.25);
    EXPECT_NEAR(peakAt10k, 0.0, 0.25);
    EXPECT_LT(hpfAt50, -20.0);
    EXPECT_NEAR(hpfAt2k, 0.0, 0.15);
    EXPECT_NEAR(shelfAt30, 6.0, 0.35);
    EXPECT_NEAR(shelfAt16k, -5.6, 0.65);

    // 4. NaN / Inf / subnormal stability check
    std::array<float, 128> dirty{};
    dirty[0] = std::numeric_limits<float>::quiet_NaN();
    dirty[1] = std::numeric_limits<float>::infinity();
    dirty[2] = 1e-39f; // Denormal float
    eq.processBlock(dirty.data(), 64);
    for (float v : dirty) {
        EXPECT_TRUE(std::isfinite(v));
    }
}

TEST(ProAudioDspTest, DynamicsCompressorAttackReleaseAndBrickwallLimiterCeiling) {
    constexpr std::uint32_t kSr = 48000;
    DynamicsCompressor comp;
    core::CompressorSettings cs;
    cs.enabled = true;
    cs.thresholdDb = -18.0f;
    cs.ratio = 4.0f;
    cs.attackMs = 10.0f;
    cs.releaseMs = 100.0f;
    cs.kneeDb = 0.0f;
    cs.makeupGainDb = 0.0f;
    comp.configure(cs, kSr);

    auto runToneMs = [&](float ampLinear, int durationMs) {
        const auto totalFrames = static_cast<std::size_t>((kSr * durationMs) / 1000);
        std::vector<float> block(totalFrames * 2U);
        const double w = (2.0 * std::numbers::pi_v<double> * 1000.0) / static_cast<double>(kSr);
        for (std::size_t i = 0; i < totalFrames; ++i) {
            const float s = static_cast<float>(ampLinear * std::sin(w * static_cast<double>(i)));
            block[i * 2U + 0] = s;
            block[i * 2U + 1] = s;
        }
        // Process in 1 ms (`48`-sample) sub-blocks so `gainReductionDb()` reflects instantaneous point!
        for (std::size_t pos = 0; pos < totalFrames; pos += 48U) {
            const std::size_t n = std::min<std::size_t>(48U, totalFrames - pos);
            comp.processBlock(block.data() + pos * 2U, n);
        }
    };

    const float quietAmp = std::pow(10.0f, -30.0f / 20.0f); // -30 dBFS (below -18 dB threshold)
    const float loudAmp = 1.0f;                             //   0 dBFS (`18 dB` above threshold -> `13.5 dB` GR!)

    // Pre-burst quiet floor -> 0 dB GR
    runToneMs(quietAmp, 150);
    EXPECT_LT(comp.gainReductionDb(), 0.05f);

    // Attack: after `10 ms` (`1 * tau_attack`), GR reaches ~63% of `13.5 dB` (`~8.5 dB`)
    runToneMs(loudAmp, 10);
    const float grAt10ms = comp.gainReductionDb();

    // Steady-state burst (`+240 ms` more = `250 ms` total): GR converges to `~13.3..13.5 dB`!
    runToneMs(loudAmp, 240);
    const float grSteadyState = comp.gainReductionDb();

    // Release: after `100 ms` back at `-30 dBFS`, GR decays along `tau_release = 100 ms`
    runToneMs(quietAmp, 100);
    const float grRelease100ms = comp.gainReductionDb();

    // Full recovery after another `400 ms`
    runToneMs(quietAmp, 400);
    const float grRecovered = comp.gainReductionDb();

    std::cout << "[AudioDSP Compressor] -18dB 4:1 (att=10ms, rel=100ms) — GR@10ms=" << grAt10ms
              << " dB, GR_steady=" << grSteadyState << " dB, GR@rel100ms=" << grRelease100ms
              << " dB, GR@rel500ms=" << grRecovered << " dB\n";

    EXPECT_GT(grAt10ms, 5.5f);
    EXPECT_LT(grAt10ms, 11.5f);
    EXPECT_NEAR(grSteadyState, 13.5f, 1.0f);
    EXPECT_GT(grRelease100ms, 2.5f);
    EXPECT_LT(grRelease100ms, 8.5f);
    EXPECT_LT(grRecovered, 0.5f);

    // Brickwall Limiter: `+12.0 dBFS` (`3.981` linear) clamped strictly to `-1.0 dBFS` (`0.891251`)!
    BrickwallLimiter lim;
    lim.configure(core::LimiterSettings{true, -1.0f, 50.0f}, kSr);
    const float ceilingLin = std::pow(10.0f, -1.0f / 20.0f);

    std::vector<float> hotBuf(4800 * 2U);
    for (std::size_t i = 0; i < 4800U; ++i) {
        const float hot = 3.98107f * std::sin(0.1309f * static_cast<float>(i));
        hotBuf[i * 2U + 0] = hot;
        hotBuf[i * 2U + 1] = -hot;
    }
    lim.processBlock(hotBuf.data(), 4800U);

    float maxAbsSample = 0.0f;
    for (float v : hotBuf) {
        ASSERT_TRUE(std::isfinite(v));
        maxAbsSample = std::max(maxAbsSample, std::abs(v));
    }
    EXPECT_LE(maxAbsSample, ceilingLin + 1e-5f);
    EXPECT_GT(lim.gainReductionDb(), 12.0f);
}

TEST(ProAudioDspTest, SpectralDenoiserImprovesMultiHarmonicSignalSnrByOverSixDb) {
    constexpr std::uint32_t kSr = 48000;
    constexpr std::size_t kFrames = 72000; // 1.5 s

    std::vector<float> cleanMono(kFrames, 0.0f);
    std::vector<float> rawNoise(kFrames, 0.0f);

    // Deterministic xorshift32 white noise + 6-harmonic speech-like tonal signal (`f0 = 187.5 Hz`)
    std::uint32_t rng = 0xC0FFEE47U;
    double sigPowerSum = 0.0;
    double rawNoisePowerSum = 0.0;

    for (std::size_t i = 0; i < kFrames; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        double s = 0.0;
        for (int h = 1; h <= 6; ++h) {
            const double amp = 0.14 / static_cast<double>(h);
            s += amp * std::sin(2.0 * std::numbers::pi_v<double> * (187.5 * h) * t + 0.3 * h);
        }
        cleanMono[i] = static_cast<float>(s);
        sigPowerSum += s * s;

        rng ^= rng << 13U;
        rng ^= rng >> 17U;
        rng ^= rng << 5U;
        const float uni =
            (static_cast<float>(rng & 0x00FFFFFFU) / static_cast<float>(0x00800000U)) - 1.0f;
        rawNoise[i] = uni;
        rawNoisePowerSum += static_cast<double>(uni) * static_cast<double>(uni);
    }

    // Scale noise for exact `+6.00 dB` input SNR (`P_signal / P_noise == 10^(6/10) = 3.98107`)
    const double targetSnrLinear = std::pow(10.0, 6.0 / 10.0);
    const auto noiseScale =
        static_cast<float>(std::sqrt(sigPowerSum / (rawNoisePowerSum * targetSnrLinear)));

    std::vector<float> noisyStereo(kFrames * 2U, 0.0f);
    for (std::size_t i = 0; i < kFrames; ++i) {
        const float nSample = cleanMono[i] + rawNoise[i] * noiseScale;
        noisyStereo[i * 2U + 0] = nSample;
        noisyStereo[i * 2U + 1] = nSample;
    }

    SpectralDenoiser denoiser;
    const std::size_t lat = denoiser.latencySamples(); // 384 samples
    denoiser.processBlock(noisyStereo.data(), kFrames, /*strength01=*/0.78f, kSr);

    // Measure input vs output SNR over steady-state `[9600 .. kFrames - lat)` aligned by `lat`!
    double evalSigPow = 0.0;
    double evalInErrPow = 0.0;
    double evalOutErrPow = 0.0;

    for (std::size_t i = 9600; i + lat < kFrames; ++i) {
        const double clean = cleanMono[i];
        const double inNoisy = static_cast<double>(cleanMono[i]) +
                               static_cast<double>(rawNoise[i] * noiseScale);
        const double outDenoised = noisyStereo[(i + lat) * 2U + 0];
        ASSERT_TRUE(std::isfinite(outDenoised));

        evalSigPow += clean * clean;
        evalInErrPow += (inNoisy - clean) * (inNoisy - clean);
        evalOutErrPow += (outDenoised - clean) * (outDenoised - clean);
    }

    const double inSnrDb = 10.0 * std::log10(evalSigPow / evalInErrPow);
    const double outSnrDb = 10.0 * std::log10(evalSigPow / evalOutErrPow);
    const double snrGainDb = outSnrDb - inSnrDb;

    std::cout << "[AudioDSP Denoiser] InputSNR=" << inSnrDb << " dB -> OutputSNR=" << outSnrDb
              << " dB (SNR Improvement = +" << snrGainDb << " dB)\n";

    EXPECT_NEAR(inSnrDb, 6.0, 0.25);
    EXPECT_GE(snrGainDb, 6.0);
}

TEST(ProAudioDspTest, LevelMeterPeakRmsAndItuBs1770LufsAccuracy) {
    constexpr std::uint32_t kSr = 48000;
    constexpr std::size_t kFrames = kSr * 4U; // 4.0 s (> 3.0 s Short-Term window)
    const float ampMinus20Db = std::pow(10.0f, -20.0f / 20.0f); // 0.100000

    LevelMeter meter;
    meter.configure(kSr);

    std::array<float, 480 * 2U> chunk{};
    const double w = (2.0 * std::numbers::pi_v<double> * 1000.0) / static_cast<double>(kSr);
    std::size_t sampleIdx = 0;
    while (sampleIdx < kFrames) {
        for (std::size_t i = 0; i < 480U; ++i) {
            const float s =
                static_cast<float>(ampMinus20Db * std::sin(w * static_cast<double>(sampleIdx + i)));
            chunk[i * 2U + 0] = s;
            chunk[i * 2U + 1] = s;
        }
        meter.processBlock(chunk.data(), 480U, 3.25f);
        sampleIdx += 480U;
    }

    const BusMeterSnapshot snap = meter.readSnapshot();
    std::cout << "[AudioDSP LevelMeter] -20 dBFS 1 kHz Stereo Sine — PeakL=" << snap.peakLeftDb
              << " dBFS, RmsL=" << snap.rmsLeftDb << " dBFS, Momentary=" << snap.momentaryLufs
              << " LUFS, ShortTerm=" << snap.shortTermLufs << " LUFS\n";

    // Peak of 0.1 amplitude sine = -20.00 dBFS; RMS of sine = Peak - 3.0103 dB = -23.01 dBFS;
    // ITU-R BS.1770-4 stereo in-phase 1 kHz sine at -20.0 dBFS peak = -20.00 LUFS!
    EXPECT_NEAR(snap.peakLeftDb, -20.0f, 0.10f);
    EXPECT_NEAR(snap.peakRightDb, -20.0f, 0.10f);
    EXPECT_NEAR(snap.rmsLeftDb, -23.01f, 0.15f);
    EXPECT_NEAR(snap.rmsRightDb, -23.01f, 0.15f);
    EXPECT_NEAR(snap.momentaryLufs, -20.0f, 0.25f);
    EXPECT_NEAR(snap.shortTermLufs, -20.0f, 0.25f);
    EXPECT_NEAR(snap.gainReductionDb, 3.25f, 1e-4f);
    EXPECT_FALSE(snap.clipped);
}

TEST(ProAudioDspTest, ZeroHeapAllocationsAcross100DspBlocksAnd100RenderCallbacks) {
    constexpr std::uint32_t kSr = 48000;
    constexpr std::size_t kBlockFrames = 480; // 10 ms real-time WASAPI period

    // Pre-allocate and configure all DSP stages + callback engine BEFORE entering real-time loop
    SpectralDenoiser denoiser;
    BiquadEQ eq;
    const auto voiceBands =
        core::AudioChannelStripPresetCatalog::buildPreset("voice_clarity")->eqBands;
    eq.configure(voiceBands, true, kSr);

    DynamicsCompressor comp;
    comp.configure(core::CompressorSettings{true, -18.0f, 4.0f, 8.0f, 90.0f, 3.0f, 2.0f}, kSr);

    BrickwallLimiter limiter;
    limiter.configure(core::LimiterSettings{true, -1.0f, 45.0f}, kSr);

    LevelMeter meter;
    meter.configure(kSr);

    MasterAudioClock clock{kSr};
    LockFreePcmRingBuffer ring{kSr * 2U}; // 2.0 s pre-allocated ring
    AudioOutputDevice device{clock, ring, AudioOutputConfig{kSr, 2, kBlockFrames}};

    std::vector<float> prefilledPcm(kBlockFrames * 100U * 2U, 0.15f);
    (void)ring.write(prefilledPcm.data(), kBlockFrames * 100U);
    clock.play();

    std::array<float, kBlockFrames * 2U> ioBuf{};
    for (std::size_t i = 0; i < ioBuf.size(); ++i) {
        ioBuf[i] = 0.25f * std::sin(0.11f * static_cast<float>(i));
    }

    ScopedAllocationTracker tracker;

    // 1. Sanity-check that our thread-local `operator new` hook actively catches allocations!
    {
        auto* probe = new int(7);
        delete probe;
    }
    ASSERT_EQ(tracker.count(), 1U);
    tracker.reset();

    // 2. Run 100 consecutive full DSP chain blocks (`Denoise + 5-Band EQ + Compressor + Limiter + LUFS Meter`)
    for (int iter = 0; iter < 100; ++iter) {
        denoiser.processBlock(ioBuf.data(), kBlockFrames, 0.65f, kSr);
        eq.processBlock(ioBuf.data(), kBlockFrames);
        comp.processBlock(ioBuf.data(), kBlockFrames);
        limiter.processBlock(ioBuf.data(), kBlockFrames);
        meter.processBlock(ioBuf.data(), kBlockFrames, comp.gainReductionDb());
    }
    const std::size_t dspAllocCount = tracker.count();

    // 3. Run 100 consecutive real-time `AudioOutputDevice::renderCallback()` invocations
    tracker.reset();
    for (int iter = 0; iter < 100; ++iter) {
        device.renderCallback(ioBuf.data(), static_cast<std::uint32_t>(kBlockFrames));
    }
    const std::size_t callbackAllocCount = tracker.count();

    std::cout << "[AudioDSP Zero-Alloc Gate] 100x Full DSP Blocks allocations=" << dspAllocCount
              << " | 100x AudioOutputDevice::renderCallback allocations=" << callbackAllocCount
              << "\n";

    EXPECT_EQ(dspAllocCount, 0U);
    EXPECT_EQ(callbackAllocCount, 0U);
}

} // namespace
} // namespace cutpro::audio
