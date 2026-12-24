#pragma once

#include <cutpro/audio/engine/audio_output_device.h>
#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/core/result.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cutpro::audio {

// Records a microphone to a stereo 48 kHz `.wav`. The device callback only copies into a ring
// buffer; a writer thread does the file work. The microphone is open only while recording.
class VoiceRecorder {
public:
    VoiceRecorder();
    ~VoiceRecorder();
    VoiceRecorder(const VoiceRecorder&) = delete;
    VoiceRecorder& operator=(const VoiceRecorder&) = delete;

    [[nodiscard]] static core::Result<std::vector<AudioDeviceInfo>> enumerateMicrophones();

    // Empty `deviceName` uses the system default.
    [[nodiscard]] core::Result<void> start(const std::filesystem::path& wavFile,
                                           const std::string& deviceName = {});
    // As `start`, without opening a device: the caller feeds `captureCallback`.
    [[nodiscard]] core::Result<void> startWithoutDevice(const std::filesystem::path& wavFile);

    // Closes the microphone and finishes the file. Fails when nothing was recorded.
    [[nodiscard]] core::Result<void> stop();
    // Closes the microphone and removes the file.
    void cancel();

    [[nodiscard]] bool isRecording() const noexcept { return writer_.joinable(); }
    [[nodiscard]] double recordedSeconds() const noexcept;
    // Highest level since the last call, [0 .. 1].
    [[nodiscard]] float takePeakLevel() noexcept { return peak_.exchange(0.0f); }
    // Frames lost because the disk could not keep up.
    [[nodiscard]] std::uint64_t droppedFrames() const noexcept { return dropped_.load(); }

    // Real-time safe: no allocation, lock or system call.
    void captureCallback(const float* interleavedStereo, std::uint32_t frameCount) noexcept;

private:
    struct Device;
    struct File;

    void closeDevice();
    void writeLoop(std::stop_token stop);

    std::unique_ptr<Device> device_;
    std::unique_ptr<File> file_;
    LockFreePcmRingBuffer ring_{48000 * 4};
    std::atomic<bool> accepting_{false};
    std::atomic<std::uint64_t> captured_{0};
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<float> peak_{0.0f};
    std::jthread writer_;
};

} // namespace cutpro::audio
