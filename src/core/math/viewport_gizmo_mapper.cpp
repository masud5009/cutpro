#include <cutpro/core/math/viewport_gizmo_mapper.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

[[nodiscard]] float distSquared(Vec2 a, Vec2 b) noexcept {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return dx * dx + dy * dy;
}

[[nodiscard]] float wrapDegrees180(float deg) noexcept {
    float r = std::fmod(deg + 180.0f, 360.0f);
    if (r < 0.0f) {
        r += 360.0f;
    }
    return r - 180.0f;
}

} // namespace

RectF ViewportGizmoMapper::computeLetterboxedCanvasRect(float viewportW,
                                                        float viewportH,
                                                        float sequenceAspect,
                                                        float marginPx) noexcept {
    const float safeAspect = std::max(0.05f, sequenceAspect);
    const float availW = std::max(2.0f, viewportW - 2.0f * std::max(0.0f, marginPx));
    const float availH = std::max(2.0f, viewportH - 2.0f * std::max(0.0f, marginPx));

    float fitW = availW;
    float fitH = availW / safeAspect;
    if (fitH > availH) {
        fitH = availH;
        fitW = availH * safeAspect;
    }

    const float x = 0.5f * (viewportW - fitW);
    const float y = 0.5f * (viewportH - fitH);
    return RectF{x, y, fitW, fitH};
}

Vec2 ViewportGizmoMapper::viewportToCanvasNormalized(Vec2 viewportPt,
                                                     const RectF& canvasRect) noexcept {
    const float w = std::max(1.0f, canvasRect.width);
    const float h = std::max(1.0f, canvasRect.height);
    return Vec2{
        (viewportPt.x - canvasRect.x) / w,
        (viewportPt.y - canvasRect.y) / h,
    };
}

Vec2 ViewportGizmoMapper::canvasNormalizedToViewport(Vec2 canvasNorm,
                                                     const RectF& canvasRect) noexcept {
    return Vec2{
        canvasRect.x + canvasNorm.x * canvasRect.width,
        canvasRect.y + canvasNorm.y * canvasRect.height,
    };
}

GizmoBoxGeometry ViewportGizmoMapper::computeGizmoGeometry(
    const GizmoTransformInput& transform,
    Vec2 baseNormSize,
    const RectF& canvasRect,
    float rotateHandleStemPx) noexcept {
    GizmoBoxGeometry out{};
    out.canvasRect = canvasRect;
    out.rotationDegrees = transform.rotationDegrees;

    const float targetW = std::max(1.0f, canvasRect.width);
    const float targetH = std::max(1.0f, canvasRect.height);

    const float baseW = std::max(4.0f, std::clamp(baseNormSize.x, 0.01f, 4.0f) * targetW);
    const float baseH = std::max(4.0f, std::clamp(baseNormSize.y, 0.01f, 4.0f) * targetH);
    out.unrotatedScaledSizePx = Vec2{
        std::abs(baseW * transform.scale.x),
        std::abs(baseH * transform.scale.y),
    };

    const float rad = transform.rotationDegrees * (std::numbers::pi_v<float> / 180.0f);
    const float cosT = std::cos(rad);
    const float sinT = std::sin(rad);

    // Exact match to `compositor.vert`:
    // anchorCanvasPx = 0.5 * (targetSize - baseSize) + anchor * baseSize + position * targetSize
    const float anchorCanvasX =
        0.5f * (targetW - baseW) + transform.anchor.x * baseW + transform.position.x * targetW;
    const float anchorCanvasY =
        0.5f * (targetH - baseH) + transform.anchor.y * baseH + transform.position.y * targetH;

    out.anchorViewportPx = Vec2{
        canvasRect.x + anchorCanvasX,
        canvasRect.y + anchorCanvasY,
    };

    auto projectUnitCorner = [&](float u, float v) noexcept -> Vec2 {
        const float localX = (u - transform.anchor.x) * baseW * transform.scale.x;
        const float localY = (v - transform.anchor.y) * baseH * transform.scale.y;
        const float rotX = localX * cosT - localY * sinT;
        const float rotY = localX * sinT + localY * cosT;
        return Vec2{
            out.anchorViewportPx.x + rotX,
            out.anchorViewportPx.y + rotY,
        };
    };

    out.cornersViewportPx[0] = projectUnitCorner(0.0f, 0.0f); // TL
    out.cornersViewportPx[1] = projectUnitCorner(1.0f, 0.0f); // TR
    out.cornersViewportPx[2] = projectUnitCorner(1.0f, 1.0f); // BR
    out.cornersViewportPx[3] = projectUnitCorner(0.0f, 1.0f); // BL

    out.topMidpointViewportPx = Vec2{
        0.5f * (out.cornersViewportPx[0].x + out.cornersViewportPx[1].x),
        0.5f * (out.cornersViewportPx[0].y + out.cornersViewportPx[1].y),
    };

    // Upward unit normal in screen coordinates (Y-down): local (0, -1) rotated by theta = (+sinT, -cosT)
    out.rotateHandleViewportPx = Vec2{
        out.topMidpointViewportPx.x + sinT * rotateHandleStemPx,
        out.topMidpointViewportPx.y - cosT * rotateHandleStemPx,
    };

    return out;
}

