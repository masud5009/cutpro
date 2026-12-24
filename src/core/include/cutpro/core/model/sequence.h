#pragma once

#include <cutpro/core/math/color_space.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/audio_model.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/timeline_marker.h>
#include <cutpro/core/model/track.h>
#include <cutpro/core/time/rational.h>
#include <cutpro/core/time/rational_time.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace cutpro::core {

enum class CanvasFitMode : std::uint8_t {
    Fit = 0,  // Letterbox / pillarbox media inside sequence canvas
    Fill = 1, // Scale & center-crop media to fill sequence canvas
};

enum class CanvasBackgroundMode : std::uint8_t {
    SolidColor = 0,   // Solid RGBA canvas background fill (default opaque black)
    BlurBackdrop = 1, // Blurred, scaled-up copy of primary video layer behind letterboxed media
};

struct CanvasBackgroundSettings {
    CanvasBackgroundMode mode = CanvasBackgroundMode::SolidColor;
    ColorRGBA solidColor{0.0f, 0.0f, 0.0f, 1.0f};
    float blurStrength = 0.65f;   // Normalized [0.0 .. 1.0]
    float backdropDarken = 0.12f; // Normalized [0.0 .. 0.85] subtle contrast dim on blurred fill

    [[nodiscard]] friend bool operator==(const CanvasBackgroundSettings&,
                                         const CanvasBackgroundSettings&) noexcept = default;
};

// Set on sequences that were built from a design template, so the layout can still be changed.
struct DesignSettings {
    static constexpr float kMaxGap = 0.12f;
    static constexpr float kMaxCorner = 0.5f;

    std::string templateId;
    std::string paletteId; // Empty: the palette of the template
    float gap = 0.02f;     // Between the photos of a collage, as a fraction of the canvas' shorter side
    float corner = 0.0f;   // Rounding of a collage's photos, same unit
    std::optional<ColorRGBA> background; // Instead of the palette's background

    [[nodiscard]] friend bool operator==(const DesignSettings&, const DesignSettings&) noexcept = default;
};

struct Sequence {
    SequenceId id;
    std::string name;
    Rational frameRate = kRate30;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    std::string aspectLabel = "16:9";
    CanvasFitMode defaultScalingMode = CanvasFitMode::Fit;
    CanvasBackgroundSettings background{};
    std::optional<RationalTime> coverFrameTimestamp{};
    std::uint32_t sampleRate = 48000;
    ColorSpace colorSpace = ColorSpace::bt709Limited();
    std::vector<Track> tracks;
    AudioChannelStrip masterBus;
    std::optional<DesignSettings> design;
    std::vector<TimelineMarker> markers; // Sorted by time, at most one per frame

    [[nodiscard]] friend bool operator==(const Sequence&, const Sequence&) noexcept = default;
};

} // namespace cutpro::core
