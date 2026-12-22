#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/audio_model.h>
#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/model/effects.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/mask.h>
#include <cutpro/core/model/time_remap.h>
#include <cutpro/core/model/transform.h>
#include <cutpro/core/time/time_range.h>

#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace cutpro::core {

struct MediaClipSource {
    AssetId assetId;

    [[nodiscard]] friend bool operator==(const MediaClipSource&,
                                         const MediaClipSource&) noexcept = default;
};

struct SequenceClipSource {
    SequenceId sequenceId;

    [[nodiscard]] friend bool operator==(const SequenceClipSource&,
                                         const SequenceClipSource&) noexcept = default;
};

struct AdjustmentLayerSource {
    [[nodiscard]] friend bool operator==(const AdjustmentLayerSource&,
                                         const AdjustmentLayerSource&) noexcept = default;
};

struct TextClipSource {
    std::string text;
    CaptionStyle style;
    std::optional<CaptionSegment> captionData;

    [[nodiscard]] friend bool operator==(const TextClipSource&,
                                         const TextClipSource&) noexcept = default;
};

struct StickerClipSource {
    AssetId stickerAssetId;
    bool loopAnimation = true;

    [[nodiscard]] friend bool operator==(const StickerClipSource&,
                                         const StickerClipSource&) noexcept = default;
};

struct SolidColorSource {
    ColorRGBA color{0.0f, 0.0f, 0.0f, 1.0f};

    [[nodiscard]] friend bool operator==(const SolidColorSource&,
                                         const SolidColorSource&) noexcept = default;
};

using ClipSource = std::variant<MediaClipSource,
                                SequenceClipSource,
                                AdjustmentLayerSource,
                                TextClipSource,
                                StickerClipSource,
                                SolidColorSource>;

struct Clip {
    ClipId id;
    std::string name;
    bool enabled = true;
    ClipSource source = SolidColorSource{};
    RationalTime timelineStart{0, Rational{30, 1}};
    RationalTime duration{0, Rational{30, 1}};
    RationalTime sourceIn{0, Rational{30, 1}};
    std::optional<LinkGroupId> linkGroupId;
    TimeRemap timeRemap;
    Transform2D transform;
    AnimatableProperty<float> opacity{1.0f};
    BlendMode blendMode = BlendMode::Normal;
    ColorGrade colorGrade;
    std::vector<Mask> masks;
    std::vector<EffectInstance> effects;
    AudioClipSettings audioSettings;

    [[nodiscard]] TimeRange timelineRange() const noexcept {
        return TimeRange{timelineStart, duration};
    }

    [[nodiscard]] RationalTime mapToSourceTime(const RationalTime& clipLocalTime) const {
        return timeRemap.mapToSourceTime(clipLocalTime, sourceIn, duration);
    }

    [[nodiscard]] friend bool operator==(const Clip&, const Clip&) noexcept = default;
};

} // namespace cutpro::core
