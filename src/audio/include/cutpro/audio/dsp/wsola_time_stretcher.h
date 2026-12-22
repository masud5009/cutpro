#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace cutpro::audio {

// Callback fetching `frameCount` interleaved stereo `float32` frames starting at `sourceFrameIndex`
// (zero-filling any frames outside valid media bounds).
using StereoSourceReader =
    std::function<void(std::int64_t sourceFrameIndex, std::size_t frameCount, float* outStereo)>;

// Callback mapping an output sample index to its exact nominal source sample position along a
// continuous variable-rate speed ramp (`TimeRemapMode::SpeedRampCurve`), preventing cumulative drift.
using NominalSourcePositionFn = std::function<double(std::int64_t outputFrameIndex)>;

// Dependency-free, LGPL/commercial-clean C++20 Stereo Phase-Locked WSOLA (Waveform Similarity
// Overlap-Add) time-stretcher.
// - Uses periodic Hann windowing (`50%` overlap, exact COLA `w[n] + w[n + H] == 1.0`) and
//   normalized joint-stereo cross-correlation lag search so L/R stereo imaging remains 100%
//   phase-coherent with zero comb-filtering.
// - Supports both stateful chunked streaming (`reset` + `pullFrames`, zero seam clicks across
//   prefetch/export chunk boundaries) and anchored variable-rate speed ramps (`resetAnchored` +
//   `pullFramesAnchored`).
class WsolaTimeStretcher {
public:
    static constexpr double kMinSupportedSpeed = 0.1;
    static constexpr double kMaxAudibleSpeed = 8.0;

    WsolaTimeStretcher();

    // Resets streaming state to begin outputting at `startOutputFrame` for constant `speedRate`
    // (`0.5` = half speed / 2x output length; `2.0` = double speed / 0.5x output length).
    void reset(std::uint32_t sampleRate,
               double speedRate,
               std::int64_t startOutputFrame,
               const StereoSourceReader& sourceReader = {});

    // Resets streaming state for a continuous variable-rate speed ramp anchored by `nominalPositionFn`.
    void resetAnchored(std::uint32_t sampleRate,
                       std::int64_t startOutputFrame,
                       const NominalSourcePositionFn& nominalPositionFn,
                       const StereoSourceReader& sourceReader = {});

    // Pulls `outputFrameCount` pitch-preserved stereo frames into `outInterleavedStereo`.
    void pullFrames(std::size_t outputFrameCount,
                    float* outInterleavedStereo,
                    const StereoSourceReader& sourceReader);

    // Pulls `outputFrameCount` pitch-preserved stereo frames anchored hop-by-hop to `nominalPositionFn`.
    void pullFramesAnchored(std::size_t outputFrameCount,
                            float* outInterleavedStereo,
                            const NominalSourcePositionFn& nominalPositionFn,
                            const StereoSourceReader& sourceReader);

    [[nodiscard]] double speedRate() const noexcept { return speedRate_; }
    [[nodiscard]] std::uint32_t sampleRate() const noexcept { return sampleRate_; }
    [[nodiscard]] std::int64_t nextOutputFrame() const noexcept { return nextOutputFrame_; }

    // Convenience helper for unit tests & offline buffer stretching (`preservePitch = true` uses
    // WSOLA; `preservePitch = false` uses smooth varispeed resampling).
    [[nodiscard]] static std::vector<float> processBuffer(const float* inputStereo,
                                                          std::size_t inputFrames,
                                                          std::uint32_t sampleRate,
                                                          double speedRate,
                                                          bool preservePitch = true);

private:
    void rebuildWindow(std::uint32_t sampleRate);
    void synthesizeNextHop(const StereoSourceReader& sourceReader,
                           const NominalSourcePositionFn& nominalPositionFn = {});

    std::uint32_t sampleRate_ = 48000;
    double speedRate_ = 1.0;

    std::size_t windowFrames_ = 1024;
    std::size_t hopFrames_ = 512;
    std::size_t searchRadiusFrames_ = 256;
    std::size_t corrFrames_ = 256;

    std::vector<float> hannWindow_;
    // Second-half overlap buffer (`hopFrames_ * 2` floats) carried into the next grain
    std::vector<float> olaTailStereo_;
    // FIFO of ready-to-deliver interleaved stereo samples
    std::vector<float> readyStereo_;
    std::size_t readyReadOffsetFrames_ = 0;

    // Reusable scratch buffers (zero steady-state heap allocations per hop!)
    std::vector<float> refScratchStereo_;
    std::vector<float> searchScratchStereo_;

    bool firstGrainPending_ = true;
    std::int64_t nextHopIndex_ = 0;
    std::int64_t lastGrainInputPos_ = 0;
    std::int64_t nextOutputFrame_ = 0;
};

} // namespace cutpro::audio
