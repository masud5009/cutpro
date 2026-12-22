#pragma once

#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>

namespace cutpro::audio {

// Off-UI/off-callback FFmpeg + `swresample` decoder converting any media audio stream into
// canonical interleaved stereo `float32` PCM at `targetSampleRate` (e.g. `48000 Hz`).
// Maintains a rolling decoded window so sequential prefetch/export reads incur zero re-seeks.
class AudioClipDecoder {
public:
    ~AudioClipDecoder();

    AudioClipDecoder(const AudioClipDecoder&) = delete;
    AudioClipDecoder& operator=(const AudioClipDecoder&) = delete;

    [[nodiscard]] static core::Result<std::unique_ptr<AudioClipDecoder>> open(
        const std::filesystem::path& filePath,
        std::uint32_t targetSampleRate = 48000);

    // Reads `frameCount` interleaved stereo float frames starting at `startSampleAtTargetRate`,
    // zero-padding frames past EOF or negative start positions.
    bool readStereoFrames(std::int64_t startSampleAtTargetRate,
                          std::size_t frameCount,
                          float* outInterleavedStereo);

    [[nodiscard]] std::uint32_t targetSampleRate() const noexcept;

private:
    struct Impl;
    explicit AudioClipDecoder(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::audio
