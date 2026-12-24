#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/time/rational_time.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace cutpro::core {

// ---- Auto reframe and face camera --------------------------------------------------------------

// What the virtual camera keeps in the picture.
enum class ReframeTarget : std::uint8_t {
    Subject = 0, // Faces when there are any, otherwise what moves and stands out
    Face = 1,
    Object = 2, // Something the user marked with a box
};

// Where the subject is at one moment of the media. Times are media times, so a trimmed, split or
// sped up clip keeps its camera.
struct ReframeSample {
    RationalTime sourcePts{0, Rational{30, 1}};
    Vec2 center{0.5f, 0.5f}; // In the upright picture, [0 .. 1]
    float size = 0.0f;       // Height of the subject as a fraction of the picture, 0 = unknown
    float confidence = 1.0f;
    bool cut = false; // A new scene starts here: the camera jumps instead of panning

    [[nodiscard]] friend bool operator==(const ReframeSample&, const ReframeSample&) noexcept = default;
};

struct ReframeSettings {
    static constexpr float kMaxZoom = 4.0f;

    bool enabled = false;
    ReframeTarget target = ReframeTarget::Subject;
    float smoothness = 0.5f; // 0 = stays on the subject, 1 = one still shot for each scene
    float zoom = 1.0f;       // 1 = as much of the picture as fits the canvas
    bool keepSize = false;   // Zooms in and out so the subject keeps its size
    float referenceSize = 0.0f; // The usual size of the subject, measured with the samples
    std::uint64_t sourceFileSizeSnapshot = 0;
    std::int64_t sourceLastWriteTicksSnapshot = 0;
    std::vector<ReframeSample> samples; // Sorted by time

    [[nodiscard]] bool active() const noexcept { return enabled && !samples.empty(); }
    // Off, with the user's choices but without what was measured on the media
    [[nodiscard]] ReframeSettings choicesOnly() const {
        ReframeSettings out;
        out.target = target;
        out.smoothness = smoothness;
        out.zoom = zoom;
        out.keepSize = keepSize;
        return out;
    }

    [[nodiscard]] friend bool operator==(const ReframeSettings&, const ReframeSettings&) noexcept = default;
};

// The part of the picture the camera shows: its centre, and how much closer than "fills the canvas".
struct ReframeView {
    Vec2 center{0.5f, 0.5f};
    float zoom = 1.0f;
};

// `coverSize` is the size of the picture in canvas units when it just fills the canvas, so both
// sides are at least 1. The view never reaches outside the picture. `stabilizeOffset` and
// `stabilizeZoom` are the correction of a clip that is stabilized as well.
[[nodiscard]] ReframeView evaluateReframe(const ReframeSettings& settings,
                                          const RationalTime& sourcePts,
                                          Vec2 coverSize,
                                          Vec2 stabilizeOffset = {},
                                          float stabilizeZoom = 1.0f);

// ---- Flicker and noise -------------------------------------------------------------------------

// The brightness of the picture over time, in horizontal bands because mains light flickers in
// stripes. Only differences count: values are natural logarithms with an arbitrary zero.
struct FlickerCurve {
    static constexpr std::size_t kBands = 8;
    static constexpr float kUnit = 1.0f / 4096.0f;

    struct Sample {
        RationalTime sourcePts{0, Rational{30, 1}};
        std::array<std::int16_t, kBands> level{}; // In `kUnit`, top to bottom as stored in the file
        bool cut = false;                         // First frame of a scene

        [[nodiscard]] friend bool operator==(const Sample&, const Sample&) noexcept = default;
    };
    std::vector<Sample> samples; // One for each frame, sorted by time

    [[nodiscard]] friend bool operator==(const FlickerCurve&, const FlickerCurve&) noexcept = default;
};

struct VideoCleanupSettings {
    float noiseReduction = 0.0f; // [0 .. 1], 0 = off
    bool deflicker = false;
    float deflickerStrength = 1.0f; // [0 .. 1]
    std::uint64_t sourceFileSizeSnapshot = 0;
    std::int64_t sourceLastWriteTicksSnapshot = 0;
    std::shared_ptr<const FlickerCurve> flicker; // Shared by all copies of the clip, never changed

    [[nodiscard]] bool hasFlickerCurve() const noexcept { return flicker != nullptr && flicker->samples.size() >= 3U; }
    [[nodiscard]] bool removesFlicker() const noexcept { return deflicker && deflickerStrength > 0.001f && hasFlickerCurve(); }
    [[nodiscard]] bool active() const noexcept { return noiseReduction > 0.001f || removesFlicker(); }
    [[nodiscard]] VideoCleanupSettings choicesOnly() const {
        VideoCleanupSettings out;
        out.noiseReduction = noiseReduction;
        out.deflickerStrength = deflickerStrength;
        return out;
    }

    [[nodiscard]] friend bool operator==(const VideoCleanupSettings& a, const VideoCleanupSettings& b) noexcept {
        return a.noiseReduction == b.noiseReduction && a.deflicker == b.deflicker &&
               a.deflickerStrength == b.deflickerStrength &&
               a.sourceFileSizeSnapshot == b.sourceFileSizeSnapshot &&
               a.sourceLastWriteTicksSnapshot == b.sourceLastWriteTicksSnapshot &&
               (a.flicker == b.flicker || (a.flicker != nullptr && b.flicker != nullptr && *a.flicker == *b.flicker));
    }
};

using FlickerGains = std::array<float, FlickerCurve::kBands>;

// The factor that brings each band of the frame at `sourcePts` to the brightness of the frames
// around it. Slow changes such as fades and sunsets stay.
[[nodiscard]] FlickerGains evaluateFlickerGains(const VideoCleanupSettings& settings, const RationalTime& sourcePts);

// ---- Text and stickers that follow an object ---------------------------------------------------

// Remembers that the position keyframes of a clip came from following something.
struct ObjectFollow {
    ClipId videoClipId; // The clip that shows the object
    bool size = false;
    bool rotation = false;

    [[nodiscard]] friend bool operator==(const ObjectFollow&, const ObjectFollow&) noexcept = default;
};

} // namespace cutpro::core
