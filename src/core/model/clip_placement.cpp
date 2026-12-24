#include <cutpro/core/model/clip_placement.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

[[nodiscard]] int quarterTurns(int degrees) noexcept {
    const int norm = ((degrees % 360) + 360) % 360;
    return ((norm + 45) / 90) % 4;
}

// Turns a distance in canvas units clockwise on a canvas that is `aspect` times as wide as high
[[nodiscard]] Vec2 turned(Vec2 v, float degrees, float aspect) noexcept {
    const float rad = degrees * (std::numbers::pi_v<float> / 180.0f);
    const float c = std::cos(rad);
    const float s = std::sin(rad);
    return Vec2{v.x * c - v.y * s / aspect, v.x * aspect * s + v.y * c};
}

[[nodiscard]] float aspectOf(Vec2 size) noexcept {
    return size.x > 0.0f && size.y > 0.0f ? size.x / size.y : 16.0f / 9.0f;
}

} // namespace

Vec2 pictureBaseSize(Vec2 pictureSize, Vec2 canvasSize, CanvasFitMode mode) noexcept {
    if (pictureSize.x <= 0.0f || pictureSize.y <= 0.0f || canvasSize.x <= 0.0f || canvasSize.y <= 0.0f) {
        return Vec2{1.0f, 1.0f};
    }
    const float w = pictureSize.x / canvasSize.x;
    const float h = pictureSize.y / canvasSize.y;
    const float k = 1.0f / (mode == CanvasFitMode::Fill ? std::min(w, h) : std::max(w, h));
    return Vec2{w * k, h * k};
}

void applyReframe(ClipPlacement& placement,
                  const Clip& clip,
                  const RationalTime& sourcePts,
                  Vec2 pictureSize,
                  Vec2 canvasSize,
                  const EvaluatedStabilizationTransform& stabilization) {
    const Vec2 cover = pictureBaseSize(pictureSize, canvasSize, CanvasFitMode::Fill);
    const Vec2 stabOffset = stabilization.active ? stabilization.translationOffsetNorm : Vec2{};
    const float stabZoom = stabilization.active ? stabilization.scaleMultiplier : 1.0f;
    const ReframeView view = evaluateReframe(clip.reframe, sourcePts, cover, stabOffset, stabZoom);

    // Crop to the canvas-shaped part the camera sees, for when the user makes the clip smaller
    const bool moved = placement.scale != Vec2{1.0f, 1.0f} || placement.position != Vec2{} ||
                       placement.rotationDegrees != 0.0f;
    if (moved) {
        const float halfX = 0.5f / (cover.x * view.zoom);
        const float halfY = 0.5f / (cover.y * view.zoom);
        placement.cropLeft = std::max(placement.cropLeft, view.center.x - halfX);
        placement.cropRight = std::max(placement.cropRight, 1.0f - view.center.x - halfX);
        placement.cropTop = std::max(placement.cropTop, view.center.y - halfY);
        placement.cropBottom = std::max(placement.cropBottom, 1.0f - view.center.y - halfY);
    }

    const Vec2 center{placement.flipHorizontal ? 1.0f - view.center.x : view.center.x,
                      placement.flipVertical ? 1.0f - view.center.y : view.center.y};
    const Vec2 a = placement.anchor;
    const Vec2 middle{placement.scale.x * (0.5f - a.x + cover.x * view.zoom * (0.5f - center.x)),
                      placement.scale.y * (0.5f - a.y + cover.y * view.zoom * (0.5f - center.y))};
    const Vec2 offset = turned(middle, placement.rotationDegrees, aspectOf(canvasSize));
    placement.position = Vec2{placement.position.x + a.x - 0.5f + offset.x, placement.position.y + a.y - 0.5f + offset.y};
    placement.scale = Vec2{placement.scale.x * view.zoom, placement.scale.y * view.zoom};
    placement.anchor = Vec2{0.5f, 0.5f};
    placement.base = cover;
    if (stabilization.active) {
        placement.rotationDegrees += stabilization.rotationOffsetDegrees;
    }
}

