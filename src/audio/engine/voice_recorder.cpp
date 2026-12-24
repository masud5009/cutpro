#include <cutpro/audio/engine/voice_recorder.h>

#include <cutpro/audio/analysis/audio_file_tools.h>

#include "miniaudio_config.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

namespace cutpro::audio {

namespace {

constexpr std::uint32_t kRate = 48000;

[[nodiscard]] ma_result initContext(ma_context& context) {
#if defined(_WIN32)
    constexpr ma_backend backends[] = {ma_backend_wasapi, ma_backend_dsound, ma_backend_winmm};
    return ma_context_init(backends, 3U, nullptr, &context);
#else
    return ma_context_init(nullptr, 0U, nullptr, &context);
#endif
}

} // namespace

struct VoiceRecorder::Device {
    ma_context context{};
    ma_device device{};
    bool contextReady = false;
    bool deviceReady = false;

    ~Device() {
        if (deviceReady) {
            ma_device_uninit(&device);
        }
        if (contextReady) {
            (void)ma_context_uninit(&context);
        }
    }

    static void onData(ma_device* device, void*, const void* input, ma_uint32 frames) noexcept {
        if (device != nullptr && device->pUserData != nullptr && input != nullptr) {
            static_cast<VoiceRecorder*>(device->pUserData)
                ->captureCallback(static_cast<const float*>(input), frames);
        }
    }
};

struct VoiceRecorder::File {
    WavFileWriter writer;
    std::optional<core::Error> error; // Written by the writer thread, read after it has ended
};

VoiceRecorder::VoiceRecorder() = default;

VoiceRecorder::~VoiceRecorder() {
    cancel();
}

core::Result<std::vector<AudioDeviceInfo>> VoiceRecorder::enumerateMicrophones() {
    Device d;
    if (initContext(d.context) != MA_SUCCESS) {
        return core::Err(core::ErrorCode::InvalidState, "Audio input is not available");
    }
    d.contextReady = true;
    ma_device_info* infos = nullptr;
    ma_uint32 count = 0;
    if (ma_context_get_devices(&d.context, nullptr, nullptr, &infos, &count) != MA_SUCCESS) {
        return core::Err(core::ErrorCode::InvalidState, "Could not list the microphones");
    }
    const char* backend = ma_get_backend_name(d.context.backend);
    std::vector<AudioDeviceInfo> out;
    for (ma_uint32 i = 0; i < count; ++i) {
        out.push_back({infos[i].name, backend != nullptr ? backend : "", infos[i].isDefault != 0});
    }
    return out;
}

core::Result<void> VoiceRecorder::startWithoutDevice(const std::filesystem::path& wavFile) {
    if (isRecording()) {
        return core::Err(core::ErrorCode::InvalidState, "Already recording");
    }
    auto writer = WavFileWriter::create(wavFile, kRate, WavFileWriter::Depth::Pcm24);
    if (!writer) {
        return core::Err(writer.error().code, writer.error().message);
    }
    file_ = std::make_unique<File>(File{std::move(writer.value()), std::nullopt});
    ring_.clear();
    captured_ = 0;
    dropped_ = 0;
    peak_ = 0.0f;
    writer_ = std::jthread([this](std::stop_token stop) { writeLoop(std::move(stop)); });
    accepting_ = true;
    return core::Result<void>::ok();
}

core::Result<void> VoiceRecorder::start(const std::filesystem::path& wavFile,
                                        const std::string& deviceName) {
    if (isRecording()) {
        return core::Err(core::ErrorCode::InvalidState, "Already recording");
    }
    auto d = std::make_unique<Device>();
    if (initContext(d->context) != MA_SUCCESS) {
        return core::Err(core::ErrorCode::InvalidState, "Audio input is not available");
    }
    d->contextReady = true;

    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_f32;
    config.capture.channels = 2;
    config.sampleRate = kRate;
    config.dataCallback = &Device::onData;
    config.pUserData = this;
    ma_device_id chosen{};
    if (!deviceName.empty()) {
        ma_device_info* infos = nullptr;
        ma_uint32 count = 0;
        bool found = false;
        if (ma_context_get_devices(&d->context, nullptr, nullptr, &infos, &count) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < count && !found; ++i) {
                if (deviceName == infos[i].name) {
                    chosen = infos[i].id;
                    found = true;
                }
            }
        }
        if (!found) {
            return core::Err(core::ErrorCode::NotFound, "Microphone '" + deviceName + "' is not connected");
        }
        config.capture.pDeviceID = &chosen;
    }
    if (ma_device_init(&d->context, &config, &d->device) != MA_SUCCESS) {
        return core::Err(core::ErrorCode::NotFound,
                         "No microphone could be opened. Check that one is connected and that "
                         "Windows privacy settings allow desktop apps to use it.");
    }
    d->deviceReady = true;

    if (auto ready = startWithoutDevice(wavFile); !ready) {
        return ready;
    }
    if (ma_device_start(&d->device) != MA_SUCCESS) {
        cancel();
        return core::Err(core::ErrorCode::InvalidState, "The microphone could not be started");
    }
    device_ = std::move(d);
    return core::Result<void>::ok();
}

void VoiceRecorder::captureCallback(const float* interleavedStereo, std::uint32_t frameCount) noexcept {
    if (!accepting_.load(std::memory_order_acquire) || interleavedStereo == nullptr) {
        return;
    }
    float peak = peak_.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i < static_cast<std::size_t>(frameCount) * 2U; ++i) {
        peak = std::max(peak, std::min(1.0f, std::abs(interleavedStereo[i])));
    }
    peak_.store(peak, std::memory_order_relaxed);
    const std::size_t written = ring_.write(interleavedStereo, frameCount);
    captured_.fetch_add(written, std::memory_order_relaxed);
    if (written < frameCount) {
        dropped_.fetch_add(frameCount - written, std::memory_order_relaxed);
    }
}

void VoiceRecorder::writeLoop(std::stop_token stop) {
    std::vector<float> block(4096U * 2U);
    for (;;) {
        const bool last = stop.stop_requested(); // Read before draining, so nothing is left behind
        while (const std::size_t n = ring_.read(block.data(), 4096U)) {
            if (!file_->error.has_value()) {
                if (const auto done = file_->writer.writeFrames(block.data(), n); !done) {
                    file_->error = done.error();
                }
            }
        }
        if (last) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

void VoiceRecorder::closeDevice() {
    device_.reset(); // Returns once no callback is running
    accepting_ = false;
    if (writer_.joinable()) {
        writer_.request_stop();
        writer_.join();
    }
    writer_ = {};
}

core::Result<void> VoiceRecorder::stop() {
    if (!isRecording()) {
        return core::Err(core::ErrorCode::InvalidState, "Not recording");
    }
    closeDevice();
    const std::unique_ptr<File> file = std::move(file_);
    if (file->error.has_value()) {
        return core::Err(file->error->code, file->error->message);
    }
    if (file->writer.framesWritten() == 0U) {
        return core::Err(core::ErrorCode::InvalidState, "Nothing was recorded");
    }
    return file->writer.finish();
}

void VoiceRecorder::cancel() {
    closeDevice();
    file_.reset();
}

double VoiceRecorder::recordedSeconds() const noexcept {
    return static_cast<double>(captured_.load(std::memory_order_relaxed)) / kRate;
}

} // namespace cutpro::audio
