#include <cutpro/audio/engine/audio_output_device.h>

#include "miniaudio_config.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cutpro::audio {

namespace {

[[nodiscard]] std::vector<ma_backend> preferredBackends() {
#if defined(_WIN32)
    return {ma_backend_wasapi, ma_backend_dsound, ma_backend_winmm};
#elif defined(__APPLE__)
    return {ma_backend_coreaudio};
#else
    return {ma_backend_pulseaudio, ma_backend_alsa, ma_backend_jack};
#endif
}

} // namespace

struct AudioOutputDevice::Impl {
    ma_context context{};
    ma_device device{};
    bool contextInitialized = false;
    bool deviceInitialized = false;
    bool deviceStarted = false;

    static void maDataCallback(ma_device* pDevice,
                               void* pOutput,
                               const void* /*pInput*/,
                               ma_uint32 frameCount) noexcept {
        if (pDevice == nullptr || pOutput == nullptr) {
            return;
        }
        auto* self = static_cast<AudioOutputDevice*>(pDevice->pUserData);
        if (self != nullptr) {
            self->renderCallback(static_cast<float*>(pOutput), frameCount);
        }
    }

    static void maNotificationCallback(const ma_device_notification* pNotification) noexcept {
        if (pNotification == nullptr || pNotification->pDevice == nullptr) {
            return;
        }
        auto* self = static_cast<AudioOutputDevice*>(pNotification->pDevice->pUserData);
        if (self == nullptr) {
            return;
        }
        if (pNotification->type == ma_device_notification_type_stopped ||
            pNotification->type == ma_device_notification_type_rerouted) {
            self->deviceChanged_.store(true, std::memory_order_release);
            self->deviceChangeCount_.fetch_add(1, std::memory_order_relaxed);
        }
    }
};

AudioOutputDevice::AudioOutputDevice(MasterAudioClock& clock,
                                     LockFreePcmRingBuffer& ringBuffer,
                                     AudioOutputConfig config)
    : impl_(std::make_unique<Impl>()),
      clock_(clock),
      ringBuffer_(ringBuffer),
      config_(config) {
    config_.channels = 2; // Canonical interleaved stereo
    if (config_.sampleRate == 0) {
        config_.sampleRate = clock_.sampleRate();
    }
}

AudioOutputDevice::~AudioOutputDevice() {
    close();
}

core::Result<std::vector<AudioDeviceInfo>> AudioOutputDevice::enumeratePlaybackDevices() {
    ma_context ctx{};
    const auto backends = preferredBackends();
    const ma_result initRc = ma_context_init(
        backends.data(), static_cast<ma_uint32>(backends.size()), nullptr, &ctx);
    if (initRc != MA_SUCCESS) {
        return core::Err(core::ErrorCode::InvalidState,
                         "miniaudio context initialization failed (rc=" +
                             std::to_string(static_cast<int>(initRc)) + ")");
    }

    ma_device_info* pPlaybackInfos = nullptr;
    ma_uint32 playbackCount = 0;
    const ma_result devRc =
        ma_context_get_devices(&ctx, &pPlaybackInfos, &playbackCount, nullptr, nullptr);
    if (devRc != MA_SUCCESS) {
        (void)ma_context_uninit(&ctx);
        return core::Err(core::ErrorCode::InvalidState,
                         "miniaudio failed to enumerate playback devices");
    }

    const char* backendStr = ma_get_backend_name(ctx.backend);
    std::vector<AudioDeviceInfo> out;
    out.reserve(playbackCount);
    for (ma_uint32 i = 0; i < playbackCount; ++i) {
        AudioDeviceInfo info;
        info.name = pPlaybackInfos[i].name;
        info.backendName = (backendStr != nullptr) ? backendStr : "Unknown";
        info.isDefault = (pPlaybackInfos[i].isDefault != 0);
        out.push_back(std::move(info));
    }

    (void)ma_context_uninit(&ctx);
    return out;
}

core::Result<void> AudioOutputDevice::openDefaultDevice() {
    close();

    const auto backends = preferredBackends();
    const ma_result ctxRc = ma_context_init(
        backends.data(), static_cast<ma_uint32>(backends.size()), nullptr, &impl_->context);
    if (ctxRc != MA_SUCCESS) {
        return core::Err(core::ErrorCode::InvalidState,
                         "Failed to initialize miniaudio context");
    }
    impl_->contextInitialized = true;

    ma_device_config devCfg = ma_device_config_init(ma_device_type_playback);
    devCfg.playback.format = ma_format_f32;
    devCfg.playback.channels = config_.channels;
    devCfg.sampleRate = config_.sampleRate;
    devCfg.periodSizeInFrames = config_.periodSizeInFrames;
    devCfg.performanceProfile = ma_performance_profile_low_latency;
    devCfg.noClip = MA_FALSE;
    devCfg.dataCallback = &Impl::maDataCallback;
    devCfg.notificationCallback = &Impl::maNotificationCallback;
    devCfg.pUserData = this;

    const ma_result devRc = ma_device_init(&impl_->context, &devCfg, &impl_->device);
    if (devRc != MA_SUCCESS) {
        (void)ma_context_uninit(&impl_->context);
        impl_->contextInitialized = false;
        return core::Err(core::ErrorCode::NotFound,
                         "Failed to open default audio playback device (rc=" +
                             std::to_string(static_cast<int>(devRc)) + ")");
    }

    impl_->deviceInitialized = true;
    impl_->deviceStarted = false;
    return {};
}

