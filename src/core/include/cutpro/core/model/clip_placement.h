#pragma once

#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/sequence.h>

namespace cutpro::core {

// Where a picture is drawn on the canvas at one moment. Positions are in canvas units ([0 .. 1] on
// both sides), and the picture turns and grows around `anchor`, as in `Transform2D`.
struct ClipPlacement {
    Vec2 base{1.0f, 1.0f}; // Size of the picture before `scale`, in canvas units
    Vec2 position{0.0f, 0.0f};
    Vec2 scale{1.0f, 1.0f};
    float rotationDegrees = 0.0f;
    Vec2 anchor{0.5f, 0.5f};
    bool flipHorizontal = false;
    bool flipVertical = false;
    float cropLeft = 0.0f;
    float cropTop = 0.0f;
    float cropRight = 0.0f;
    float cropBottom = 0.0f;
};

// Size of a picture in canvas units when it is fitted into (or fills) the canvas.
[[nodiscard]] Vec2 pictureBaseSize(Vec2 pictureSize, Vec2 canvasSize, CanvasFitMode mode) noexcept;

// Points the clip's camera at the subject: `placement` holds the user's own transform, which then
// applies to the reframed picture as a whole. Sets `base` to the size that fills the canvas.
void applyReframe(ClipPlacement& placement,
                  const Clip& clip,
                  const RationalTime& sourcePts,
                  Vec2 pictureSize,
                  Vec2 canvasSize,
                  const EvaluatedStabilizationTransform& stabilization);

// The placement of a video or picture clip with its keyframes, stabilization and reframing.
// `pictureSize` is that of the upright picture. Clip animations are left out.
[[nodiscard]] ClipPlacement evaluatePlacement(const Clip& clip,
                                              const RationalTime& clipLocalTime,
                                              Vec2 pictureSize,
                                              Vec2 canvasSize,
                                              CanvasFitMode mode);

// Between a point of the upright picture and a point of the canvas, both [0 .. 1].
[[nodiscard]] Vec2 pictureToCanvas(const ClipPlacement& placement, Vec2 canvasSize, Vec2 picturePoint) noexcept;
[[nodiscard]] Vec2 canvasToPicture(const ClipPlacement& placement, Vec2 canvasSize, Vec2 canvasPoint) noexcept;

// Phones store upright video sideways with a note to turn it by `rotationDegrees`. These go between
// a point of the stored picture and of the upright one.
[[nodiscard]] Vec2 storedToUpright(Vec2 point, int rotationDegrees) noexcept;
[[nodiscard]] Vec2 uprightToStored(Vec2 point, int rotationDegrees) noexcept;
[[nodiscard]] Vec2 uprightSize(const VideoStreamInfo& video) noexcept;

} // namespace cutpro::core
