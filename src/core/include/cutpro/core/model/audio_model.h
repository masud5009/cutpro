#pragma once

#include <cutpro/core/model/animatable.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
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
    AiRnnoise = 2,
};

struct NoiseReductionSettings {
    NoiseReductionMode mode = NoiseReductionMode::Off;
    float strength = 0.5f;

    [[nodiscard]] friend bool operator==(const NoiseReductionSettings&,
                                         const NoiseReductionSettings&) noexcept = default;
};

struct AudioClipSettings {
    bool muted = false;
    AnimatableProperty<float> gainDb{0.0f};
    AnimatableProperty<float> pan{0.0f};
    RationalTime fadeInDuration{0, Rational{1, 1}};
    RationalTime fadeOutDuration{0, Rational{1, 1}};
    NoiseReductionSettings denoise;

    [[nodiscard]] friend bool operator==(const AudioClipSettings&,
                                         const AudioClipSettings&) noexcept = default;
};

struct AudioChannelStrip {
    AnimatableProperty<float> gainDb{0.0f};
    AnimatableProperty<float> pan{0.0f};
    std::vector<ParametricEqBand> eqBands;
    CompressorSettings compressor;
    LimiterSettings limiter;
    NoiseReductionSettings denoise;

    [[nodiscard]] friend bool operator==(const AudioChannelStrip&,
                                         const AudioChannelStrip&) noexcept = default;
};

} // namespace cutpro::core
