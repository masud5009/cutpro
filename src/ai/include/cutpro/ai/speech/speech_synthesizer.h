#pragma once

#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/result.h>

#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::ai {

struct SpeechVoice {
    std::string id;
    std::string name;
    std::string language; // BCP 47, e.g. "en-US"
    bool female = false;
};

struct SpeechOptions {
    static constexpr double kMinRate = 0.5;
    static constexpr double kMaxRate = 3.0;

    std::string voiceId; // Empty: the default voice
    double rate = 1.0;
    double pitch = 1.0; // [0.5 .. 1.5]
};

struct SynthesizedSpeech {
    std::uint32_t sampleRate = 0;
    std::vector<float> mono;
    std::vector<core::TimedWord> words; // One per word of the text, timed from the first sample
};

// Text-to-speech. Implementations may block, so call them on a worker thread.
class ISpeechSynthesizer {
public:
    virtual ~ISpeechSynthesizer() = default;

    [[nodiscard]] virtual core::Result<std::vector<SpeechVoice>> voices() = 0;
    [[nodiscard]] virtual core::Result<SynthesizedSpeech> speak(std::string_view utf8Text,
                                                                const SpeechOptions& options) = 0;
};

// The voices installed in the operating system. They work offline. Where there is no support for
// them yet, `voices()` is an error.
[[nodiscard]] std::unique_ptr<ISpeechSynthesizer> createSystemSpeechSynthesizer();

// Mono or stereo 16-bit PCM `.wav` data as mono samples.
[[nodiscard]] core::Result<SynthesizedSpeech> decodePcm16Wav(const std::vector<std::uint8_t>& wav);

// Cuts the silence off both ends and moves the word times along.
void trimSilence(SynthesizedSpeech& speech);

} // namespace cutpro::ai
