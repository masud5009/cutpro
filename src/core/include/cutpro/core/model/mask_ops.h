#pragma once

#include <cutpro/core/model/clip.h>
#include <cutpro/core/model/mask.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace cutpro::core {

enum class MaskKeyframeChannel : std::uint8_t {
    Shape = 0,     // `rect` (for Rectangle/Ellipse) or `path` (for BezierPath)
    Feather = 1,   // `feather`
    Expansion = 2, // `expansion`
    Opacity = 3,   // `opacity`
};

// Tracked 2D similarity motion sample relative to a reference `clipLocalTime`.
struct SimilarityDelta2D {
    RationalTime clipLocalTime{0, Rational{30, 1}};
    Vec2 translationNorm{0.0f, 0.0f}; // Normalized `[0..1]^2` translation from reference center
    float scale = 1.0f;               // Cumulative scale factor relative to reference (`1.0 = unchanged`)
    float rotationDegrees = 0.0f;     // Cumulative CW rotation in degrees relative to reference
    float confidence = 1.0f;          // Normalized ZNCC confidence `[0..1]`
    bool occluded = false;
};

// ---- Default Shape Constructors & Conversions ----

[[nodiscard]] Mask makeDefaultRectMask(MaskId id,
                                       std::string name = "Mask 1",
                                       RectF rect = RectF{0.20f, 0.20f, 0.60f, 0.60f});

[[nodiscard]] Mask makeDefaultEllipseMask(MaskId id,
                                          std::string name = "Mask 1",
                                          RectF rect = RectF{0.20f, 0.20f, 0.60f, 0.60f});

[[nodiscard]] BezierPath convertRectMaskToBezierPath(const RectF& rect, bool asEllipse = false);

[[nodiscard]] Mask makeDefaultPolygonBezierMask(MaskId id,
                                                std::string name = "Bezier Mask",
                                                Vec2 center = Vec2{0.5f, 0.5f},
                                                float radius = 0.25f);

// ---- BezierPath Geometry & Vertex / Tangent Editing ----

// Evaluates tight bounding box across all cubic Bezier segments in `path`.
[[nodiscard]] RectF computeBezierPathBounds(const BezierPath& path) noexcept;

[[nodiscard]] Vec2 computeBezierPathCentroid(const BezierPath& path) noexcept;

void appendBezierVertex(BezierPath& path,
                        Vec2 position,
                        Vec2 outTangentOffset = Vec2{0.0f, 0.0f});

bool moveBezierVertex(BezierPath& path, std::size_t vertexIndex, Vec2 newPosition) noexcept;

bool setBezierVertexHandle(BezierPath& path,
                           std::size_t vertexIndex,
                           bool isOutHandle,
                           Vec2 handleOffset,
                           bool mirrorOppositeSmooth = true) noexcept;

// Double-click vertex behavior: collapses handles to `{0,0}` if currently curved, or synthesizes
// smooth Catmull-Rom cubic handles from neighboring vertices if currently a sharp corner.
bool toggleBezierVertexSmoothCorner(BezierPath& path, std::size_t vertexIndex) noexcept;

bool removeBezierVertex(BezierPath& path, std::size_t vertexIndex);

void setBezierPathClosed(BezierPath& path, bool closed) noexcept;

void translateBezierPath(BezierPath& path, Vec2 delta) noexcept;

// ---- Mask Evaluation, Keyframe Authoring & Active Predicates ----

[[nodiscard]] bool hasEnabledMasks(std::span<const Mask> masks) noexcept;
[[nodiscard]] bool hasAnyActiveMasksOnClip(const Clip& clip) noexcept;

void setMaskRectAtTime(Mask& mask, const RationalTime& localTime, const RectF& newRect);
void setMaskPathAtTime(Mask& mask, const RationalTime& localTime, const BezierPath& newPath);
void setMaskFeatherAtTime(Mask& mask, const RationalTime& localTime, float featherPx);
void setMaskExpansionAtTime(Mask& mask, const RationalTime& localTime, float expansionPx);
void setMaskOpacityAtTime(Mask& mask, const RationalTime& localTime, float opacity01);

void translateMaskAtTime(Mask& mask, const RationalTime& localTime, Vec2 deltaNorm);

[[nodiscard]] bool isMaskChannelAnimated(const Mask& mask, MaskKeyframeChannel channel) noexcept;
[[nodiscard]] bool isMaskChannelAtKeyframe(const Mask& mask,
                                           MaskKeyframeChannel channel,
                                           const RationalTime& localTime,
                                           const RationalTime& tolerance);
bool toggleMaskChannelKeyframeAtTime(Mask& mask,
                                     MaskKeyframeChannel channel,
                                     const RationalTime& localTime,
                                     const RationalTime& tolerance);
[[nodiscard]] std::optional<RationalTime> findPrevMaskKeyframeTime(
    const Mask& mask,
    MaskKeyframeChannel channel,
    const RationalTime& localTime);
[[nodiscard]] std::optional<RationalTime> findNextMaskKeyframeTime(
    const Mask& mask,
    MaskKeyframeChannel channel,
    const RationalTime& localTime);
[[nodiscard]] std::vector<RationalTime> collectMaskKeyframeTimes(const Mask& mask);

// ---- Similarity Motion-Tracking Application ----

// Applies a 2D similarity transform `(translation, scale, rotationDegrees)` around `pivotNorm`
// in square-pixel aspect coordinates (`aspectWOverH = seqWidth / seqHeight`) so rotations never shear.
[[nodiscard]] Vec2 transformPointSimilarity(Vec2 ptNorm,
                                            Vec2 pivotNorm,
                                            Vec2 translationNorm,
                                            float scale,
                                            float rotationDegrees,
                                            float aspectWOverH = 16.0f / 9.0f) noexcept;

[[nodiscard]] BezierPath transformBezierPathSimilarity(const BezierPath& basePath,
                                                       Vec2 pivotNorm,
                                                       Vec2 translationNorm,
                                                       float scale,
                                                       float rotationDegrees,
                                                       float aspectWOverH = 16.0f / 9.0f);

// Bakes tracked `samples` into `mask` (animating `path` or `rect` across `samples` and recording
// `TrackerBinding` metadata). Converts `Rectangle`/`Ellipse` to `BezierPath` automatically when
// `mode == PositionScaleRotation` has non-zero rotation so rotated shapes stay exact!
void bakeTrackedKeyframesIntoMask(Mask& mask,
                                  const RationalTime& referenceLocalTime,
                                  Vec2 referencePivotNorm,
                                  const RectF& roiRect,
                                  std::span<const SimilarityDelta2D> samples,
                                  TrackerBindingMode mode,
                                  float aspectWOverH = 16.0f / 9.0f);

// Bakes tracked `samples` from `trackedSourceClip` onto an attached `targetClip`'s `Transform2D`
// (`positionX`, `positionY`, and optionally `scaleX`/`scaleY` & `rotationDegrees`) over their
// overlapping timeline window, preserving `targetClip`'s relative offset at `referenceSourceLocalTime`.
void bakeTrackedKeyframesIntoClipTransform(Clip& targetClip,
                                           const Clip& trackedSourceClip,
                                           const RationalTime& referenceSourceLocalTime,
                                           std::span<const SimilarityDelta2D> samples,
                                           TrackerBindingMode mode);

} // namespace cutpro::core