GizmoHandle ViewportGizmoMapper::hitTest(Vec2 viewportPt,
                                         const GizmoBoxGeometry& gizmo,
                                         float handleRadiusPx) noexcept {
    const float rSq = std::max(1.0f, handleRadiusPx) * std::max(1.0f, handleRadiusPx);

    if (distSquared(viewportPt, gizmo.rotateHandleViewportPx) <= rSq) {
        return GizmoHandle::Rotate;
    }

    constexpr std::array<GizmoHandle, 4> kCornerHandles = {
        GizmoHandle::TopLeft,
        GizmoHandle::TopRight,
        GizmoHandle::BottomRight,
        GizmoHandle::BottomLeft,
    };
    for (std::size_t i = 0; i < 4; ++i) {
        if (distSquared(viewportPt, gizmo.cornersViewportPx[i]) <= rSq) {
            return kCornerHandles[i];
        }
    }

    // Point-in-oriented-rectangle test using local unrotated axes
    const Vec2 tl = gizmo.cornersViewportPx[0];
    const Vec2 tr = gizmo.cornersViewportPx[1];
    const Vec2 bl = gizmo.cornersViewportPx[3];

    const Vec2 edgeU{tr.x - tl.x, tr.y - tl.y};
    const Vec2 edgeV{bl.x - tl.x, bl.y - tl.y};
    const float lenUSq = edgeU.x * edgeU.x + edgeU.y * edgeU.y;
    const float lenVSq = edgeV.x * edgeV.x + edgeV.y * edgeV.y;
    if (lenUSq < 1e-4f || lenVSq < 1e-4f) {
        return GizmoHandle::None;
    }

    const Vec2 rel{viewportPt.x - tl.x, viewportPt.y - tl.y};
    const float projU = (rel.x * edgeU.x + rel.y * edgeU.y) / lenUSq;
    const float projV = (rel.x * edgeV.x + rel.y * edgeV.y) / lenVSq;
    if (projU >= 0.0f && projU <= 1.0f && projV >= 0.0f && projV <= 1.0f) {
        return GizmoHandle::Body;
    }

    return GizmoHandle::None;
}

Vec2 ViewportGizmoMapper::solveTranslatedPosition(Vec2 initialPosition,
                                                  Vec2 dragStartViewportPt,
                                                  Vec2 dragCurrentViewportPt,
                                                  const RectF& canvasRect) noexcept {
    const float w = std::max(1.0f, canvasRect.width);
    const float h = std::max(1.0f, canvasRect.height);
    return Vec2{
        initialPosition.x + (dragCurrentViewportPt.x - dragStartViewportPt.x) / w,
        initialPosition.y + (dragCurrentViewportPt.y - dragStartViewportPt.y) / h,
    };
}

