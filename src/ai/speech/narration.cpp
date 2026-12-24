#include <cutpro/ai/speech/narration.h>

#include <cutpro/audio/analysis/audio_file_tools.h>
#include <cutpro/core/model/caption_text.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <system_error>
#include <utility>

namespace cutpro::ai {

namespace {

const core::Rational kMillis{1000, 1};
constexpr double kMostSpeedUp = 1.6;
constexpr double kBreathSeconds = 0.08; // Between lines that follow each other directly

[[nodiscard]] double lengthOf(const SynthesizedSpeech& s) {
    return static_cast<double>(s.mono.size()) / std::max<std::uint32_t>(1, s.sampleRate);
}

[[nodiscard]] core::RationalTime millis(double seconds) {
    return core::RationalTime{std::llround(seconds * 1000.0), kMillis};
}

[[nodiscard]] core::Result<void> writeMono(audio::WavFileWriter& writer,
                                           const float* mono,
                                           std::uint64_t frames) {
    constexpr std::uint64_t kChunk = 8192;
    std::vector<float> stereo;
    for (std::uint64_t done = 0; done < frames;) {
        const auto n = static_cast<std::size_t>(std::min(kChunk, frames - done));
        stereo.assign(n * 2U, 0.0f);
        for (std::size_t i = 0; mono != nullptr && i < n; ++i) {
            stereo[2 * i] = stereo[2 * i + 1] = mono[done + i];
        }
        if (auto written = writer.writeFrames(stereo.data(), n); !written) {
            return written;
        }
        done += n;
    }
    return core::Result<void>::ok();
}

} // namespace

core::Result<Narration> renderNarration(ISpeechSynthesizer& synthesizer,
                                        const std::vector<NarrationLine>& lines,
                                        const SpeechOptions& options,
                                        const std::filesystem::path& wavFile,
                                        std::function<void(double)> onProgress,
                                        std::stop_token stop) {
    std::vector<const NarrationLine*> spoken;
    for (const NarrationLine& line : lines) {
        const auto words = core::splitWords(line.text);
        if (std::any_of(words.begin(), words.end(), [](auto w) { return !core::normalizedWord(w).empty(); })) {
            spoken.push_back(&line);
        }
    }
    if (spoken.empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "There is no text to read");
    }
    Narration out;
    out.startSeconds = std::max(0.0, spoken.front()->startSeconds);
    std::optional<audio::WavFileWriter> writer;
    std::uint32_t rate = 0;
    const auto fail = [&](const core::Error& error) {
        writer.reset();
        std::error_code ec;
        std::filesystem::remove(wavFile, ec);
        return core::Err(error.code, error.message);
    };

    for (std::size_t i = 0; i < spoken.size(); ++i) {
        if (stop.stop_requested()) {
            return fail({core::ErrorCode::Cancelled, "Cancelled"});
        }
        const double written =
            writer.has_value() ? static_cast<double>(writer->framesWritten()) / rate : 0.0;
        const double wanted = std::max(0.0, spoken[i]->startSeconds - out.startSeconds);
        const double start = i == 0 ? 0.0 : std::max(wanted, written + kBreathSeconds);
        const bool hasOwnTime = i > 0 && spoken[i]->startSeconds > spoken[i - 1]->startSeconds;
        out.lateLines += hasOwnTime && start > wanted + 0.15 ? 1U : 0U;

        auto speech = synthesizer.speak(spoken[i]->text, options);
        if (!speech) return fail(speech.error());
        if (i + 1 < spoken.size()) {
            const double room = spoken[i + 1]->startSeconds - out.startSeconds - start - kBreathSeconds;
            // Lines meant to follow each other directly share one start time
            if (spoken[i + 1]->startSeconds > spoken[i]->startSeconds && lengthOf(*speech) > room) {
                SpeechOptions faster = options;
                const double needed = room > 0.0 ? lengthOf(*speech) / room * 1.03 : kMostSpeedUp;
                faster.rate = std::min(options.rate * std::min(needed, kMostSpeedUp), SpeechOptions::kMaxRate);
                if (faster.rate > options.rate) {
                    speech = synthesizer.speak(spoken[i]->text, faster);
                    if (!speech) return fail(speech.error());
                    ++out.spedUpLines;
                }
            }
        }
        if (!writer.has_value()) {
            rate = speech->sampleRate;
            auto created = audio::WavFileWriter::create(wavFile, rate, audio::WavFileWriter::Depth::Pcm16);
            if (!created) return fail(created.error());
            writer.emplace(std::move(created.value()));
        } else if (speech->sampleRate != rate) {
            return fail({core::ErrorCode::InternalError, "The voice changed its sound format"});
        }
        const auto startFrame = static_cast<std::uint64_t>(std::llround(start * rate));
        if (startFrame > writer->framesWritten()) {
            if (auto silence = writeMono(*writer, nullptr, startFrame - writer->framesWritten()); !silence) {
                return fail(silence.error());
            }
        }
        if (auto voice = writeMono(*writer, speech->mono.data(), speech->mono.size()); !voice) {
            return fail(voice.error());
        }

        core::TimedCaptionCue cue;
        cue.startTime = millis(out.startSeconds + start);
        cue.duration = millis(lengthOf(*speech));
        cue.text = spoken[i]->text;
        cue.words = std::move(speech->words);
        out.cues.push_back(std::move(cue));
        if (onProgress) {
            onProgress(static_cast<double>(i + 1) / static_cast<double>(spoken.size()));
        }
    }
    out.durationSeconds = static_cast<double>(writer->framesWritten()) / rate;
    if (auto finished = writer->finish(); !finished) return fail(finished.error());
    return out;
}

std::vector<NarrationLine> splitIntoSentences(std::string_view text, double startSeconds) {
    std::vector<NarrationLine> out;
    std::string sentence;
    const auto flush = [&] {
        if (!sentence.empty()) {
            out.push_back(NarrationLine{std::move(sentence), startSeconds});
            sentence.clear();
        }
    };
    for (std::size_t pos = 0; pos <= text.size();) {
        const std::size_t end = std::min(text.find('\n', pos), text.size());
        for (const std::string_view word : core::splitWords(text.substr(pos, end - pos))) {
            sentence.append(sentence.empty() ? "" : " ").append(word);
            for (const std::string_view mark : {".", "!", "?", "\xE0\xA5\xA4", "\xD8\x9F"}) {
                // "Dr." and "3." do not end a sentence
                if (word.ends_with(mark) && (mark != "." || core::normalizedWord(word).size() > 2)) {
                    flush();
                    break;
                }
            }
        }
        flush();
        pos = end + 1;
    }
    return out;
}

} // namespace cutpro::ai
