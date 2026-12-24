#pragma once

#include <cutpro/core/math/vec.h>

#include <array>
#include <cstdint>

namespace cutpro::core {

enum class GizmoHandle : std::uint8_t {
    None = 0,
    Body = 1,
    TopLeft = 2,
    TopRight = 3,
    BottomRight = 4,
    BottomLeft = 5,
    Rotate = 6,
};

struct GizmoTransformInput {
    Vec2 position{0.0f, 0.0f}; // Normalized canvas offset
    Vec2 scale{1.0f, 1.0f};
    float rotationDegrees = 0.0f;
    Vec2 anchor{0.5f, 0.5f};
};

struct GizmoBoxGeometry {
    RectF canvasRect{};                 // Letterboxed/pillarboxed sequence stage in viewport px
    Vec2 anchorViewportPx{0.0f, 0.0f};  // Pivot in viewport px
    std::array<Vec2, 4> cornersViewportPx{}; // [0]=TL, [1]=TR, [2]=BR, [3]=BL in viewport px
    Vec2 topMidpointViewportPx{0.0f, 0.0f};
    Vec2 rotateHandleViewportPx{0.0f, 0.0f};
    Vec2 unrotatedScaledSizePx{0.0f, 0.0f};
    float rotationDegrees = 0.0f;
};

// Pure-C++20 coordinate mapper between UI viewport pixels, letterboxed/pillarboxed sequence
// canvas coordinates, and `compositor.vert`'s exact square-pixel `Transform2D` math.
class ViewportGizmoMapper {
public:
    // Computes the aspect-preserving sequence stage rectangle centered inside `viewportW x viewportH`.
    [[nodiscard]] static RectF computeLetterboxedCanvasRect(float viewportW,
                                                            float viewportH,
                                                            float sequenceAspect,
                                                            float marginPx = 0.0f) noexcept;

    [[nodiscard]] static Vec2 viewportToCanvasNormalized(Vec2 viewportPt,
                                                         const RectF& canvasRect) noexcept;

    [[nodiscard]] static Vec2 canvasNormalizedToViewport(Vec2 canvasNorm,
                                                         const RectF& canvasRect) noexcept;

    // Computes exact rotated corners, anchor, and rotation handle in viewport pixels for a clip
    // whose unscaled normalized size relative to the sequence canvas is `baseNormSize` (in (0..1]^2).
    [[nodiscard]] static GizmoBoxGeometry computeGizmoGeometry(
        const GizmoTransformInput& transform,
        Vec2 baseNormSize,
        const RectF& canvasRect,
        float rotateHandleStemPx = 26.0f) noexcept;

    // Hit-tests `viewportPt` against the rotation handle, 4 resize corners, and rotated body quad.
    [[nodiscard]] static GizmoHandle hitTest(Vec2 viewportPt,
                                             const GizmoBoxGeometry& gizmo,
                                             float handleRadiusPx = 9.0f) noexcept;

    // Solves updated normalized `Transform2D::position` from a viewport drag delta.
    [[nodiscard]] static Vec2 solveTranslatedPosition(Vec2 initialPosition,
                                                      Vec2 dragStartViewportPt,
                                                      Vec2 dragCurrentViewportPt,
                                                      const RectF& canvasRect) noexcept;

    // Solves updated uniform scale from dragging a corner handle relative to `anchorViewportPx`.
    [[nodiscard]] static float solveUniformScaleFromDrag(float initialUniformScale,
                                                         Vec2 anchorViewportPx,
                                                         Vec2 dragStartViewportPt,
                                                         Vec2 dragCurrentViewportPt,
                                                         float minScale = 0.05f,
                                                         float maxScale = 8.0f) noexcept;

    // Solves updated rotation in degrees `[-180, +180]` from dragging the rotation handle around `anchorViewportPx`.
    [[nodiscard]] static float solveRotationDegreesFromDrag(float initialRotationDegrees,
                                                            Vec2 anchorViewportPx,
                                                            Vec2 dragStartViewportPt,
                                                            Vec2 dragCurrentViewportPt) noexcept;

    // Maps normalized `Transform2D::position` `(posX, posY)` <-> viewport anchor pixel `(vx, vy)`
    // (exact sub-pixel match to `compositor.vert` and `computeGizmoGeometry` for Motion Paths).
    [[nodiscard]] static Vec2 positionOffsetToAnchorViewport(Vec2 positionNorm,
                                                             Vec2 anchorNorm,
                                                             Vec2 baseNormSize,
                                                             const RectF& canvasRect) noexcept;

    [[nodiscard]] static Vec2 anchorViewportToPositionOffset(Vec2 viewportPt,
                                                             Vec2 anchorNorm,
                                                             Vec2 baseNormSize,
                                                             const RectF& canvasRect) noexcept;
};

} // namespace cutpro::core
