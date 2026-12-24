#include <cutpro/core/model/mask_ops.h>

#include <cutpro/core/model/keyframe_ops.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

constexpr float kBezierCircleKappa = 0.5522847498f;

[[nodiscard]] Vec2 evalCubic2D(Vec2 p0, Vec2 p1, Vec2 p2, Vec2 p3, float t) noexcept {
    const float u = 1.0f - t;
    const float b0 = u * u * u;
    const float b1 = 3.0f * u * u * t;
    const float b2 = 3.0f * u * t * t;
    const float b3 = t * t * t;
    return Vec2{
        b0 * p0.x + b1 * p1.x + b2 * p2.x + b3 * p3.x,
        b0 * p0.y + b1 * p1.y + b2 * p2.y + b3 * p3.y,
    };
}

template <typename T>
[[nodiscard]] std::optional<std::size_t> findKfNear(const AnimatableProperty<T>& prop,
                                                    const RationalTime& t,
                                                    const RationalTime& tol) {
    const auto& kfs = prop.keyframes();
    for (std::size_t i = 0; i < kfs.size(); ++i) {
        const RationalTime diff = (kfs[i].time >= t) ? (kfs[i].time - t) : (t - kfs[i].time);
        if (diff <= tol) {
            return i;
        }
    }
    return std::nullopt;
}

template <typename T>
void setAnimValueAtTime(AnimatableProperty<T>& prop, const RationalTime& localTime, const T& val) {
    if (!prop.isAnimated()) {
        prop.setStaticValue(val);
        return;
    }
    const Rational tolRate{120, 1};
    const RationalTime tol{1, tolRate};
    if (const auto idx = findKfNear(prop, localTime, tol); idx.has_value()) {
        Keyframe<T> updated = prop.keyframes()[*idx];
        updated.value = val;
        (void)prop.upsertKeyframe(std::move(updated));
        prop.recomputeSmoothTangents();
        return;
    }
    Keyframe<T> kf;
    kf.time = localTime;
    kf.value = val;
    kf.interpolation = InterpolationMode::Linear;
    (void)prop.upsertKeyframe(std::move(kf));
    prop.recomputeSmoothTangents();
}

template <typename T>
bool toggleAnimKeyframe(AnimatableProperty<T>& prop,
                        const RationalTime& localTime,
                        const RationalTime& tol) {
    if (const auto idx = findKfNear(prop, localTime, tol); idx.has_value()) {
        const T cur = prop.evaluate(localTime);
        const RationalTime exactT = prop.keyframes()[*idx].time;
        (void)prop.removeKeyframeAt(exactT);
        if (!prop.isAnimated()) {
            prop.setStaticValue(cur);
        } else {
            prop.recomputeSmoothTangents();
        }
        return true;
    }
    const T cur = prop.evaluate(localTime);
    Keyframe<T> kf;
    kf.time = localTime;
    kf.value = cur;
    kf.interpolation = InterpolationMode::Linear;
    (void)prop.upsertKeyframe(std::move(kf));
    prop.recomputeSmoothTangents();
    return true;
}

template <typename T>
[[nodiscard]] std::optional<RationalTime> findPrevKf(const AnimatableProperty<T>& prop,
                                                     const RationalTime& localTime) {
    const RationalTime eps{1, Rational{2000, 1}};
    std::optional<RationalTime> best;
    for (const auto& kf : prop.keyframes()) {
        if (kf.time + eps < localTime) {
            best = kf.time;
        }
    }
    return best;
}

template <typename T>
[[nodiscard]] std::optional<RationalTime> findNextKf(const AnimatableProperty<T>& prop,
                                                     const RationalTime& localTime) {
    const RationalTime eps{1, Rational{2000, 1}};
    for (const auto& kf : prop.keyframes()) {
        if (kf.time > localTime + eps) {
            return kf.time;
        }
    }
    return std::nullopt;
}

} // namespace

Mask makeDefaultRectMask(MaskId id, std::string name, RectF rect) {
    Mask m;
    m.id = std::move(id);
    m.name = name.empty() ? "Rectangle Mask" : std::move(name);
    m.shapeType = MaskShapeType::Rectangle;
    m.rect.setStaticValue(rect);
    return m;
}

