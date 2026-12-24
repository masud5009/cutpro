#include <cutpro/audio/analysis/audio_file_tools.h>

#include <cutpro/audio/analysis/beat_detector.h>
#include <cutpro/audio/mixer/audio_clip_decoder.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace cutpro::audio {

namespace {

constexpr std::uint32_t kRate = 48000;
constexpr std::size_t kBlock = 8192;

// Feeds a stretch of a media file to `sink(const float*, frames) -> Result<void>` in blocks.
template <typename Sink>
[[nodiscard]] core::Result<void> readMedia(const std::filesystem::path& file,
                                           double startSeconds,
                                           double durationSeconds,
                                           std::stop_token stop,
                                           Sink&& sink) {
    if (!std::isfinite(startSeconds) || !std::isfinite(durationSeconds) || durationSeconds <= 0.0) {
        return core::Err(core::ErrorCode::InvalidArgument, "There is no sound to read");
    }
    auto decoder = AudioClipDecoder::open(file, kRate);
    if (!decoder) {
        return core::Err(decoder.error().code, decoder.error().message);
    }
    std::vector<float> block(kBlock * 2U);
    std::int64_t at = std::llround(std::max(0.0, startSeconds) * kRate);
    const std::int64_t end = at + std::llround(durationSeconds * kRate);
    while (at < end) {
        if (stop.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Cancelled");
        }
        const auto frames =
            static_cast<std::size_t>(std::min<std::int64_t>(static_cast<std::int64_t>(kBlock), end - at));
        (void)decoder.value()->readStereoFrames(at, frames, block.data());
        if (auto done = sink(block.data(), frames); !done) {
            return done;
        }
        at += static_cast<std::int64_t>(frames);
    }
    return core::Result<void>::ok();
}

// The same for the finished mix of a sequence.
template <typename Sink>
[[nodiscard]] core::Result<void> mixSequence(const core::SequenceSnapshot& snapshot,
                                             std::int64_t startSample,
                                             std::int64_t frameCount,
                                             std::stop_token stop,
                                             Sink&& sink) {
    MultiTrackMixer mixer;
    std::vector<float> block(kBlock * 2U);
    for (std::int64_t done = 0; done < frameCount;) {
        if (stop.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Cancelled");
        }
        const auto frames = static_cast<std::size_t>(
            std::min<std::int64_t>(static_cast<std::int64_t>(kBlock), frameCount - done));
        mixer.mixRange(snapshot, startSample + done, frames, kRate, block.data());
        if (auto taken = sink(block.data(), frames); !taken) {
            return taken;
        }
        done += static_cast<std::int64_t>(frames);
    }
    return core::Result<void>::ok();
}

} // namespace

struct WavFileWriter::Impl {
    std::filesystem::path path;
    std::ofstream file;
    std::uint32_t sampleRate = kRate;
    Depth depth = Depth::Pcm16;
    std::uint64_t frames = 0;
    bool finished = false;
    std::vector<char> bytes;

    [[nodiscard]] std::uint32_t bytesPerFrame() const noexcept {
        return depth == Depth::Pcm16 ? 4U : 6U;
    }
    void writeHeader() {
        const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * bytesPerFrame());
        std::array<char, 44> h{};
        const auto text = [&](std::size_t at, const char* s) { std::copy_n(s, 4, h.begin() + at); };
        const auto number = [&](std::size_t at, std::uint32_t v, int count) {
            for (int i = 0; i < count; ++i) {
                h[at + static_cast<std::size_t>(i)] = static_cast<char>((v >> (8 * i)) & 0xFFU);
            }
        };
        text(0, "RIFF");
        number(4, 36U + dataBytes, 4);
        text(8, "WAVE");
        text(12, "fmt ");
        number(16, 16U, 4);
        number(20, 1U, 2); // PCM
        number(22, 2U, 2); // Stereo
        number(24, sampleRate, 4);
        number(28, sampleRate * bytesPerFrame(), 4);
        number(32, bytesPerFrame(), 2);
        number(34, bytesPerFrame() * 4U, 2);
        text(36, "data");
        number(40, dataBytes, 4);
        file.seekp(0);
        file.write(h.data(), static_cast<std::streamsize>(h.size()));
    }
};

WavFileWriter::WavFileWriter(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
WavFileWriter::WavFileWriter(WavFileWriter&&) noexcept = default;
WavFileWriter& WavFileWriter::operator=(WavFileWriter&&) noexcept = default;

WavFileWriter::~WavFileWriter() {
    if (impl_ != nullptr && !impl_->finished) {
        impl_->file.close();
        std::error_code ec;
        std::filesystem::remove(impl_->path, ec);
    }
}

core::Result<WavFileWriter> WavFileWriter::create(const std::filesystem::path& path,
                                                  std::uint32_t sampleRate,
                                                  Depth depth) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->sampleRate = sampleRate;
    impl->depth = depth;
    impl->file.open(path, std::ios::binary | std::ios::trunc);
    if (!impl->file) {
        impl->finished = true; // Nothing to remove
        return core::Err(core::ErrorCode::IoError, "Could not create the audio file");
    }
    impl->writeHeader();
    return WavFileWriter(std::move(impl));
}

