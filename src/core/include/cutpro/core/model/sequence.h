#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/model/audio_model.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/track.h>
#include <cutpro/core/time/rational.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cutpro::core {

struct Sequence {
    SequenceId id;
    std::string name;
    Rational frameRate = kRate30;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    std::uint32_t sampleRate = 48000;
    ColorSpace colorSpace = ColorSpace::bt709Limited();
    std::vector<Track> tracks;
    AudioChannelStrip masterBus;

    [[nodiscard]] friend bool operator==(const Sequence&, const Sequence&) noexcept = default;
};

} // namespace cutpro::core