Mask makeDefaultEllipseMask(MaskId id, std::string name, RectF rect) {
    Mask m;
    m.id = std::move(id);
    m.name = name.empty() ? "Ellipse Mask" : std::move(name);
    m.shapeType = MaskShapeType::Ellipse;
    m.rect.setStaticValue(rect);
    return m;
}

BezierPath convertRectMaskToBezierPath(const RectF& rect, bool asEllipse) {
    BezierPath p;
    p.closed = true;
    const float x0 = rect.x;
    const float y0 = rect.y;
    const float x1 = rect.x + rect.width;
    const float y1 = rect.y + rect.height;

    if (!asEllipse) {
        p.vertices = {
            BezierVertex{Vec2{x0, y0}, Vec2{0.0f, 0.0f}, Vec2{0.0f, 0.0f}},
            BezierVertex{Vec2{x1, y0}, Vec2{0.0f, 0.0f}, Vec2{0.0f, 0.0f}},
            BezierVertex{Vec2{x1, y1}, Vec2{0.0f, 0.0f}, Vec2{0.0f, 0.0f}},
            BezierVertex{Vec2{x0, y1}, Vec2{0.0f, 0.0f}, Vec2{0.0f, 0.0f}},
        };
        return p;
    }

    const float cx = 0.5f * (x0 + x1);
    const float cy = 0.5f * (y0 + y1);
    const float rx = 0.5f * rect.width;
    const float ry = 0.5f * rect.height;
    const float kx = rx * kBezierCircleKappa;
    const float ky = ry * kBezierCircleKappa;

    p.vertices = {
        BezierVertex{Vec2{cx, y0}, Vec2{-kx, 0.0f}, Vec2{kx, 0.0f}}, // Top
        BezierVertex{Vec2{x1, cy}, Vec2{0.0f, -ky}, Vec2{0.0f, ky}}, // Right
        BezierVertex{Vec2{cx, y1}, Vec2{kx, 0.0f}, Vec2{-kx, 0.0f}}, // Bottom
        BezierVertex{Vec2{x0, cy}, Vec2{0.0f, ky}, Vec2{0.0f, -ky}}, // Left
    };
    return p;
}

Mask makeDefaultPolygonBezierMask(MaskId id, std::string name, Vec2 center, float radius) {
    Mask m;
    m.id = std::move(id);
    m.name = name.empty() ? "Bezier Mask" : std::move(name);
    m.shapeType = MaskShapeType::BezierPath;
    const RectF box{center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f};
    m.path.setStaticValue(convertRectMaskToBezierPath(box, /*asEllipse=*/false));
    return m;
}

RectF computeBezierPathBounds(const BezierPath& path) noexcept {
    if (path.vertices.empty()) {
        return RectF{0.0f, 0.0f, 0.0f, 0.0f};
    }
    if (path.vertices.size() == 1U) {
        return RectF{path.vertices[0].position.x, path.vertices[0].position.y, 0.0f, 0.0f};
    }

    float minX = path.vertices[0].position.x;
    float maxX = minX;
    float minY = path.vertices[0].position.y;
    float maxY = minY;

    auto expandPt = [&](Vec2 pt) noexcept {
        minX = std::min(minX, pt.x);
        maxX = std::max(maxX, pt.x);
        minY = std::min(minY, pt.y);
        maxY = std::max(maxY, pt.y);
    };

    const std::size_t n = path.vertices.size();
    const std::size_t segCount = path.closed ? n : (n - 1U);
    constexpr int kSubSteps = 16;

    for (std::size_t i = 0; i < segCount; ++i) {
        const BezierVertex& v0 = path.vertices[i];
        const BezierVertex& v1 = path.vertices[(i + 1U) % n];
        const Vec2 p0 = v0.position;
        const Vec2 p1{v0.position.x + v0.outTangent.x, v0.position.y + v0.outTangent.y};
        const Vec2 p2{v1.position.x + v1.inTangent.x, v1.position.y + v1.inTangent.y};
        const Vec2 p3 = v1.position;

        expandPt(p0);
        expandPt(p3);
        for (int s = 1; s < kSubSteps; ++s) {
            const float t = static_cast<float>(s) / static_cast<float>(kSubSteps);
            expandPt(evalCubic2D(p0, p1, p2, p3, t));
        }
    }

    return RectF{minX, minY, std::max(0.0f, maxX - minX), std::max(0.0f, maxY - minY)};
}

