#pragma once

#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/audio_model.h>
#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/effects.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/transform.h>

#include <cstdint>
#include <string>
#include <vector>

namespace cutpro::core {

enum class TrackType : std::uint8_t {
    Video = 0,
    Caption = 1,
    Audio = 2,
};

struct Track {
    TrackId id;
    std::string name;
    TrackType type = TrackType::Video;
    bool muted = false;
    bool solo = false;
    bool locked = false;
    bool syncLock = true;
    bool magnetic = false;
    bool visible = true;
    BlendMode blendMode = BlendMode::Normal;
    AnimatableProperty<float> opacity{1.0f};
    AudioChannelStrip channelStrip;
    std::vector<Clip> clips;
    std::vector<Transition> transitions;
    std::vector<CaptionSegment> captionCues;

    [[nodiscard]] friend bool operator==(const Track&, const Track&) noexcept = default;
};

} // namespace cutpro::core
