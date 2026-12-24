#pragma once

#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <filesystem>
#include <vector>

namespace cutpro::core {

enum class EqFilterType : std::uint8_t {
    HighPass = 0,
    LowShelf = 1,
    Peaking = 2,
    HighShelf = 3,
    LowPass = 4,
};

struct ParametricEqBand {
    bool enabled = true;
    EqFilterType type = EqFilterType::Peaking;
    float frequencyHz = 1000.0f;
    float gainDb = 0.0f;
    float q = 0.707f;

    [[nodiscard]] friend bool operator==(const ParametricEqBand&,
                                         const ParametricEqBand&) noexcept = default;
};

struct CompressorSettings {
    bool enabled = false;
    float thresholdDb = -18.0f;
    float ratio = 4.0f;
    float attackMs = 10.0f;
    float releaseMs = 100.0f;
    float kneeDb = 3.0f;
    float makeupGainDb = 0.0f;

    [[nodiscard]] friend bool operator==(const CompressorSettings&,
                                         const CompressorSettings&) noexcept = default;
};

struct LimiterSettings {
    bool enabled = false;
    float ceilingDb = -1.0f;
    float releaseMs = 50.0f;

    [[nodiscard]] friend bool operator==(const LimiterSettings&,
                                         const LimiterSettings&) noexcept = default;
};

enum class NoiseReductionMode : std::uint8_t {
    Off = 0,
    Spectral = 1,
    AiOnnx = 2,
    AiRnnoise = 2, // Backward-compatible alias for schema v1
};

struct NoiseReductionSettings {
    NoiseReductionMode mode = NoiseReductionMode::Off;
    float strength = 0.5f;
    std::filesystem::path modelPath{};

    [[nodiscard]] constexpr bool isEnabled() const noexcept {
        return mode != NoiseReductionMode::Off && strength > 1e-4f;
    }

    [[nodiscard]] friend bool operator==(const NoiseReductionSettings&,
                                         const NoiseReductionSettings&) noexcept = default;
};

// Which part of a mixed recording a clip plays. Splitting a song into vocals and music uses two
// clips of the same media, one with each half.
enum class StemMode : std::uint8_t {
    FullMix = 0,
    Vocals = 1,
    Background = 2,
};

struct StemSettings {
    StemMode mode = StemMode::FullMix;
    float strength = 0.85f; // [0 .. 1]

    [[nodiscard]] constexpr bool isEnabled() const noexcept {
        return mode != StemMode::FullMix && strength > 1e-4f;
    }
    [[nodiscard]] friend bool operator==(const StemSettings&, const StemSettings&) noexcept = default;
};

// Speech cleanup: rumble cut, less mud, more presence, softer "s" sounds and an even level.
struct VoiceEnhanceSettings {
    bool enabled = false;
    float amount = 0.6f; // [0 .. 1]

    [[nodiscard]] constexpr bool isEnabled() const noexcept { return enabled && amount > 1e-4f; }
    [[nodiscard]] friend bool operator==(const VoiceEnhanceSettings&,
                                         const VoiceEnhanceSettings&) noexcept = default;
};

enum class VoiceCharacter : std::uint8_t {
    None = 0,
    Deep,
    High,
    Chipmunk,
    Monster,
    Robot,
    Alien,
    Telephone,
    Radio,
    Megaphone,
    Echo,
    Cave,
    Underwater,
};

struct VoiceChangerSettings {
    VoiceCharacter character = VoiceCharacter::None;
    float pitchSemitones = 0.0f; // [-12 .. +12], added to the character's own pitch
    float mix = 1.0f;            // [0 .. 1] changed against original voice

    [[nodiscard]] bool isEnabled() const noexcept {
        return (character != VoiceCharacter::None && mix > 1e-4f) ||
               pitchSemitones > 0.01f || pitchSemitones < -0.01f;
    }
    [[nodiscard]] friend bool operator==(const VoiceChangerSettings&,
                                         const VoiceChangerSettings&) noexcept = default;
};

// Result of a loudness measurement of the clip's audio. `gainDb` is what playback applies.
struct LoudnessSettings {
    bool enabled = false;
    float targetLufs = -14.0f;
    float measuredLufs = -100.0f;
    float gainDb = 0.0f;

    [[nodiscard]] friend bool operator==(const LoudnessSettings&,
                                         const LoudnessSettings&) noexcept = default;
};

// Three-band clip equalizer. The five-band parametric one lives on tracks and the master bus.
struct ClipToneSettings {
    float bassDb = 0.0f; // Each [-12 .. +12]
    float midDb = 0.0f;
    float trebleDb = 0.0f;

    [[nodiscard]] constexpr bool isEnabled() const noexcept {
        return bassDb != 0.0f || midDb != 0.0f || trebleDb != 0.0f;
    }
    [[nodiscard]] friend bool operator==(const ClipToneSettings&,
                                         const ClipToneSettings&) noexcept = default;
};

// Lowers a track (usually music) while a key track (usually speech) is audible.
struct DuckingSettings {
    bool enabled = false;
    float amountDb = 12.0f;     // [0 .. 36] how far the track drops
    float thresholdDb = -36.0f; // [-60 .. -6] key level that starts the drop
    float attackMs = 80.0f;     // [5 .. 1000]
    float releaseMs = 450.0f;   // [20 .. 4000]
    TrackId keyTrackId{};       // Empty: every track that is not ducked itself

    [[nodiscard]] friend bool operator==(const DuckingSettings&,
                                         const DuckingSettings&) noexcept = default;
};

struct AudioClipSettings {
    bool muted = false;
    AnimatableProperty<float> gainDb{0.0f};
    AnimatableProperty<float> pan{0.0f};
    RationalTime fadeInDuration{0, Rational{1, 1}};
    RationalTime fadeOutDuration{0, Rational{1, 1}};
    NoiseReductionSettings denoise;
    StemSettings stem{};
    VoiceEnhanceSettings enhance{};
    VoiceChangerSettings voiceChanger{};
    LoudnessSettings loudness{};
    ClipToneSettings tone{};

    [[nodiscard]] friend bool operator==(const AudioClipSettings&,
                                         const AudioClipSettings&) noexcept = default;
};

struct AudioChannelStrip {
    bool muted = false;
    bool eqEnabled = true;
    AnimatableProperty<float> gainDb{0.0f};
    AnimatableProperty<float> pan{0.0f};
    std::vector<ParametricEqBand> eqBands;
    CompressorSettings compressor;
    LimiterSettings limiter;
    NoiseReductionSettings denoise;
    DuckingSettings ducking{}; // Tracks only; ignored on the master bus

    [[nodiscard]] friend bool operator==(const AudioChannelStrip&,
                                         const AudioChannelStrip&) noexcept = default;
};

} // namespace cutpro::core
