#pragma once

#include <cutpro/export/presets/export_options.h>

#include <optional>
#include <string>

namespace cutpro::export_engine {

// What this computer can encode depends on its graphics chip and driver, so it is tried out: one
// frame goes through the encoder. Answers are kept for the run of the app. Thread-safe.
struct EncoderQuestion {
    VideoCodecPreference codec = VideoCodecPreference::H264;
    PictureSize size;
    core::Rational frameRate = core::kRate30;
    [[nodiscard]] friend bool operator==(const EncoderQuestion&, const EncoderQuestion&) noexcept = default;
};

// The name of the encoder, empty when none can do it, or nothing when it was not tried yet.
[[nodiscard]] std::optional<std::string> knownEncoder(const EncoderQuestion& question);

// Tries it unless the answer is known. Takes a moment: not for the UI thread.
std::string findEncoder(const EncoderQuestion& question);

} // namespace cutpro::export_engine