Vec2 computeBezierPathCentroid(const BezierPath& path) noexcept {
    if (path.vertices.empty()) {
        return Vec2{0.5f, 0.5f};
    }
    double sx = 0.0;
    double sy = 0.0;
    for (const BezierVertex& v : path.vertices) {
        sx += v.position.x;
        sy += v.position.y;
    }
    const double inv = 1.0 / static_cast<double>(path.vertices.size());
    return Vec2{static_cast<float>(sx * inv), static_cast<float>(sy * inv)};
}

void appendBezierVertex(BezierPath& path, Vec2 position, Vec2 outTangentOffset) {
    BezierVertex v;
    v.position = position;
    v.outTangent = outTangentOffset;
    v.inTangent = Vec2{-outTangentOffset.x, -outTangentOffset.y};
    path.vertices.push_back(v);
}

bool moveBezierVertex(BezierPath& path, std::size_t vertexIndex, Vec2 newPosition) noexcept {
    if (vertexIndex >= path.vertices.size()) {
        return false;
    }
    path.vertices[vertexIndex].position = newPosition;
    return true;
}

bool setBezierVertexHandle(BezierPath& path,
                           std::size_t vertexIndex,
                           bool isOutHandle,
                           Vec2 handleOffset,
                           bool mirrorOppositeSmooth) noexcept {
    if (vertexIndex >= path.vertices.size()) {
        return false;
    }
    BezierVertex& v = path.vertices[vertexIndex];
    if (isOutHandle) {
        v.outTangent = handleOffset;
        if (mirrorOppositeSmooth) {
            v.inTangent = Vec2{-handleOffset.x, -handleOffset.y};
        }
    } else {
        v.inTangent = handleOffset;
        if (mirrorOppositeSmooth) {
            v.outTangent = Vec2{-handleOffset.x, -handleOffset.y};
        }
    }
    return true;
}

bool toggleBezierVertexSmoothCorner(BezierPath& path, std::size_t vertexIndex) noexcept {
    const std::size_t n = path.vertices.size();
    if (vertexIndex >= n) {
        return false;
    }
    BezierVertex& v = path.vertices[vertexIndex];
    const float curMag = std::hypot(v.inTangent.x, v.inTangent.y) +
                         std::hypot(v.outTangent.x, v.outTangent.y);
    if (curMag > 1e-4f) {
        v.inTangent = Vec2{0.0f, 0.0f};
        v.outTangent = Vec2{0.0f, 0.0f};
        return true;
    }

    if (n < 2U) {
        v.inTangent = Vec2{-0.06f, 0.0f};
        v.outTangent = Vec2{0.06f, 0.0f};
        return true;
    }

    const std::size_t prevIdx =
        (vertexIndex > 0U) ? (vertexIndex - 1U) : (path.closed ? (n - 1U) : 0U);
    const std::size_t nextIdx =
        (vertexIndex + 1U < n) ? (vertexIndex + 1U) : (path.closed ? 0U : (n - 1U));

    const Vec2 prevPos = path.vertices[prevIdx].position;
    const Vec2 nextPos = path.vertices[nextIdx].position;
    Vec2 dir{nextPos.x - prevPos.x, nextPos.y - prevPos.y};
    if (std::hypot(dir.x, dir.y) <= 1e-5f) {
        dir = Vec2{0.18f, 0.0f};
    }
    v.outTangent = Vec2{dir.x * 0.22f, dir.y * 0.22f};
    v.inTangent = Vec2{-v.outTangent.x, -v.outTangent.y};
    return true;
}

bool removeBezierVertex(BezierPath& path, std::size_t vertexIndex) {
    if (vertexIndex >= path.vertices.size()) {
        return false;
    }
    path.vertices.erase(path.vertices.begin() + static_cast<std::ptrdiff_t>(vertexIndex));
    if (path.vertices.size() < 3U) {
        path.closed = false;
    }
    return true;
}

void setBezierPathClosed(BezierPath& path, bool closed) noexcept {
    path.closed = closed;
}

void translateBezierPath(BezierPath& path, Vec2 delta) noexcept {
    for (BezierVertex& v : path.vertices) {
        v.position.x += delta.x;
        v.position.y += delta.y;
    }
}

