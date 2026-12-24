#include <cutpro/ai/speech/speech_synthesizer.h>

#include <cutpro/core/model/caption_text.h>
#include <cutpro/core/serialization/subtitle_io.h>

#pragma warning(push, 0)
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.SpeechSynthesis.h>
#include <winrt/Windows.Storage.Streams.h>
#pragma warning(pop)

#include <algorithm>
#include <cmath>
#include <optional>
#include <thread>
#include <utility>

namespace cutpro::ai {

namespace {

namespace speech = winrt::Windows::Media::SpeechSynthesis;

const core::Rational kMillis{1000, 1};

// Runs `work` on a thread of its own in the multithreaded COM apartment, where waiting for WinRT is
// allowed whatever the calling thread is set up as.
template <typename T, typename Work>
[[nodiscard]] core::Result<T> onComThread(Work work) {
    std::optional<core::Result<T>> result;
    std::thread([&] {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            result.emplace(work());
        } catch (const winrt::hresult_error& e) {
            result.emplace(core::Err(core::ErrorCode::InvalidState,
                                     "Windows speech failed: " + winrt::to_string(e.message())));
        } catch (const std::exception& e) {
            result.emplace(core::Err(core::ErrorCode::InternalError, e.what()));
        }
        winrt::clear_factory_cache();
        winrt::uninit_apartment();
    }).join();
    return std::move(*result);
}

// Start times of words by their UTF-16 position in the text
struct Boundary {
    std::int32_t position = 0;
    std::int64_t ms = 0;
};

[[nodiscard]] std::vector<Boundary> wordBoundaries(const speech::SpeechSynthesisStream& stream) {
    std::vector<Boundary> out;
    for (const auto& track : stream.TimedMetadataTracks()) {
        if (track.Id() != L"SpeechWord") {
            continue;
        }
        for (const auto& cue : track.Cues()) {
            const auto word = cue.try_as<winrt::Windows::Media::Core::SpeechCue>();
            if (word != nullptr && word.StartPositionInInput() != nullptr) {
                out.push_back(Boundary{
                    word.StartPositionInInput().Value(),
                    std::chrono::duration_cast<std::chrono::milliseconds>(cue.StartTime()).count()});
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const Boundary& a, const Boundary& b) { return a.position < b.position; });
    return out;
}

[[nodiscard]] std::vector<core::TimedWord> timedWords(std::string_view text,
                                                      const std::vector<Boundary>& boundaries,
                                                      std::int64_t lengthMs) {
    const std::vector<std::string_view> tokens = core::splitWords(text);
    std::vector<core::TimedWord> out =
        core::SubtitleIo::buildProportionalTimedWords(text, core::RationalTime{std::max<std::int64_t>(1, lengthMs), kMillis});
    if (boundaries.empty()) {
        return out;
    }
    std::vector<std::int64_t> starts(tokens.size());
    std::size_t next = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto offset = static_cast<std::size_t>(tokens[i].data() - text.data());
        const auto end = static_cast<std::int32_t>(
            winrt::to_hstring(text.substr(0, offset + tokens[i].size())).size());
        // A word without a boundary of its own (a dash, say) starts with the one after it
        starts[i] = next < boundaries.size() ? boundaries[next].ms : lengthMs;
        while (next < boundaries.size() && boundaries[next].position < end) {
            ++next;
        }
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::int64_t end = i + 1 < out.size() ? starts[i + 1] : lengthMs;
        out[i].startOffset = core::RationalTime{starts[i], kMillis};
        out[i].duration = core::RationalTime{std::max<std::int64_t>(20, end - starts[i]), kMillis};
    }
    return out;
}

class WinRtSpeechSynthesizer final : public ISpeechSynthesizer {
public:
    core::Result<std::vector<SpeechVoice>> voices() override {
        return onComThread<std::vector<SpeechVoice>>([]() -> core::Result<std::vector<SpeechVoice>> {
            std::vector<SpeechVoice> out;
            for (const speech::VoiceInformation& v : speech::SpeechSynthesizer::AllVoices()) {
                out.push_back(SpeechVoice{winrt::to_string(v.Id()),
                                          winrt::to_string(v.DisplayName()),
                                          winrt::to_string(v.Language()),
                                          v.Gender() == speech::VoiceGender::Female});
            }
            std::stable_sort(out.begin(), out.end(), [](const SpeechVoice& a, const SpeechVoice& b) {
                return std::pair(a.language, a.name) < std::pair(b.language, b.name);
            });
            return out;
        });
    }

    core::Result<SynthesizedSpeech> speak(std::string_view text, const SpeechOptions& options) override {
        return onComThread<SynthesizedSpeech>([&]() -> core::Result<SynthesizedSpeech> {
            const speech::SpeechSynthesizer synthesizer;
            if (!options.voiceId.empty()) {
                bool found = false;
                for (const speech::VoiceInformation& v : speech::SpeechSynthesizer::AllVoices()) {
                    if (winrt::to_string(v.Id()) == options.voiceId) {
                        synthesizer.Voice(v);
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    return core::Err(core::ErrorCode::NotFound, "This voice is no longer installed");
                }
            }
            const auto settings = synthesizer.Options();
            settings.SpeakingRate(std::clamp(options.rate, SpeechOptions::kMinRate, SpeechOptions::kMaxRate));
            settings.AudioPitch(std::clamp(options.pitch, 0.5, 1.5));
            settings.IncludeWordBoundaryMetadata(true);
            const auto stream = synthesizer.SynthesizeTextToStreamAsync(winrt::to_hstring(text)).get();

            const auto size = static_cast<std::uint32_t>(std::min<std::uint64_t>(stream.Size(), 512ULL * 1024 * 1024));
            const winrt::Windows::Storage::Streams::DataReader reader{stream.GetInputStreamAt(0)};
            const std::uint32_t loaded = reader.LoadAsync(size).get();
            std::vector<std::uint8_t> wav(loaded);
            reader.ReadBytes(wav);

            auto out = decodePcm16Wav(wav);
            if (!out) return core::Err(out.error().code, out.error().message);
            const auto lengthMs = static_cast<std::int64_t>(out->mono.size() * 1000U / out->sampleRate);
            out->words = timedWords(text, wordBoundaries(stream), lengthMs);
            trimSilence(*out);
            return out;
        });
    }
};

} // namespace

std::unique_ptr<ISpeechSynthesizer> createSystemSpeechSynthesizer() {
    return std::make_unique<WinRtSpeechSynthesizer>();
}

} // namespace cutpro::ai
