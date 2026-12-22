#pragma once

#include <cutpro/audio/mixer/multi_track_mixer.h>
#include <cutpro/core/result.h>
#include <cutpro/core/time/time_range.h>
#include <cutpro/core/timeline/sequence_snapshot.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <vector>

namespace cutpro::ai {

struct ExtractedMono16kAudio {
    static constexpr std::uint32_t kSampleRate = 16000;

    std::vector<float> samples; // Contiguous 16 kHz mono float32 PCM in [-1.0, +1.0]
    core::RationalTime timelineStartOffset{0, core::Rational{16000, 1}};
    core::RationalTime duration{0, core::Rational{16000, 1}};
};

// Off-thread bounded-chunk audio resampler (`SwrContext` RAII) converting either an active
// `SequenceSnapshot` mix (`48 kHz` stereo -> `16 kHz` mono) or a standalone media file into
// contiguous `16 kHz` mono `float32` PCM for `whisper.cpp`.
class AudioExtractor16k {
public:
    using ProgressFn = std::function<void(double progress01)>;

    [[nodiscard]] static core::Result<ExtractedMono16kAudio> extractFromSequence(
        const core::SequenceSnapshot& snapshot,
        std::optional<core::TimeRange> range = std::nullopt,
        audio::AudioMediaPathResolver pathResolver = {},
        std::stop_token stopToken = {},
        ProgressFn onProgress = {});

    [[nodiscard]] static core::Result<ExtractedMono16kAudio> extractFromMediaFile(
        const std::filesystem::path& filePath,
        std::optional<core::TimeRange> sourceRange = std::nullopt,
        core::RationalTime timelineStartOffset = core::RationalTime{0, core::Rational{16000, 1}},
        std::stop_token stopToken = {},
        ProgressFn onProgress = {});
};

} // namespace cutpro::ai