ClipPlacement evaluatePlacement(const Clip& clip,
                                const RationalTime& clipLocalTime,
                                Vec2 pictureSize,
                                Vec2 canvasSize,
                                CanvasFitMode mode) {
    ClipPlacement p;
    p.base = pictureBaseSize(pictureSize, canvasSize, mode);
    p.position = clip.transform.evaluatePosition(clipLocalTime);
    p.scale = clip.transform.evaluateScale(clipLocalTime);
    p.rotationDegrees = clip.transform.rotationDegrees.evaluate(clipLocalTime);
    p.anchor = clip.transform.anchor.evaluate(clipLocalTime);
    p.flipHorizontal = clip.transform.flipHorizontal;
    p.flipVertical = clip.transform.flipVertical;
    p.cropLeft = std::clamp(clip.transform.crop.left.evaluate(clipLocalTime), 0.0f, 1.0f);
    p.cropTop = std::clamp(clip.transform.crop.top.evaluate(clipLocalTime), 0.0f, 1.0f);
    p.cropRight = std::clamp(clip.transform.crop.right.evaluate(clipLocalTime), 0.0f, 1.0f);
    p.cropBottom = std::clamp(clip.transform.crop.bottom.evaluate(clipLocalTime), 0.0f, 1.0f);

    const RationalTime sourcePts = clip.mapToSourceTime(clipLocalTime);
    const EvaluatedStabilizationTransform stab =
        VfxEffectCatalog::evaluateClipStabilization(clip, sourcePts, aspectOf(canvasSize));
    if (clip.reframe.active()) {
        applyReframe(p, clip, sourcePts, pictureSize, canvasSize, stab);
    } else if (stab.active) {
        const float zoom = stab.scaleMultiplier / std::max(1.0f, stab.mirrorUvOverscan);
        p.position = Vec2{p.position.x + stab.translationOffsetNorm.x, p.position.y + stab.translationOffsetNorm.y};
        p.rotationDegrees += stab.rotationOffsetDegrees;
        p.scale = Vec2{p.scale.x * zoom, p.scale.y * zoom};
    }
    return p;
}

Vec2 pictureToCanvas(const ClipPlacement& p, Vec2 canvasSize, Vec2 point) noexcept {
    const Vec2 shown{p.flipHorizontal ? 1.0f - point.x : point.x, p.flipVertical ? 1.0f - point.y : point.y};
    const Vec2 fromAnchor{(shown.x - p.anchor.x) * p.base.x * std::abs(p.scale.x),
                          (shown.y - p.anchor.y) * p.base.y * std::abs(p.scale.y)};
    const Vec2 v = turned(fromAnchor, p.rotationDegrees, aspectOf(canvasSize));
    return Vec2{0.5f + (p.anchor.x - 0.5f) * p.base.x + p.position.x + v.x,
                0.5f + (p.anchor.y - 0.5f) * p.base.y + p.position.y + v.y};
}

Vec2 canvasToPicture(const ClipPlacement& p, Vec2 canvasSize, Vec2 point) noexcept {
    const Vec2 v{point.x - 0.5f - (p.anchor.x - 0.5f) * p.base.x - p.position.x,
                 point.y - 0.5f - (p.anchor.y - 0.5f) * p.base.y - p.position.y};
    const Vec2 flat = turned(v, -p.rotationDegrees, aspectOf(canvasSize));
    const float w = std::max(1e-4f, p.base.x * std::abs(p.scale.x));
    const float h = std::max(1e-4f, p.base.y * std::abs(p.scale.y));
    const Vec2 shown{p.anchor.x + flat.x / w, p.anchor.y + flat.y / h};
    return Vec2{p.flipHorizontal ? 1.0f - shown.x : shown.x, p.flipVertical ? 1.0f - shown.y : shown.y};
}

Vec2 storedToUpright(Vec2 p, int rotationDegrees) noexcept {
    switch (quarterTurns(rotationDegrees)) {
        case 1: return Vec2{1.0f - p.y, p.x};
        case 2: return Vec2{1.0f - p.x, 1.0f - p.y};
        case 3: return Vec2{p.y, 1.0f - p.x};
        default: return p;
    }
}

Vec2 uprightToStored(Vec2 p, int rotationDegrees) noexcept {
    return storedToUpright(p, -rotationDegrees);
}

Vec2 uprightSize(const VideoStreamInfo& video) noexcept {
    const Vec2 stored{static_cast<float>(video.width), static_cast<float>(video.height)};
    return quarterTurns(video.rotationDegrees) % 2 == 1 ? Vec2{stored.y, stored.x} : stored;
}

} // namespace cutpro::core
