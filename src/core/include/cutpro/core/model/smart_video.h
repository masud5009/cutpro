#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/image_edit.h>
#include <cutpro/core/time/rational_time.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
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

// ---- Object removal from video -----------------------------------------------------------------

// What the user marked on one frame of the media (a box, brush strokes, or both), in stored
// picture [0 .. 1] coordinates so trimming and speed changes keep the marks aligned.
struct ObjectMarkKeyframe {
    static constexpr std::size_t kMaxStrokes = 128;

    RationalTime sourcePts{0, Rational{30, 1}};
    std::optional<RectF> box;
    std::vector<ImageStroke> strokes;

    [[nodiscard]] bool empty() const noexcept {
        return (!box.has_value() || box->width <= 0.0f || box->height <= 0.0f) && strokes.empty();
    }

    [[nodiscard]] friend bool operator==(const ObjectMarkKeyframe&,
                                         const ObjectMarkKeyframe&) noexcept = default;
};

// Followed pose of the marked object at one frame of the media.
struct ObjectTrackSample {
    RationalTime sourcePts{0, Rational{30, 1}};
    Vec2 center{0.5f, 0.5f}; // In stored picture [0 .. 1]
    float scale = 1.0f;
    float rotationDegrees = 0.0f;
    float confidence = 1.0f;
    bool cut = false; // First frame of a new scene

    [[nodiscard]] friend bool operator==(const ObjectTrackSample&,
                                         const ObjectTrackSample&) noexcept = default;
};

struct ObjectRemovalSettings {
    static constexpr std::size_t kMaxKeyframes = 256;

    bool enabled = false;
    bool useLamaModel = false; // Uses installed `<appData>/models/images/*lama*.onnx` for unseen areas
    float edgeBlend = 0.35f;   // [0 .. 1] boundary margin & feather softness
    std::uint64_t sourceFileSizeSnapshot = 0;
    std::int64_t sourceLastWriteTicksSnapshot = 0;
    std::vector<ObjectMarkKeyframe> marks; // Sorted by `sourcePts`
    std::vector<ObjectTrackSample> track;  // Sorted by `sourcePts`

    [[nodiscard]] bool hasMarks() const noexcept {
        for (const ObjectMarkKeyframe& m : marks) {
            if (!m.empty()) return true;
        }
        return false;
    }
    [[nodiscard]] bool active() const noexcept { return enabled && hasMarks(); }

    [[nodiscard]] ObjectRemovalSettings choicesOnly() const {
        ObjectRemovalSettings out;
        out.useLamaModel = useLamaModel;
        out.edgeBlend = edgeBlend;
        return out;
    }

    [[nodiscard]] friend bool operator==(const ObjectRemovalSettings&,
                                         const ObjectRemovalSettings&) noexcept = default;
};

struct EvaluatedObjectMark {
    bool valid = false;
    std::optional<RectF> box;
    std::vector<ImageStroke> strokes;
    RectF bounds{0.0f, 0.0f, 0.0f, 0.0f}; // Tight [0 .. 1] bounding box of box + strokes
    Vec2 center{0.5f, 0.5f};
    bool atKeyframe = false;
    std::size_t keyframeIndex = 0;
};

[[nodiscard]] std::optional<RectF> computeObjectMarkBounds(const ObjectMarkKeyframe& mark) noexcept;
void sanitizeObjectRemovalSettings(ObjectRemovalSettings& settings);
[[nodiscard]] EvaluatedObjectMark evaluateObjectMark(const ObjectRemovalSettings& settings,
                                                     const RationalTime& sourcePts);

// ---- Video Face Retouch, Body Retouch & Makeup -------------------------------------------------

struct VideoMakeupSettings {
    std::string presetId{};
    ColorRGBA lipstickColor{0.72f, 0.27f, 0.34f, 1.0f};
    float lipstickStrength = 0.0f; // [0 .. 1]
    ColorRGBA blushColor{0.84f, 0.46f, 0.44f, 1.0f};
    float blushStrength = 0.0f;    // [0 .. 1]
    ColorRGBA eyeShadowColor{0.48f, 0.33f, 0.29f, 1.0f};
    float eyeShadowStrength = 0.0f; // [0 .. 1]
    ColorRGBA eyebrowColor{0.23f, 0.17f, 0.14f, 1.0f};
    float eyebrowStrength = 0.0f;   // [0 .. 1]

    [[nodiscard]] bool isIdentity() const noexcept {
        return lipstickStrength <= 1e-4f && blushStrength <= 1e-4f &&
               eyeShadowStrength <= 1e-4f && eyebrowStrength <= 1e-4f;
    }

    [[nodiscard]] friend bool operator==(const VideoMakeupSettings&,
                                         const VideoMakeupSettings&) noexcept = default;
};

struct MakeupPresetSpec {
    const char* id = "";
    const char* name = "";
    VideoMakeupSettings settings{};
};

[[nodiscard]] const std::vector<MakeupPresetSpec>& builtInMakeupPresets();
[[nodiscard]] const MakeupPresetSpec* findMakeupPreset(std::string_view presetId) noexcept;

// One tracked face observation in upright normalized picture coordinates `[0 .. 1]^2`.
struct TrackedFaceSample {
    RationalTime sourcePts{0, Rational{30, 1}};
    RectF box{0.35f, 0.25f, 0.30f, 0.35f};
    Vec2 leftEye{0.44f, 0.38f};
    Vec2 rightEye{0.56f, 0.38f};
    Vec2 mouth{0.50f, 0.52f};
    float confidence = 1.0f; // [0 .. 1]; ramps smoothly to 0 when turned away / covered / exiting
    bool cut = false;        // True on the first sample of a new camera shot

