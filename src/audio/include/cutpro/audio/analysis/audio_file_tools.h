#pragma once

#include <cutpro/audio/analysis/loudness.h>
#include <cutpro/audio/analysis/sound_sync.h>
#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>

namespace cutpro::audio {

// Writes stereo PCM `.wav` files block by block. The file is only complete after `finish`; a
// writer destroyed before that removes what it wrote.
class WavFileWriter {
public:
    enum class Depth : std::uint8_t { Pcm16, Pcm24 };

    [[nodiscard]] static core::Result<WavFileWriter> create(const std::filesystem::path& path,
                                                            std::uint32_t sampleRate,
                                                            Depth depth);
    ~WavFileWriter();
    WavFileWriter(WavFileWriter&&) noexcept;
    WavFileWriter& operator=(WavFileWriter&&) noexcept;

    [[nodiscard]] core::Result<void> writeFrames(const float* interleavedStereo,
                                                 std::size_t frameCount);
    [[nodiscard]] core::Result<void> finish();
    [[nodiscard]] std::uint64_t framesWritten() const noexcept;

private:
    struct Impl;
    explicit WavFileWriter(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

// Copies a stretch of the sound of any media file into a stereo 48 kHz `.wav`.
[[nodiscard]] core::Result<void> extractAudioToWav(const std::filesystem::path& mediaFile,
                                                   double startSeconds,
                                                   double durationSeconds,
                                                   const std::filesystem::path& wavFile,
                                                   std::stop_token stop = {});

// Renders `[startSample, startSample + frameCount)` of a sequence into a `.wav`.
[[nodiscard]] core::Result<void> renderSequenceToWav(const core::SequenceSnapshot& snapshot,
                                                     std::int64_t startSample,
                                                     std::int64_t frameCount,
                                                     const std::filesystem::path& wavFile,
                                                     std::stop_token stop = {});

[[nodiscard]] core::Result<LoudnessReport> measureSequenceLoudness(
    const core::SequenceSnapshot& snapshot,
    std::int64_t startSample,
    std::int64_t frameCount,
    std::stop_token stop = {});

[[nodiscard]] core::Result<core::BeatGrid> findBeatsInFile(const std::filesystem::path& mediaFile,
                                                           double durationSeconds,
                                                           std::stop_token stop = {});

[[nodiscard]] core::Result<SoundPrint> makeSoundPrint(const std::filesystem::path& mediaFile,
                                                      double durationSeconds,
                                                      std::stop_token stop = {});

} // namespace cutpro::audio
