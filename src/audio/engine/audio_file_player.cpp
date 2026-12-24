#include <cutpro/audio/engine/audio_file_player.h>

#include <cutpro/audio/mixer/audio_clip_decoder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>
#include <vector>

namespace cutpro::audio {

AudioFilePlayer::~AudioFilePlayer() {
    stop();
}

core::Result<void> AudioFilePlayer::play(const std::filesystem::path& file, double durationSeconds) {
    stop();
    auto device = std::make_unique<AudioOutputDevice>(clock_, ring_);
    if (auto opened = device->openDefaultDevice(); !opened) {
        return opened;
    }
    ring_.clear();
    clock_.seekSamples(0);
    clock_.play();
    totalFrames_ = std::llround(std::max(0.0, durationSeconds) * 48000.0);
    active_ = true;
    device_ = std::move(device);
    feeder_ = std::jthread(
        [this, file](std::stop_token stopToken) { feedLoop(std::move(stopToken), file); });
    return device_->start();
}

void AudioFilePlayer::stop() {
    if (feeder_.joinable()) {
        feeder_.request_stop();
        feeder_.join();
    }
    active_ = false;
    device_.reset();
    clock_.pause();
}

bool AudioFilePlayer::isPlaying() const noexcept {
    return active_ && clock_.currentSample() < totalFrames_;
}

double AudioFilePlayer::positionSeconds() const noexcept {
    return active_ ? static_cast<double>(clock_.currentSample()) / 48000.0 : 0.0;
}

void AudioFilePlayer::feedLoop(std::stop_token stopToken, std::filesystem::path file) {
    auto decoder = AudioClipDecoder::open(file, 48000);
    if (!decoder) {
        active_ = false;
        return;
    }
    std::vector<float> block(2048U * 2U);
    for (std::int64_t at = 0; at < totalFrames_ && !stopToken.stop_requested();) {
        const auto frames = static_cast<std::size_t>(std::min<std::int64_t>(2048, totalFrames_ - at));
        if (ring_.availableToWrite() < frames) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        (void)decoder.value()->readStereoFrames(at, frames, block.data());
        at += static_cast<std::int64_t>(ring_.write(block.data(), frames));
    }
}

} // namespace cutpro::audio