    [[nodiscard]] friend bool operator==(const TrackedFaceSample&,
                                         const TrackedFaceSample&) noexcept = default;
};

struct TrackedFaceTrack {
    int id = 0;
    std::string label;
    std::vector<TrackedFaceSample> samples; // Sorted by `sourcePts`

    [[nodiscard]] friend bool operator==(const TrackedFaceTrack&,
                                         const TrackedFaceTrack&) noexcept = default;
};

struct EvaluatedVideoFace {
    int id = 0;
    RectF box{0.0f, 0.0f, 0.0f, 0.0f};
    Vec2 leftEye{0.0f, 0.0f};
    Vec2 rightEye{0.0f, 0.0f};
    Vec2 mouth{0.0f, 0.0f};
    float confidence = 0.0f;
    float headTiltRad = 0.0f;
};

// Reuses `core::FaceRetouch` and `core::BodyRetouch` from the still-image editor directly, adding
// video-specific makeup, dark-circle reduction, nose sizing, and smoothed multi-face tracking.
struct VideoBeautySettings {
    static constexpr std::size_t kMaxFaces = 8;
    static constexpr std::size_t kMaxGpuFaces = 4;

    bool enabled = true;        // Before / after switch
    FaceRetouch face{};         // smooth, evenTone, brighten, whitenTeeth, brightenEyes, enlargeEyes, slimFace
    float darkCircles = 0.0f;   // [0 .. 1]
    float noseSize = 0.0f;      // [-1 .. 1] (negative = slimmer/smaller)
    VideoMakeupSettings makeup{};
    BodyRetouch body{};         // slim, waist, legs, shoulders

    // -1 = apply to all tracked faces, >= 0 = apply only to face track with that id
    int targetFaceId = -1;
    bool bodyAvailable = true;
    std::string bodyUnavailableReason{};

    std::uint64_t sourceFileSizeSnapshot = 0;
    std::int64_t sourceLastWriteTicksSnapshot = 0;
    std::vector<TrackedFaceTrack> tracks;

    [[nodiscard]] bool hasFaceOrMakeupChanges() const noexcept {
        return face != FaceRetouch{} || darkCircles > 1e-4f || std::abs(noseSize) > 1e-4f ||
               !makeup.isIdentity();
    }
    [[nodiscard]] bool hasBodyChanges() const noexcept { return body != BodyRetouch{}; }
    [[nodiscard]] bool isIdentity() const noexcept {
        return !hasFaceOrMakeupChanges() && !hasBodyChanges();
    }
    [[nodiscard]] bool active() const noexcept { return enabled && !isIdentity(); }
    [[nodiscard]] bool hasTracks() const noexcept {
        for (const TrackedFaceTrack& t : tracks) {
            if (!t.samples.empty()) return true;
        }
        return false;
    }

    // Preserves only user choices; strips per-file face tracks, availability probe, and signatures.
    [[nodiscard]] VideoBeautySettings choicesOnly() const {
        VideoBeautySettings out;
        out.enabled = enabled;
        out.face = face;
        out.darkCircles = darkCircles;
        out.noseSize = noseSize;
        out.makeup = makeup;
        out.body = body;
        out.targetFaceId = targetFaceId;
        return out;
    }

    [[nodiscard]] friend bool operator==(const VideoBeautySettings&,
                                         const VideoBeautySettings&) noexcept = default;
};

void sanitizeVideoBeautySettings(VideoBeautySettings& settings);
[[nodiscard]] std::vector<EvaluatedVideoFace> evaluateVideoFaces(
    const VideoBeautySettings& settings,
    const RationalTime& sourcePts);

// ---- GPU Relighting (movable key light with optional face dome normals & cutout matte) ---------

struct VideoRelightSettings {
    bool enabled = false;                                   // Off by default; before / after switch
    AnimatableProperty<Vec2> position{Vec2{0.50f, 0.30f}};  // Upright normalized [0..1]^2 (allows [-0.5..1.5])
    AnimatableProperty<float> strength{0.0f};               // [0 .. 1]; 0 = exact identity
    ColorRGBA color{1.0f, 0.94f, 0.85f, 1.0f};              // Light tint (warm key default)
    float size = 0.45f;                                     // [0.05 .. 2.0] falloff radius
    float softness = 0.65f;                                 // [0 .. 1] edge softness
    float ambient = 0.65f;                                  // [0 .. 1.5] unlit/background level
    float subjectBoost = 0.70f;                             // [0 .. 1] person vs background weight with matte

    [[nodiscard]] bool hasActiveStrength() const noexcept {
        if (strength.staticValue() > 1e-4f) return true;
        for (const auto& kf : strength.keyframes()) {
            if (kf.value > 1e-4f) return true;
        }
        return false;
    }
    [[nodiscard]] bool isIdentity() const noexcept { return !hasActiveStrength(); }
    [[nodiscard]] bool active() const noexcept { return enabled && hasActiveStrength(); }

    [[nodiscard]] friend bool operator==(const VideoRelightSettings&,
                                         const VideoRelightSettings&) noexcept = default;
};

void sanitizeVideoRelightSettings(VideoRelightSettings& settings);

} // namespace cutpro::core
