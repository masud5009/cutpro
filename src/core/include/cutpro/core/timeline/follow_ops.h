#pragma once

#include <cutpro/core/model/clip_placement.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/result.h>

#include <cstddef>
#include <span>
#include <vector>

namespace cutpro::core {

// Where a tracked object is on the canvas.
struct TrackedPoint {
    RationalTime timelineTime{0, kRate30};
    Vec2 canvas{0.5f, 0.5f};
    float scale = 1.0f; // Size on the canvas, relative to any fixed value
    float rotationDegrees = 0.0f;
};

// Carries the result of a motion track over to the canvas, through the crop, zoom, turn,
// stabilization and reframing of the clip that shows the object. Moments when the object was out of
// sight are left out. `pivotStored` is where the object was at the start, in the stored picture.
[[nodiscard]] std::vector<TrackedPoint> trackedPointsOnCanvas(const Clip& videoClip,
                                                              std::span<const SimilarityDelta2D> samples,
                                                              Vec2 pivotStored,
                                                              const VideoStreamInfo& video,
                                                              Vec2 canvasSize,
                                                              CanvasFitMode mode);

struct FollowOptions {
    bool size = true;
    bool rotation = false;
    bool centerOnObject = false; // Otherwise the clip keeps its distance to the object
    float smoothness = 0.25f;    // [0 .. 1]
};

// Moves a text, sticker or other overlay clip along with the object, by replacing its position (and
// size and rotation) keyframes. At `referenceTime` the clip stays exactly where it is, unless it is
// put on the object. Returns the number of position keyframes.
[[nodiscard]] Result<std::size_t> followObject(Clip& clip,
                                               const ClipId& videoClipId,
                                               std::vector<TrackedPoint> points,
                                               const RationalTime& referenceTime,
                                               Vec2 canvasSize,
                                               const FollowOptions& options);

// The clip stays where it is at `clipLocalTime` and stops moving.
void stopFollowing(Clip& clip, const RationalTime& clipLocalTime);

} // namespace cutpro::core