core::Result<void> WavFileWriter::writeFrames(const float* interleavedStereo, std::size_t frameCount) {
    Impl& d = *impl_;
    if ((d.frames + frameCount) * d.bytesPerFrame() > std::numeric_limits<std::uint32_t>::max() - 64U) {
        return core::Err(core::ErrorCode::OutOfRange, "The audio is too long for one file");
    }
    const int width = d.depth == Depth::Pcm16 ? 2 : 3;
    const float scale = d.depth == Depth::Pcm16 ? 32767.0f : 8388607.0f;
    d.bytes.resize(frameCount * d.bytesPerFrame());
    std::size_t at = 0;
    for (std::size_t i = 0; i < frameCount * 2U; ++i) {
        const float x = std::isfinite(interleavedStereo[i]) ? interleavedStereo[i] : 0.0f;
        const auto v = static_cast<std::int32_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * scale));
        for (int b = 0; b < width; ++b) {
            d.bytes[at++] = static_cast<char>((v >> (8 * b)) & 0xFF);
        }
    }
    d.file.write(d.bytes.data(), static_cast<std::streamsize>(d.bytes.size()));
    if (!d.file) {
        return core::Err(core::ErrorCode::IoError, "Could not write the audio file. Is the disk full?");
    }
    d.frames += frameCount;
    return core::Result<void>::ok();
}

core::Result<void> WavFileWriter::finish() {
    Impl& d = *impl_;
    d.writeHeader();
    d.file.close();
    if (!d.file) {
        return core::Err(core::ErrorCode::IoError, "Could not finish the audio file");
    }
    d.finished = true;
    return core::Result<void>::ok();
}

std::uint64_t WavFileWriter::framesWritten() const noexcept {
    return impl_->frames;
}

core::Result<void> extractAudioToWav(const std::filesystem::path& mediaFile,
                                     double startSeconds,
                                     double durationSeconds,
                                     const std::filesystem::path& wavFile,
                                     std::stop_token stop) {
    auto writer = WavFileWriter::create(wavFile, kRate, WavFileWriter::Depth::Pcm24);
    if (!writer) {
        return core::Err(writer.error().code, writer.error().message);
    }
    const auto done =
        readMedia(mediaFile, startSeconds, durationSeconds, stop, [&](const float* x, std::size_t n) {
            return writer->writeFrames(x, n);
        });
    return done ? writer->finish() : done;
}

core::Result<void> renderSequenceToWav(const core::SequenceSnapshot& snapshot,
                                       std::int64_t startSample,
                                       std::int64_t frameCount,
                                       const std::filesystem::path& wavFile,
                                       std::stop_token stop) {
    auto writer = WavFileWriter::create(wavFile, kRate, WavFileWriter::Depth::Pcm24);
    if (!writer) {
        return core::Err(writer.error().code, writer.error().message);
    }
    const auto done =
        mixSequence(snapshot, startSample, frameCount, stop, [&](const float* x, std::size_t n) {
            return writer->writeFrames(x, n);
        });
    return done ? writer->finish() : done;
}

core::Result<LoudnessReport> measureSequenceLoudness(const core::SequenceSnapshot& snapshot,
                                                     std::int64_t startSample,
                                                     std::int64_t frameCount,
                                                     std::stop_token stop) {
    IntegratedLoudness meter(kRate);
    const auto done =
        mixSequence(snapshot, startSample, frameCount, stop, [&](const float* x, std::size_t n) {
            meter.addFrames(x, n);
            return core::Result<void>::ok();
        });
    if (!done) {
        return core::Err(done.error().code, done.error().message);
    }
    return meter.report();
}

core::Result<core::BeatGrid> findBeatsInFile(const std::filesystem::path& mediaFile,
                                             double durationSeconds,
                                             std::stop_token stop) {
    BeatDetector detector;
    const auto done =
        readMedia(mediaFile, 0.0, durationSeconds, stop, [&](const float* x, std::size_t n) {
            detector.addFrames(x, n);
            return core::Result<void>::ok();
        });
    if (!done) {
        return core::Err(done.error().code, done.error().message);
    }
    if (auto grid = detector.finish()) {
        return *std::move(grid);
    }
    return core::Err(core::ErrorCode::NotFound, "No regular beat was found in this audio");
}

core::Result<SoundPrint> makeSoundPrint(const std::filesystem::path& mediaFile,
                                        double durationSeconds,
                                        std::stop_token stop) {
    SoundPrint print;
    const double seconds = std::min(durationSeconds, SoundPrint::kMaxSeconds);
    const auto done = readMedia(mediaFile, 0.0, seconds, stop, [&](const float* x, std::size_t n) {
        print.addFrames(x, n);
        return core::Result<void>::ok();
    });
    if (!done) {
        return core::Err(done.error().code, done.error().message);
    }
    print.finish();
    return print;
}

} // namespace cutpro::audio