float ViewportGizmoMapper::solveUniformScaleFromDrag(float initialUniformScale,
                                                     Vec2 anchorViewportPx,
                                                     Vec2 dragStartViewportPt,
                                                     Vec2 dragCurrentViewportPt,
                                                     float minScale,
                                                     float maxScale) noexcept {
    const float startDist = std::sqrt(distSquared(dragStartViewportPt, anchorViewportPx));
    if (startDist < 2.0f) {
        return std::clamp(initialUniformScale, minScale, maxScale);
    }
    const float curDist = std::sqrt(distSquared(dragCurrentViewportPt, anchorViewportPx));
    const float ratio = curDist / startDist;
    return std::clamp(initialUniformScale * ratio, minScale, maxScale);
}

float ViewportGizmoMapper::solveRotationDegreesFromDrag(float initialRotationDegrees,
                                                        Vec2 anchorViewportPx,
                                                        Vec2 dragStartViewportPt,
                                                        Vec2 dragCurrentViewportPt) noexcept {
    const Vec2 v0{
        dragStartViewportPt.x - anchorViewportPx.x,
        dragStartViewportPt.y - anchorViewportPx.y,
    };
    const Vec2 v1{
        dragCurrentViewportPt.x - anchorViewportPx.x,
        dragCurrentViewportPt.y - anchorViewportPx.y,
    };
    if ((v0.x * v0.x + v0.y * v0.y) < 4.0f || (v1.x * v1.x + v1.y * v1.y) < 4.0f) {
        return wrapDegrees180(initialRotationDegrees);
    }

    const float cross = v0.x * v1.y - v0.y * v1.x;
    const float dot = v0.x * v1.x + v0.y * v1.y;
    const float deltaDeg = std::atan2(cross, dot) * (180.0f / std::numbers::pi_v<float>);
    return wrapDegrees180(initialRotationDegrees + deltaDeg);
}

Vec2 ViewportGizmoMapper::positionOffsetToAnchorViewport(Vec2 positionNorm,
                                                         Vec2 anchorNorm,
                                                         Vec2 baseNormSize,
                                                         const RectF& canvasRect) noexcept {
    const float targetW = std::max(1.0f, canvasRect.width);
    const float targetH = std::max(1.0f, canvasRect.height);
    const float baseW = std::max(4.0f, std::clamp(baseNormSize.x, 0.01f, 4.0f) * targetW);
    const float baseH = std::max(4.0f, std::clamp(baseNormSize.y, 0.01f, 4.0f) * targetH);
    return Vec2{
        canvasRect.x + 0.5f * (targetW - baseW) + anchorNorm.x * baseW + positionNorm.x * targetW,
        canvasRect.y + 0.5f * (targetH - baseH) + anchorNorm.y * baseH + positionNorm.y * targetH,
    };
}

Vec2 ViewportGizmoMapper::anchorViewportToPositionOffset(Vec2 viewportPt,
                                                         Vec2 anchorNorm,
                                                         Vec2 baseNormSize,
                                                         const RectF& canvasRect) noexcept {
    const float targetW = std::max(1.0f, canvasRect.width);
    const float targetH = std::max(1.0f, canvasRect.height);
    const float baseW = std::max(4.0f, std::clamp(baseNormSize.x, 0.01f, 4.0f) * targetW);
    const float baseH = std::max(4.0f, std::clamp(baseNormSize.y, 0.01f, 4.0f) * targetH);
    return Vec2{
        (viewportPt.x - canvasRect.x - 0.5f * (targetW - baseW) - anchorNorm.x * baseW) / targetW,
        (viewportPt.y - canvasRect.y - 0.5f * (targetH - baseH) - anchorNorm.y * baseH) / targetH,
    };
}

} // namespace cutpro::core
