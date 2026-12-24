#include <cutpro/ai/speech/speech_synthesizer.h>

namespace cutpro::ai {

namespace {

class NoSpeechSynthesizer final : public ISpeechSynthesizer {
public:
    core::Result<std::vector<SpeechVoice>> voices() override {
        return core::Err(core::ErrorCode::InvalidState, "Text-to-speech is not available on this system yet");
    }
    core::Result<SynthesizedSpeech> speak(std::string_view, const SpeechOptions&) override {
        return core::Err(core::ErrorCode::InvalidState, "Text-to-speech is not available on this system yet");
    }
};

} // namespace

std::unique_ptr<ISpeechSynthesizer> createSystemSpeechSynthesizer() {
    return std::make_unique<NoSpeechSynthesizer>();
}

} // namespace cutpro::ai
