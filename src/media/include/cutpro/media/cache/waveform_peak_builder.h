#pragma once

#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <vector>

namespace cutpro::media {

struct WaveformPeakBucket {
    float minSample = 0.0f;
    float maxSample = 0.0f;

    [[nodiscard]] friend bool operator==(const WaveformPeakBucket&,
                                         const WaveformPeakBucket&) noexcept = default;
};

struct WaveformPeaks {
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    std::uint32_t samplesPerBucket = 0;
    // Indexed by [channelIndex][bucketIndex]
    std::vector<std::vector<WaveformPeakBucket>> channelPeaks;

    [[nodiscard]] std::size_t bucketCount() const noexcept {
        return channelPeaks.empty() ? 0 : channelPeaks.front().size();
    }

    [[nodiscard]] std::size_t byteSize() const noexcept {
        return channelPeaks.size() * bucketCount() * sizeof(WaveformPeakBucket);
    }

    [[nodiscard]] friend bool operator==(const WaveformPeaks&,
                                         const WaveformPeaks&) noexcept = default;
};

class WaveformPeakBuilder {
public:
    static constexpr std::uint32_t kFormatVersion = 1;

    // Decodes the primary audio stream via FFmpeg + swresample (float32 planar) off-thread
    // and accumulates min/max peak envelopes per `samplesPerBucket` audio frames.
    [[nodiscard]] static core::Result<WaveformPeaks> buildFromMediaFile(
        const std::filesystem::path& mediaFilePath,
        std::uint32_t samplesPerBucket = 512,
        std::stop_token stopToken = {});

    // Saves/loads compact binary `.pkf` cache files (with 32-byte magic+version header & atomic write).
    [[nodiscard]] static core::Result<void> savePeakFile(
        const WaveformPeaks& peaks,
        const std::filesystem::path& pkfFilePath);

    [[nodiscard]] static core::Result<WaveformPeaks> loadPeakFile(
        const std::filesystem::path& pkfFilePath);
};

} // namespace cutpro::media