bool hasEnabledMasks(std::span<const Mask> masks) noexcept {
    for (const Mask& m : masks) {
        if (m.enabled) {
            return true;
        }
    }
    return false;
}

bool hasAnyActiveMasksOnClip(const Clip& clip) noexcept {
    if (hasEnabledMasks(clip.masks)) {
        return true;
    }
    for (const EffectInstance& fx : clip.effects) {
        if (fx.enabled && hasEnabledMasks(fx.masks)) {
            return true;
        }
    }
    return false;
}

void setMaskRectAtTime(Mask& mask, const RationalTime& localTime, const RectF& newRect) {
    RectF sanitized = newRect;
    sanitized.width = std::max(0.005f, sanitized.width);
    sanitized.height = std::max(0.005f, sanitized.height);
    setAnimValueAtTime(mask.rect, localTime, sanitized);
}

void setMaskPathAtTime(Mask& mask, const RationalTime& localTime, const BezierPath& newPath) {
    setAnimValueAtTime(mask.path, localTime, newPath);
}

void setMaskFeatherAtTime(Mask& mask, const RationalTime& localTime, float featherPx) {
    setAnimValueAtTime(mask.feather, localTime, std::clamp(featherPx, 0.0f, 300.0f));
}

void setMaskExpansionAtTime(Mask& mask, const RationalTime& localTime, float expansionPx) {
    setAnimValueAtTime(mask.expansion, localTime, std::clamp(expansionPx, -200.0f, 200.0f));
}

void setMaskOpacityAtTime(Mask& mask, const RationalTime& localTime, float opacity01) {
    setAnimValueAtTime(mask.opacity, localTime, std::clamp(opacity01, 0.0f, 1.0f));
}

void translateMaskAtTime(Mask& mask, const RationalTime& localTime, Vec2 deltaNorm) {
    if (mask.shapeType == MaskShapeType::BezierPath) {
        BezierPath p = mask.path.evaluate(localTime);
        translateBezierPath(p, deltaNorm);
        setMaskPathAtTime(mask, localTime, p);
    } else {
        RectF r = mask.rect.evaluate(localTime);
        r.x += deltaNorm.x;
        r.y += deltaNorm.y;
        setMaskRectAtTime(mask, localTime, r);
    }
}

bool isMaskChannelAnimated(const Mask& mask, MaskKeyframeChannel channel) noexcept {
    switch (channel) {
        case MaskKeyframeChannel::Shape:
            return (mask.shapeType == MaskShapeType::BezierPath) ? mask.path.isAnimated()
                                                                 : mask.rect.isAnimated();
        case MaskKeyframeChannel::Feather:
            return mask.feather.isAnimated();
        case MaskKeyframeChannel::Expansion:
            return mask.expansion.isAnimated();
        case MaskKeyframeChannel::Opacity:
            return mask.opacity.isAnimated();
    }
    return false;
}

bool isMaskChannelAtKeyframe(const Mask& mask,
                             MaskKeyframeChannel channel,
                             const RationalTime& localTime,
                             const RationalTime& tolerance) {
    switch (channel) {
        case MaskKeyframeChannel::Shape:
            return (mask.shapeType == MaskShapeType::BezierPath)
                       ? findKfNear(mask.path, localTime, tolerance).has_value()
                       : findKfNear(mask.rect, localTime, tolerance).has_value();
        case MaskKeyframeChannel::Feather:
            return findKfNear(mask.feather, localTime, tolerance).has_value();
        case MaskKeyframeChannel::Expansion:
            return findKfNear(mask.expansion, localTime, tolerance).has_value();
        case MaskKeyframeChannel::Opacity:
            return findKfNear(mask.opacity, localTime, tolerance).has_value();
    }
    return false;
}

bool toggleMaskChannelKeyframeAtTime(Mask& mask,
                                     MaskKeyframeChannel channel,
                                     const RationalTime& localTime,
                                     const RationalTime& tolerance) {
    switch (channel) {
        case MaskKeyframeChannel::Shape:
            return (mask.shapeType == MaskShapeType::BezierPath)
                       ? toggleAnimKeyframe(mask.path, localTime, tolerance)
                       : toggleAnimKeyframe(mask.rect, localTime, tolerance);
        case MaskKeyframeChannel::Feather:
            return toggleAnimKeyframe(mask.feather, localTime, tolerance);
        case MaskKeyframeChannel::Expansion:
            return toggleAnimKeyframe(mask.expansion, localTime, tolerance);
        case MaskKeyframeChannel::Opacity:
            return toggleAnimKeyframe(mask.opacity, localTime, tolerance);
    }
    return false;
}

