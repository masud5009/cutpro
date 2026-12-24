#pragma once

#include <cutpro/ai/speech/speech_synthesizer.h>
#include <cutpro/core/result.h>
#include <cutpro/core/serialization/subtitle_io.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::ai {

struct NarrationLine {
    std::string text;
    double startSeconds = 0.0; // Timeline time
};

struct Narration {
    double startSeconds = 0.0;    // Timeline time of the first sample
    double durationSeconds = 0.0;
    std::size_t spedUpLines = 0;  // Read faster to be done before the next line
    std::size_t lateLines = 0;    // Start late because the line before did not fit
    std::vector<core::TimedCaptionCue> cues; // Captions with the exact time of every word
};

// Reads the lines aloud into one `.wav`, each at its own time. A line that takes longer than the
// time to the next one is read again, faster, up to 1.6 times the chosen rate.
[[nodiscard]] core::Result<Narration> renderNarration(ISpeechSynthesizer& synthesizer,
                                                      const std::vector<NarrationLine>& lines,
                                                      const SpeechOptions& options,
                                                      const std::filesystem::path& wavFile,
                                                      std::function<void(double)> onProgress = {},
                                                      std::stop_token stop = {});

// Sentences of a longer text, to be read one after the other from `startSeconds`.
[[nodiscard]] std::vector<NarrationLine> splitIntoSentences(std::string_view text, double startSeconds);

} // namespace cutpro::ai