core::Result<void> AudioOutputDevice::reopenDefaultDevice() {
    const bool wasStarted = isStarted();
    close();
    auto opened = openDefaultDevice();
    if (!opened) {
        return opened;
    }
    if (wasStarted) {
        return start();
    }
    return {};
}

core::Result<void> AudioOutputDevice::start() {
    if (!impl_->deviceInitialized) {
        return core::Err(core::ErrorCode::InvalidState, "AudioOutputDevice is not open");
    }
    if (impl_->deviceStarted) {
        return {};
    }
    if (ma_device_start(&impl_->device) != MA_SUCCESS) {
        return core::Err(core::ErrorCode::InvalidState, "Failed to start miniaudio device");
    }
    impl_->deviceStarted = true;
    return {};
}

void AudioOutputDevice::stop() {
    if (impl_->deviceInitialized && impl_->deviceStarted) {
        (void)ma_device_stop(&impl_->device);
        impl_->deviceStarted = false;
    }
}

void AudioOutputDevice::close() {
    stop();
    if (impl_->deviceInitialized) {
        ma_device_uninit(&impl_->device);
        impl_->deviceInitialized = false;
    }
    if (impl_->contextInitialized) {
        (void)ma_context_uninit(&impl_->context);
        impl_->contextInitialized = false;
    }
}

bool AudioOutputDevice::isOpen() const noexcept {
    return impl_->deviceInitialized;
}

bool AudioOutputDevice::isStarted() const noexcept {
    return impl_->deviceStarted;
}

std::string AudioOutputDevice::activeBackendName() const {
    if (!impl_->contextInitialized) {
        return {};
    }
    const char* name = ma_get_backend_name(impl_->context.backend);
    return (name != nullptr) ? std::string(name) : std::string{};
}

std::string AudioOutputDevice::activeDeviceName() const {
    if (!impl_->deviceInitialized) {
        return {};
    }
    char nameBuf[MA_MAX_DEVICE_NAME_LENGTH + 1]{};
    if (ma_device_get_name(
            &impl_->device, ma_device_type_playback, nameBuf, sizeof(nameBuf), nullptr) ==
        MA_SUCCESS) {
        return std::string(nameBuf);
    }
    return {};
}

void AudioOutputDevice::setMasterGainLinear(float gain) noexcept {
    const float safeGain = std::isfinite(gain) ? std::clamp(gain, 0.0f, 4.0f) : 0.0f;
    masterGainLinear_.store(safeGain, std::memory_order_release);
}

void AudioOutputDevice::renderCallback(float* outputInterleavedStereo,
                                       std::uint32_t frameCount) noexcept {
    if (outputInterleavedStereo == nullptr || frameCount == 0) {
        return;
    }

    constexpr std::size_t kStereo = 2U;
    const std::size_t totalSamples = static_cast<std::size_t>(frameCount) * kStereo;

    // Strictly real-time safe: zero heap allocations, zero locks, zero I/O, zero snapshot acquire.
    if (!clock_.isPlaying()) {
        std::memset(outputInterleavedStereo, 0, totalSamples * sizeof(float));
        return;
    }

    const std::uint64_t genBefore = clock_.seekGeneration();
    const std::size_t readFrames = ringBuffer_.read(outputInterleavedStereo, frameCount);

    if (readFrames < frameCount) {
        const std::size_t missingSamples =
            (static_cast<std::size_t>(frameCount) - readFrames) * kStereo;
        std::memset(outputInterleavedStereo + readFrames * kStereo,
                    0,
                    missingSamples * sizeof(float));
        underrunCount_.fetch_add(1, std::memory_order_relaxed);
    }

    const bool muted = masterMuted_.load(std::memory_order_relaxed);
    const float gain = muted ? 0.0f : masterGainLinear_.load(std::memory_order_relaxed);
    if (gain <= 0.0f) {
        std::memset(outputInterleavedStereo, 0, totalSamples * sizeof(float));
    } else if (gain != 1.0f) {
        for (std::size_t i = 0; i < totalSamples; ++i) {
            outputInterleavedStereo[i] =
                std::clamp(outputInterleavedStereo[i] * gain, -1.0f, 1.0f);
        }
    }

    (void)clock_.advanceSamplesIfGeneration(static_cast<std::int64_t>(frameCount), genBefore);
    renderedCallbackFrames_.fetch_add(frameCount, std::memory_order_relaxed);
}

} // namespace cutpro::audio