std::optional<RationalTime> findPrevMaskKeyframeTime(const Mask& mask,
                                                     MaskKeyframeChannel channel,
                                                     const RationalTime& localTime) {
    switch (channel) {
        case MaskKeyframeChannel::Shape:
            return (mask.shapeType == MaskShapeType::BezierPath)
                       ? findPrevKf(mask.path, localTime)
                       : findPrevKf(mask.rect, localTime);
        case MaskKeyframeChannel::Feather:
            return findPrevKf(mask.feather, localTime);
        case MaskKeyframeChannel::Expansion:
            return findPrevKf(mask.expansion, localTime);
        case MaskKeyframeChannel::Opacity:
            return findPrevKf(mask.opacity, localTime);
    }
    return std::nullopt;
}

std::optional<RationalTime> findNextMaskKeyframeTime(const Mask& mask,
                                                     MaskKeyframeChannel channel,
                                                     const RationalTime& localTime) {
    switch (channel) {
        case MaskKeyframeChannel::Shape:
            return (mask.shapeType == MaskShapeType::BezierPath)
                       ? findNextKf(mask.path, localTime)
                       : findNextKf(mask.rect, localTime);
        case MaskKeyframeChannel::Feather:
            return findNextKf(mask.feather, localTime);
        case MaskKeyframeChannel::Expansion:
            return findNextKf(mask.expansion, localTime);
        case MaskKeyframeChannel::Opacity:
            return findNextKf(mask.opacity, localTime);
    }
    return std::nullopt;
}

std::vector<RationalTime> collectMaskKeyframeTimes(const Mask& mask) {
    std::vector<RationalTime> times;
    auto appendFrom = [&](const auto& kfs) {
        for (const auto& kf : kfs) {
            times.push_back(kf.time);
        }
    };
    if (mask.shapeType == MaskShapeType::BezierPath) {
        appendFrom(mask.path.keyframes());
    } else {
        appendFrom(mask.rect.keyframes());
    }
    appendFrom(mask.feather.keyframes());
    appendFrom(mask.expansion.keyframes());
    appendFrom(mask.opacity.keyframes());

    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return times;
}

Vec2 transformPointSimilarity(Vec2 ptNorm,
                              Vec2 pivotNorm,
                              Vec2 translationNorm,
                              float scale,
                              float rotationDegrees,
                              float aspectWOverH) noexcept {
    const float safeAspect = std::max(0.05f, aspectWOverH);
    const float rad = rotationDegrees * (std::numbers::pi_v<float> / 180.0f);
    const float cosT = std::cos(rad);
    const float sinT = std::sin(rad);

    // Rotate & scale in square-pixel metric `(x * aspect, y)` so rotations never shear on 16:9!
    const float dx = (ptNorm.x - pivotNorm.x) * safeAspect * scale;
    const float dy = (ptNorm.y - pivotNorm.y) * scale;

    const float rx = dx * cosT - dy * sinT;
    const float ry = dx * sinT + dy * cosT;

    return Vec2{
        pivotNorm.x + translationNorm.x + (rx / safeAspect),
        pivotNorm.y + translationNorm.y + ry,
    };
}

BezierPath transformBezierPathSimilarity(const BezierPath& basePath,
                                         Vec2 pivotNorm,
                                         Vec2 translationNorm,
                                         float scale,
                                         float rotationDegrees,
                                         float aspectWOverH) {
    const float safeAspect = std::max(0.05f, aspectWOverH);
    const float rad = rotationDegrees * (std::numbers::pi_v<float> / 180.0f);
    const float cosT = std::cos(rad);
    const float sinT = std::sin(rad);

    auto transformVectorOffset = [&](Vec2 vecOff) noexcept -> Vec2 {
        const float vx = vecOff.x * safeAspect * scale;
        const float vy = vecOff.y * scale;
        const float rx = vx * cosT - vy * sinT;
        const float ry = vx * sinT + vy * cosT;
        return Vec2{rx / safeAspect, ry};
    };

    BezierPath out;
    out.closed = basePath.closed;
    out.vertices.reserve(basePath.vertices.size());
    for (const BezierVertex& v : basePath.vertices) {
        out.vertices.push_back(BezierVertex{
            transformPointSimilarity(
                v.position, pivotNorm, translationNorm, scale, rotationDegrees, safeAspect),
            transformVectorOffset(v.inTangent),
            transformVectorOffset(v.outTangent),
        });
    }
    return out;
}

