#pragma once

#include <cstdint>
#include <span>
#include <stop_token>
#include <string_view>
#include <vector>

namespace cutpro::audio {

enum class SoundKind : std::uint8_t { Music = 0, Effect = 1 };

struct SoundLibraryItem {
    std::string_view id;
    std::string_view name;
    SoundKind kind = SoundKind::Music;
    std::string_view category;
    std::string_view description;
    double durationSeconds = 0.0;
    double bpm = 0.0; // Music only
};

// Licence text attached to every built-in sound that is added to a project
inline constexpr std::string_view kBuiltInSoundLicense =
    "CutPro built-in sound. Composed and synthesized by CutPro, no recordings or samples used. "
    "Free for personal and commercial use, no credit needed.";

// Built-in music and sound effects. Nothing is recorded or sampled: every item is written as notes
// and synthesis settings in this library and rendered on this computer, always with the same result.
[[nodiscard]] std::span<const SoundLibraryItem> soundLibrary() noexcept;
[[nodiscard]] const SoundLibraryItem* findSoundLibraryItem(std::string_view id) noexcept;

// Renders an item as interleaved stereo at 48 kHz. Music repeats without a seam. Empty when the
// id is unknown or `stop` was requested.
[[nodiscard]] std::vector<float> renderSoundLibraryItem(std::string_view id, std::stop_token stop = {});

} // namespace cutpro::audio
