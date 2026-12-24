#pragma once

#include <cutpro/core/model/audio_model.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace cutpro::audio {

struct VoiceCharacterInfo {
    core::VoiceCharacter character = core::VoiceCharacter::None;
    std::string_view name;
    std::string_view description;
};

[[nodiscard]] std::span<const VoiceCharacterInfo> voiceCharacters() noexcept;

// All voice processing of one clip, in order: vocals / background split, noise reduction, voice
// enhancement, voice changer, tone. Stages are created when first used and keep their state from
// block to block. Runs on the audio prefetch and export threads, never in the device callback.
class ClipVoiceChain {
public:
    ClipVoiceChain();
    ~ClipVoiceChain();
    ClipVoiceChain(ClipVoiceChain&&) noexcept;
    ClipVoiceChain& operator=(ClipVoiceChain&&) noexcept;

    [[nodiscard]] static bool isNeeded(const core::AudioClipSettings& settings) noexcept;

    // Applies new settings without a break in the sound.
    void configure(const core::AudioClipSettings& settings, std::uint32_t sampleRate);

    // Frames the output lags behind the input at the current settings.
    [[nodiscard]] std::size_t latencyFrames() const noexcept;

    void reset() noexcept;
    void processBlock(float* interleavedStereo, std::size_t frameCount) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cutpro::audio