void bakeTrackedKeyframesIntoMask(Mask& mask,
                                  const RationalTime& referenceLocalTime,
                                  Vec2 referencePivotNorm,
                                  const RectF& roiRect,
                                  std::span<const SimilarityDelta2D> samples,
                                  TrackerBindingMode mode,
                                  float aspectWOverH) {
    if (samples.empty()) {
        return;
    }

    const bool applyScale = (mode == TrackerBindingMode::PositionScale ||
                             mode == TrackerBindingMode::PositionScaleRotation);
    const bool applyRot = (mode == TrackerBindingMode::PositionScaleRotation);

    bool hasSignificantRotation = false;
    if (applyRot) {
        for (const SimilarityDelta2D& s : samples) {
            if (std::abs(s.rotationDegrees) > 0.05f) {
                hasSignificantRotation = true;
                break;
            }
        }
    }

    // If a Rectangle/Ellipse mask undergoes tracked rotation, convert it to an exact 4-knot
    // `BezierPath` so rotated edges/ellipses orient faithfully with the tracked object!
    if (mask.shapeType != MaskShapeType::BezierPath && hasSignificantRotation) {
        const RectF baseRect = mask.rect.evaluate(referenceLocalTime);
        const bool wasEllipse = (mask.shapeType == MaskShapeType::Ellipse);
        mask.path.clearKeyframes();
        mask.path.setStaticValue(convertRectMaskToBezierPath(baseRect, wasEllipse));
        mask.shapeType = MaskShapeType::BezierPath;
    }

    if (mask.shapeType == MaskShapeType::BezierPath) {
        const BezierPath refPath = mask.path.evaluate(referenceLocalTime);
        std::vector<Keyframe<BezierPath>> kfs = mask.path.keyframes();
        for (const SimilarityDelta2D& s : samples) {
            const float sc = applyScale ? std::max(0.05f, s.scale) : 1.0f;
            const float rot = applyRot ? s.rotationDegrees : 0.0f;
            Keyframe<BezierPath> kf;
            kf.time = s.clipLocalTime;
            kf.value = transformBezierPathSimilarity(
                refPath, referencePivotNorm, s.translationNorm, sc, rot, aspectWOverH);
            kf.interpolation = InterpolationMode::Linear;
            kfs.push_back(std::move(kf));
        }
        mask.path.setKeyframes(std::move(kfs));
    } else {
        const RectF refRect = mask.rect.evaluate(referenceLocalTime);
        const Vec2 refCenter{refRect.x + 0.5f * refRect.width, refRect.y + 0.5f * refRect.height};
        const Vec2 relCenterOffset{refCenter.x - referencePivotNorm.x,
                                   refCenter.y - referencePivotNorm.y};

        std::vector<Keyframe<RectF>> kfs = mask.rect.keyframes();
        for (const SimilarityDelta2D& s : samples) {
            const float sc = applyScale ? std::max(0.05f, s.scale) : 1.0f;
            const float newW = std::max(0.005f, refRect.width * sc);
            const float newH = std::max(0.005f, refRect.height * sc);
            const float newCx =
                referencePivotNorm.x + s.translationNorm.x + relCenterOffset.x * sc;
            const float newCy =
                referencePivotNorm.y + s.translationNorm.y + relCenterOffset.y * sc;

            Keyframe<RectF> kf;
            kf.time = s.clipLocalTime;
            kf.value = RectF{newCx - 0.5f * newW, newCy - 0.5f * newH, newW, newH};
            kf.interpolation = InterpolationMode::Linear;
            kfs.push_back(std::move(kf));
        }
        mask.rect.setKeyframes(std::move(kfs));
    }

    // Record `TrackerBinding` trajectory metadata cleanly
    TrackerBinding binding = mask.trackerBinding.value_or(TrackerBinding{});
    if (binding.trackerId.empty()) {
        binding.trackerId = "trk_" + mask.id.value();
    }
    binding.mode = mode;
    binding.syncFlagsFromMode();
    binding.roiRect = roiRect;

    RationalTime minT = samples.front().clipLocalTime;
    RationalTime maxT = samples.front().clipLocalTime;
    for (const SimilarityDelta2D& s : samples) {
        if (s.clipLocalTime < minT) minT = s.clipLocalTime;
        if (s.clipLocalTime > maxT) maxT = s.clipLocalTime;
        binding.trackedTransform.positionX.upsertKeyframe(Keyframe<float>{
            s.clipLocalTime, s.translationNorm.x, InterpolationMode::Linear});
        binding.trackedTransform.positionY.upsertKeyframe(Keyframe<float>{
            s.clipLocalTime, s.translationNorm.y, InterpolationMode::Linear});
        if (applyScale) {
            const float sc = std::max(0.05f, s.scale);
            binding.trackedTransform.scaleX.upsertKeyframe(
                Keyframe<float>{s.clipLocalTime, sc, InterpolationMode::Linear});
            binding.trackedTransform.scaleY.upsertKeyframe(
                Keyframe<float>{s.clipLocalTime, sc, InterpolationMode::Linear});
        }
        if (applyRot) {
            binding.trackedTransform.rotationDegrees.upsertKeyframe(
                Keyframe<float>{s.clipLocalTime, s.rotationDegrees, InterpolationMode::Linear});
        }
    }
    binding.keyframeRange = TimeRange{minT, maxT - minT};
    mask.trackerBinding = std::move(binding);
}

