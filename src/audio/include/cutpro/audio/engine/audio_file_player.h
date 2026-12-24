#pragma once

#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/core/result.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <thread>

namespace cutpro::audio {

// Plays one audio file from the start, apart from the timeline. Used to audition sounds. `play` and
// `stop` belong to one thread; the state can be read from any.
class AudioFilePlayer {
public:
    AudioFilePlayer() = default;
    ~AudioFilePlayer();
    AudioFilePlayer(const AudioFilePlayer&) = delete;
    AudioFilePlayer& operator=(const AudioFilePlayer&) = delete;

    // Opens the output device. Decoding runs on a feeder thread.
    [[nodiscard]] core::Result<void> play(const std::filesystem::path& file, double durationSeconds);
    void stop();

    [[nodiscard]] bool isPlaying() const noexcept;
    [[nodiscard]] double positionSeconds() const noexcept;

private:
    void feedLoop(std::stop_token stop, std::filesystem::path file);

    MasterAudioClock clock_{48000};
    LockFreePcmRingBuffer ring_{48000};
    std::unique_ptr<AudioOutputDevice> device_;
    std::atomic<std::int64_t> totalFrames_{0};
    std::atomic<bool> active_{false};
    std::jthread feeder_;
};

} // namespace cutpro::audio
