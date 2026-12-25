#pragma once

#include <cutpro/audio/engine/lock_free_pcm_ring_buffer.h>
#include <cutpro/audio/engine/master_audio_clock.h>
#include <cutpro/core/result.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cutpro::audio {

struct AudioDeviceInfo {
    std::string name;
    std::string backendName;
    bool isDefault = false;
};

struct AudioOutputConfig {
    std::uint32_t sampleRate = 48000;
    std::uint32_t channels = 2; // Stereo float32
    std::uint32_t periodSizeInFrames = 480; // 10 ms low-latency WASAPI shared period
};

// Low-latency real-time audio output device powered by `miniaudio` (WASAPI shared mode on Windows).
// Strictly enforces `AGENTS.md` Rule 2 inside `renderCallback`:
//   - ZERO heap allocations (`new`/`malloc`)
//   - ZERO mutexes or spinlocks (never calls `SequenceSnapshotPublisher::acquire()`)
//   - ZERO disk or FFmpeg I/O
//   - Communicates exclusively via `LockFreePcmRingBuffer` and lock-free atomics.
class AudioOutputDevice {
public:
    AudioOutputDevice(MasterAudioClock& clock,
                      LockFreePcmRingBuffer& ringBuffer,
                      AudioOutputConfig config = {});
    ~AudioOutputDevice();

    AudioOutputDevice(const AudioOutputDevice&) = delete;
    AudioOutputDevice& operator=(const AudioOutputDevice&) = delete;

    // Enumerates playback devices via `miniaudio` (WASAPI primary on Windows).
    [[nodiscard]] static core::Result<std::vector<AudioDeviceInfo>> enumeratePlaybackDevices();

    [[nodiscard]] core::Result<void> openDefaultDevice();
    [[nodiscard]] core::Result<void> reopenDefaultDevice();
    [[nodiscard]] core::Result<void> start();
    void stop();
    void close();

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] bool isStarted() const noexcept;
    [[nodiscard]] bool consumeDeviceChanged() noexcept {
        return deviceChanged_.exchange(false, std::memory_order_acq_rel);
    }
    [[nodiscard]] std::uint64_t deviceChangeCount() const noexcept {
        return deviceChangeCount_.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::string activeBackendName() const;
    [[nodiscard]] std::string activeDeviceName() const;

    // Real-time-safe callback entrypoint (invoked by `miniaudio` WASAPI thread AND directly
    // callable in headless unit tests without physical speakers).
    void renderCallback(float* outputInterleavedStereo, std::uint32_t frameCount) noexcept;

    void setMasterGainLinear(float gain) noexcept;
    [[nodiscard]] float masterGainLinear() const noexcept {
        return masterGainLinear_.load(std::memory_order_acquire);
    }

    void setMasterMuted(bool muted) noexcept {
        masterMuted_.store(muted, std::memory_order_release);
    }
    [[nodiscard]] bool isMasterMuted() const noexcept {
        return masterMuted_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t underrunCount() const noexcept {
        return underrunCount_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t renderedCallbackFrames() const noexcept {
        return renderedCallbackFrames_.load(std::memory_order_acquire);
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;

    MasterAudioClock& clock_;
    LockFreePcmRingBuffer& ringBuffer_;
    AudioOutputConfig config_;

    std::atomic<float> masterGainLinear_{1.0f};
    std::atomic<bool> masterMuted_{false};
    std::atomic<std::uint64_t> underrunCount_{0};
    std::atomic<std::uint64_t> renderedCallbackFrames_{0};
    std::atomic<bool> deviceChanged_{false};
    std::atomic<std::uint64_t> deviceChangeCount_{0};
};

} // namespace cutpro::audio
