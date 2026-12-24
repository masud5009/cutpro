#include <cutpro/ai/speech/speech_synthesizer.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cutpro::ai {

core::Result<SynthesizedSpeech> decodePcm16Wav(const std::vector<std::uint8_t>& wav) {
    const auto u16 = [&](std::size_t at) {
        return static_cast<std::uint32_t>(wav[at]) | (static_cast<std::uint32_t>(wav[at + 1]) << 8);
    };
    const auto u32 = [&](std::size_t at) { return u16(at) | (u16(at + 2) << 16); };
    const auto bad = [](const char* why) { return core::Err(core::ErrorCode::DecodeError, why); };
    if (wav.size() < 12 || std::memcmp(wav.data(), "RIFF", 4) != 0 || std::memcmp(wav.data() + 8, "WAVE", 4) != 0) {
        return bad("The voice did not return a .wav");
    }
    SynthesizedSpeech out;
    std::uint32_t channels = 0;
    for (std::size_t at = 12; at + 8 <= wav.size();) {
        const std::size_t body = at + 8;
        const std::size_t size = std::min<std::size_t>(u32(at + 4), wav.size() - body);
        if (std::memcmp(wav.data() + at, "fmt ", 4) == 0 && size >= 16) {
            channels = u16(body + 2);
            out.sampleRate = u32(body + 4);
            if ((channels != 1 && channels != 2) || u16(body + 14) != 16 || out.sampleRate < 8000 ||
                out.sampleRate > 192000) {
                return bad("The voice returned an unsupported sound format");
            }
        } else if (std::memcmp(wav.data() + at, "data", 4) == 0) {
            if (channels == 0) {
                break;
            }
            const std::size_t frames = size / (2U * channels);
            out.mono.reserve(frames);
            for (std::size_t i = 0; i < frames; ++i) {
                float sum = 0.0f;
                for (std::uint32_t c = 0; c < channels; ++c) {
                    sum += static_cast<float>(static_cast<std::int16_t>(u16(body + (i * channels + c) * 2U)));
                }
                out.mono.push_back(sum / (32768.0f * static_cast<float>(channels)));
            }
            return out;
        }
        at = body + size + (size & 1U);
    }
    return bad("The voice returned no sound");
}

void trimSilence(SynthesizedSpeech& speech) {
    constexpr float kSilence = 0.003f; // About -50 dB
    const auto loud = [](float s) { return std::abs(s) > kSilence; };
    const auto pad = static_cast<std::ptrdiff_t>(speech.sampleRate / 20); // 50 ms
    const auto first = std::find_if(speech.mono.begin(), speech.mono.end(), loud);
    if (first == speech.mono.end()) {
        return;
    }
    const auto last = std::find_if(speech.mono.rbegin(), speech.mono.rend(), loud).base();
    const std::ptrdiff_t from = std::max<std::ptrdiff_t>(0, first - speech.mono.begin() - pad);
    const std::ptrdiff_t to =
        std::min<std::ptrdiff_t>(std::ssize(speech.mono), last - speech.mono.begin() + pad);
    speech.mono = std::vector<float>(speech.mono.begin() + from, speech.mono.begin() + to);

    const core::Rational ms{1000, 1};
    const auto cut = static_cast<std::int64_t>(from * 1000 / static_cast<std::ptrdiff_t>(speech.sampleRate));
    const auto length =
        static_cast<std::int64_t>(speech.mono.size() * 1000U / std::max<std::uint32_t>(1, speech.sampleRate));
    for (core::TimedWord& w : speech.words) {
        const std::int64_t start =
            std::clamp<std::int64_t>(w.startOffset.rescaledTo(ms).value() - cut, 0, std::max<std::int64_t>(0, length - 20));
        w.startOffset = core::RationalTime{start, ms};
        w.duration = core::RationalTime{
            std::clamp<std::int64_t>(w.duration.rescaledTo(ms).value(), 20, std::max<std::int64_t>(20, length - start)), ms};
    }
}

} // namespace cutpro::ai