void bakeTrackedKeyframesIntoClipTransform(Clip& targetClip,
                                           const Clip& trackedSourceClip,
                                           const RationalTime& referenceSourceLocalTime,
                                           std::span<const SimilarityDelta2D> samples,
                                           TrackerBindingMode mode) {
    if (samples.empty()) {
        return;
    }

    const RationalTime refTimelineTime =
        trackedSourceClip.timelineStart + referenceSourceLocalTime;
    const RationalTime zeroTarget{0, targetClip.duration.rate()};
    RationalTime refTargetLocal = refTimelineTime - targetClip.timelineStart;
    if (refTargetLocal < zeroTarget) refTargetLocal = zeroTarget;
    if (refTargetLocal > targetClip.duration) refTargetLocal = targetClip.duration;

    const Vec2 basePos = targetClip.transform.evaluatePosition(refTargetLocal);
    const Vec2 baseScale = targetClip.transform.evaluateScale(refTargetLocal);
    const float baseRot = targetClip.transform.rotationDegrees.evaluate(refTargetLocal);

    const bool applyScale = (mode == TrackerBindingMode::PositionScale ||
                             mode == TrackerBindingMode::PositionScaleRotation);
    const bool applyRot = (mode == TrackerBindingMode::PositionScaleRotation);

    for (const SimilarityDelta2D& s : samples) {
        const RationalTime absTime = trackedSourceClip.timelineStart + s.clipLocalTime;
        if (absTime < targetClip.timelineStart || absTime > targetClip.timelineRange().end()) {
            continue;
        }
        const RationalTime tgtLocal =
            (absTime - targetClip.timelineStart).rescaledTo(targetClip.duration.rate());

        targetClip.transform.positionX.upsertKeyframe(Keyframe<float>{
            tgtLocal, basePos.x + s.translationNorm.x, InterpolationMode::Linear});
        targetClip.transform.positionY.upsertKeyframe(Keyframe<float>{
            tgtLocal, basePos.y + s.translationNorm.y, InterpolationMode::Linear});
        if (applyScale) {
            const float sc = std::max(0.05f, s.scale);
            targetClip.transform.scaleX.upsertKeyframe(
                Keyframe<float>{tgtLocal, baseScale.x * sc, InterpolationMode::Linear});
            targetClip.transform.scaleY.upsertKeyframe(
                Keyframe<float>{tgtLocal, baseScale.y * sc, InterpolationMode::Linear});
        }
        if (applyRot) {
            targetClip.transform.rotationDegrees.upsertKeyframe(
                Keyframe<float>{tgtLocal, baseRot + s.rotationDegrees, InterpolationMode::Linear});
        }
    }
}

} // namespace cutpro::core
