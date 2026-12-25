#include <cutpro/core/model/smart_video.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace cutpro::core {

namespace {

// The same frame can have slightly different times in the original and in its proxy, because some
// files only count in milliseconds.
[[nodiscard]] RationalTime withSlack(const RationalTime& t) {
    return t + RationalTime{3, Rational{1000, 1}};
}

// Samples [first, last) of the scene that plays at `sourcePts`.
template <typename Sample>
[[nodiscard]] std::pair<std::size_t, std::size_t> sceneAt(const std::vector<Sample>& samples, const RationalTime& sourcePts) {
    const auto after = std::upper_bound(samples.begin(), samples.end(), withSlack(sourcePts),
                                        [](const RationalTime& t, const Sample& s) { return t < s.sourcePts; });
    std::size_t first = after == samples.begin() ? 0U : static_cast<std::size_t>(after - samples.begin()) - 1U;
    std::size_t last = first + 1U;
    while (first > 0 && !samples[first].cut) {
        --first;
    }
    while (last < samples.size() && !samples[last].cut) {
        ++last;
    }
    return {first, last};
}

// A camera that shows 1/span of a side can only be centred where it stays inside the picture
[[nodiscard]] float insidePicture(float center, float span) {
    const float half = 0.5f / std::max(1.0f, span);
    return std::clamp(center, half, 1.0f - half);
}

} // namespace

ReframeView evaluateReframe(const ReframeSettings& settings,
                            const RationalTime& sourcePts,
                            Vec2 coverSize,
                            Vec2 stabilizeOffset,
                            float stabilizeZoom) {
    ReframeView view;
    view.zoom = std::clamp(settings.zoom, 1.0f, ReframeSettings::kMaxZoom);
    if (!settings.samples.empty()) {
        const auto [first, last] = sceneAt(settings.samples, sourcePts);
        const float smooth = std::clamp(settings.smoothness, 0.0f, 1.0f);
        const bool still = smooth >= 0.995f;
        const double sigma = 0.08 + 2.2 * smooth * smooth;
        const double now = sourcePts.toSecondsDouble();
        // The average over the scene is only the fallback for a time far from all samples
        double x = 0.0;
        double y = 0.0;
        double weights = 0.0;
        double d1 = 0.0;
        double d2 = 0.0;
        double dx = 0.0;
        double dy = 0.0;
        double logSize = 0.0;
        double sizeWeights = 0.0;
        double nearest = 1e30;
        std::size_t nearestIndex = first;
        for (std::size_t i = first; i < last; ++i) {
            const ReframeSample& s = settings.samples[i];
            const double d = (s.sourcePts.toSecondsDouble() - now) / sigma;
            if (std::abs(d) < nearest) {
                nearest = std::abs(d);
                nearestIndex = i;
            }
            const double w = (still ? 1.0 : std::exp(-0.5 * d * d)) * (0.02 + static_cast<double>(s.confidence));
            x += w * s.center.x;
            y += w * s.center.y;
            weights += w;
            d1 += w * d;
            d2 += w * d * d;
            dx += w * d * s.center.x;
            dy += w * d * s.center.y;
            if (s.size > 0.001f) {
                logSize += w * std::log(s.size);
                sizeWeights += w;
            }
        }
        if (weights > 1e-9) {
            x /= weights;
            y /= weights;
            if (!still) {
                // A plain average lags behind a moving subject at both ends of a scene. The small
                // constant keeps the slope from reacting to the trembling of a few samples.
                const double middle = d1 / weights;
                const double spread = d2 / weights - middle * middle + 0.05;
                x -= middle * (dx / weights - middle * x) / spread;
                y -= middle * (dy / weights - middle * y) / spread;
            }
            view.center = Vec2{static_cast<float>(x), static_cast<float>(y)};
        } else {
            view.center = settings.samples[nearestIndex].center;
        }
        if (settings.keepSize && settings.referenceSize > 0.001f && sizeWeights > 1e-9) {
            const auto size = static_cast<float>(std::exp(logSize / sizeWeights));
            view.zoom = std::clamp(view.zoom * settings.referenceSize / size, 1.0f, ReframeSettings::kMaxZoom);
        }
    }
    view.zoom *= std::max(1.0f, stabilizeZoom);
    const float spanX = std::max(1.0f, coverSize.x) * view.zoom;
    const float spanY = std::max(1.0f, coverSize.y) * view.zoom;
    if (settings.target == ReframeTarget::Face) {
        view.center.y += 0.08f / spanY; // Room for the shoulders: the face sits a little above the middle
    }
    view.center.x = insidePicture(view.center.x - stabilizeOffset.x, spanX);
    view.center.y = insidePicture(view.center.y - stabilizeOffset.y, spanY);
    return view;
}

FlickerGains evaluateFlickerGains(const VideoCleanupSettings& settings, const RationalTime& sourcePts) {
    FlickerGains gains;
    gains.fill(1.0f);
    if (!settings.removesFlicker()) {
        return gains;
    }
    constexpr double kSigma = 0.3; // Seconds: slower changes are part of the picture
    constexpr double kReach = 3.0 * kSigma;
    const auto& samples = settings.flicker->samples;
    const auto [first, last] = sceneAt(samples, sourcePts);
    const auto begin = samples.begin() + static_cast<std::ptrdiff_t>(first);
    const auto end = samples.begin() + static_cast<std::ptrdiff_t>(last);
    auto current = std::upper_bound(begin, end, withSlack(sourcePts),
                                    [](const RationalTime& t, const FlickerCurve::Sample& s) { return t < s.sourcePts; });
    if (current != begin) {
        --current;
    }
    const double now = current->sourcePts.toSecondsDouble();
    if (std::abs(now - sourcePts.toSecondsDouble()) > 0.5) {
        return gains; // Outside what was measured
    }

    // A straight line through the levels around this frame. Unlike an average it follows a fade
    // even at the ends of a scene, so only the flicker is left over.
    double s0 = 0.0;
    double s1 = 0.0;
    double s2 = 0.0;
    std::array<double, FlickerCurve::kBands> v0{};
    std::array<double, FlickerCurve::kBands> v1{};
    const auto add = [&](const FlickerCurve::Sample& s) {
        const double d = s.sourcePts.toSecondsDouble() - now;
        if (std::abs(d) > kReach) {
            return false;
        }
        const double w = std::exp(-0.5 * d * d / (kSigma * kSigma));
        s0 += w;
        s1 += w * d;
        s2 += w * d * d;
        for (std::size_t b = 0; b < v0.size(); ++b) {
            v0[b] += w * s.level[b];
            v1[b] += w * d * s.level[b];
        }
        return true;
    };
    for (auto it = current; it != end && add(*it); ++it) {
    }
    for (auto it = current; it != begin && add(*std::prev(it)); --it) {
    }
    const double det = s0 * s2 - s1 * s1;
    if (s0 < 2.0 || det <= 1e-12) {
        return gains; // Too few frames to tell
    }
    const double strength = std::clamp(static_cast<double>(settings.deflickerStrength), 0.0, 1.0);
    for (std::size_t b = 0; b < gains.size(); ++b) {
        const double expected = (s2 * v0[b] - s1 * v1[b]) / det;
        const double change = (expected - current->level[b]) * FlickerCurve::kUnit;
        gains[b] = static_cast<float>(std::exp(std::clamp(change * strength, -0.7, 0.7)));
    }
    return gains;
}

// ---- Object removal mark evaluation ------------------------------------------------------------

std::optional<RectF> computeObjectMarkBounds(const ObjectMarkKeyframe& mark) noexcept {
    float left = 1e9f;
    float top = 1e9f;
    float right = -1e9f;
    float bottom = -1e9f;
    bool any = false;

    if (mark.box.has_value() && mark.box->width > 0.0f && mark.box->height > 0.0f) {
        left = std::min(left, mark.box->x);
        top = std::min(top, mark.box->y);
        right = std::max(right, mark.box->x + mark.box->width);
        bottom = std::max(bottom, mark.box->y + mark.box->height);
        any = true;
    }
    for (const ImageStroke& s : mark.strokes) {
        const float r = std::clamp(s.radius, ImageStroke::kMinRadius, ImageStroke::kMaxRadius);
        for (const Vec2& p : s.points) {
            left = std::min(left, p.x - r);
            top = std::min(top, p.y - r);
            right = std::max(right, p.x + r);
            bottom = std::max(bottom, p.y + r);
            any = true;
        }
    }
    if (!any) {
        return std::nullopt;
    }
    const float cl = std::clamp(left, 0.0f, 1.0f);
    const float ct = std::clamp(top, 0.0f, 1.0f);
    const float cr = std::clamp(right, cl, 1.0f);
    const float cb = std::clamp(bottom, ct, 1.0f);
    if (cr <= cl && cb <= ct) {
        return std::nullopt;
    }
    return RectF{cl, ct, std::max(0.002f, cr - cl), std::max(0.002f, cb - ct)};
}

void sanitizeObjectRemovalSettings(ObjectRemovalSettings& settings) {
    settings.edgeBlend = std::clamp(settings.edgeBlend, 0.0f, 1.0f);

    for (ObjectMarkKeyframe& m : settings.marks) {
        if (m.box.has_value()) {
            const float x0 = m.box->x;
            const float y0 = m.box->y;
            const float w0 = m.box->width;
            const float h0 = m.box->height;
            if (x0 < 0.0f || x0 > 1.0f || x0 + w0 > 1.0f) {
                const float right = std::clamp(x0 + w0, 0.0f, 1.0f);
                m.box->x = std::clamp(x0, 0.0f, 1.0f);
                m.box->width = right - m.box->x;
            }
            if (y0 < 0.0f || y0 > 1.0f || y0 + h0 > 1.0f) {
                const float bottom = std::clamp(y0 + h0, 0.0f, 1.0f);
                m.box->y = std::clamp(y0, 0.0f, 1.0f);
                m.box->height = bottom - m.box->y;
            }
            if (m.box->width <= 1e-4f || m.box->height <= 1e-4f) {
                m.box.reset();
            }
        }
        if (m.strokes.size() > ObjectMarkKeyframe::kMaxStrokes) {
            m.strokes.resize(ObjectMarkKeyframe::kMaxStrokes);
        }
        for (ImageStroke& s : m.strokes) {
            s.radius = std::clamp(s.radius, ImageStroke::kMinRadius, ImageStroke::kMaxRadius);
            if (s.points.size() > ImageStroke::kMaxPoints) {
                s.points.resize(ImageStroke::kMaxPoints);
            }
            for (Vec2& p : s.points) {
                p.x = std::clamp(p.x, 0.0f, 1.0f);
                p.y = std::clamp(p.y, 0.0f, 1.0f);
            }
        }
        std::erase_if(m.strokes, [](const ImageStroke& s) { return s.points.empty(); });
    }
    std::erase_if(settings.marks, [](const ObjectMarkKeyframe& m) { return m.empty(); });
    std::stable_sort(settings.marks.begin(),
                     settings.marks.end(),
                     [](const ObjectMarkKeyframe& a, const ObjectMarkKeyframe& b) {
                         return a.sourcePts < b.sourcePts;
                     });
    if (settings.marks.size() > ObjectRemovalSettings::kMaxKeyframes) {
        settings.marks.resize(ObjectRemovalSettings::kMaxKeyframes);
    }

    for (ObjectTrackSample& t : settings.track) {
        t.center.x = std::clamp(t.center.x, -0.5f, 1.5f);
        t.center.y = std::clamp(t.center.y, -0.5f, 1.5f);
        t.scale = std::clamp(t.scale, 0.2f, 5.0f);
        t.rotationDegrees = std::clamp(t.rotationDegrees, -360.0f, 360.0f);
        t.confidence = std::clamp(t.confidence, 0.0f, 1.0f);
    }
    std::stable_sort(settings.track.begin(),
                     settings.track.end(),
                     [](const ObjectTrackSample& a, const ObjectTrackSample& b) {
                         return a.sourcePts < b.sourcePts;
                     });
    if (!settings.hasMarks()) {
        settings.enabled = false;
    }
}

namespace {

struct InterpolatedPose {
    Vec2 center{0.5f, 0.5f};
    float scale = 1.0f;
    float rotationDeg = 0.0f;
    std::size_t sceneFirst = 0;
};

[[nodiscard]] InterpolatedPose sampleTrackPose(const std::vector<ObjectTrackSample>& track,
                                               const RationalTime& pts) {
    if (track.empty()) {
        return {};
    }
    const auto [first, last] = sceneAt(track, pts);
    const auto begin = track.begin() + static_cast<std::ptrdiff_t>(first);
    const auto end = track.begin() + static_cast<std::ptrdiff_t>(last);
    if (begin == end) {
        return {};
    }

    const auto upper = std::upper_bound(
        begin, end, pts, [](const RationalTime& t, const ObjectTrackSample& s) {
            return t < s.sourcePts;
        });
    if (upper == begin) {
        return {begin->center, begin->scale, begin->rotationDegrees, first};
    }
    if (upper == end) {
        const auto prev = std::prev(end);
        return {prev->center, prev->scale, prev->rotationDegrees, first};
    }

    const ObjectTrackSample& a = *std::prev(upper);
    const ObjectTrackSample& b = *upper;
    const double spanSec = (b.sourcePts - a.sourcePts).toSecondsDouble();
    const double alpha =
        spanSec > 1e-6 ? std::clamp((pts - a.sourcePts).toSecondsDouble() / spanSec, 0.0, 1.0)
                       : 0.0;
    return {
        lerpValue(a.center, b.center, alpha),
        lerpValue(a.scale, b.scale, alpha),
        lerpValue(a.rotationDegrees, b.rotationDegrees, alpha),
        first,
    };
}

[[nodiscard]] ObjectMarkKeyframe transportMark(const ObjectMarkKeyframe& base,
                                               const std::vector<ObjectTrackSample>& track,
                                               const RationalTime& targetPts) {
    ObjectMarkKeyframe out = base;
    out.sourcePts = targetPts;
    if (track.empty()) {
        return out;
    }
    const auto boundsOpt = computeObjectMarkBounds(base);
    if (!boundsOpt.has_value()) {
        return out;
    }
    const Vec2 c0{boundsOpt->x + boundsOpt->width * 0.5f,
                  boundsOpt->y + boundsOpt->height * 0.5f};

    const InterpolatedPose p0 = sampleTrackPose(track, base.sourcePts);
    const InterpolatedPose pt = sampleTrackPose(track, targetPts);
    const float scaleRatio = std::clamp(pt.scale / std::max(0.1f, p0.scale), 0.25f, 4.0f);
    const float dRotRad =
        (pt.rotationDeg - p0.rotationDeg) * (std::numbers::pi_v<float> / 180.0f);
    const float cosR = std::cos(dRotRad) * scaleRatio;
    const float sinR = std::sin(dRotRad) * scaleRatio;
    const Vec2 newCenter{
        c0.x + (pt.center.x - p0.center.x),
        c0.y + (pt.center.y - p0.center.y),
    };

    if (out.box.has_value()) {
        const float bw = std::clamp(out.box->width * scaleRatio, 0.004f, 1.0f);
        const float bh = std::clamp(out.box->height * scaleRatio, 0.004f, 1.0f);
        out.box = RectF{
            newCenter.x - bw * 0.5f,
            newCenter.y - bh * 0.5f,
            bw,
            bh,
        };
    }
    for (ImageStroke& s : out.strokes) {
        s.radius = std::clamp(s.radius * scaleRatio,
                              ImageStroke::kMinRadius,
                              ImageStroke::kMaxRadius);
        for (Vec2& p : s.points) {
            const float dx = p.x - c0.x;
            const float dy = p.y - c0.y;
            p.x = newCenter.x + (cosR * dx - sinR * dy);
            p.y = newCenter.y + (sinR * dx + cosR * dy);
        }
    }
    return out;
}

void shiftMark(ObjectMarkKeyframe& mark, Vec2 delta) noexcept {
    if (mark.box.has_value()) {
        mark.box->x += delta.x;
        mark.box->y += delta.y;
    }
    for (ImageStroke& s : mark.strokes) {
        for (Vec2& p : s.points) {
            p.x += delta.x;
            p.y += delta.y;
        }
    }
}

} // namespace

EvaluatedObjectMark evaluateObjectMark(const ObjectRemovalSettings& settings,
                                       const RationalTime& sourcePts) {
    EvaluatedObjectMark res;
    if (settings.marks.empty()) {
        return res;
    }

    const double targetSec = sourcePts.toSecondsDouble();
    constexpr double kKeyframeSnapSec = 0.004; // Within ~4 ms counts as on that frame's keyframe

    // Filter to marks belonging to the active scene when scene cuts were recorded in `track`
    std::optional<std::size_t> activeScene;
    if (!settings.track.empty()) {
        activeScene = sampleTrackPose(settings.track, sourcePts).sceneFirst;
    }

    std::vector<std::size_t> validIndices;
    validIndices.reserve(settings.marks.size());
    for (std::size_t i = 0; i < settings.marks.size(); ++i) {
        if (settings.marks[i].empty()) continue;
        if (activeScene.has_value() &&
            sampleTrackPose(settings.track, settings.marks[i].sourcePts).sceneFirst != *activeScene) {
            continue;
        }
        validIndices.push_back(i);
    }
    if (validIndices.empty()) {
        return res;
    }

    // Exact match on a user keyframe
    for (const std::size_t idx : validIndices) {
        if (std::abs(settings.marks[idx].sourcePts.toSecondsDouble() - targetSec) <= kKeyframeSnapSec) {
            const ObjectMarkKeyframe& exact = settings.marks[idx];
            const auto b = computeObjectMarkBounds(exact);
            if (!b.has_value()) return res;
            res.valid = true;
            res.box = exact.box;
            res.strokes = exact.strokes;
            res.bounds = *b;
            res.center = Vec2{b->x + b->width * 0.5f, b->y + b->height * 0.5f};
            res.atKeyframe = true;
            res.keyframeIndex = idx;
            return res;
        }
    }

    ObjectMarkKeyframe evaluated;
    const std::size_t firstIdx = validIndices.front();
    const std::size_t lastIdx = validIndices.back();

    if (sourcePts <= settings.marks[firstIdx].sourcePts) {
        evaluated = transportMark(settings.marks[firstIdx], settings.track, sourcePts);
        res.keyframeIndex = firstIdx;
    } else if (sourcePts >= settings.marks[lastIdx].sourcePts) {
        evaluated = transportMark(settings.marks[lastIdx], settings.track, sourcePts);
        res.keyframeIndex = lastIdx;
    } else {
        std::size_t leftPos = 0;
        while (leftPos + 1 < validIndices.size() &&
               settings.marks[validIndices[leftPos + 1]].sourcePts <= sourcePts) {
            ++leftPos;
        }
        const std::size_t i0 = validIndices[leftPos];
        const std::size_t i1 = validIndices[leftPos + 1];
        const ObjectMarkKeyframe& k0 = settings.marks[i0];
        const ObjectMarkKeyframe& k1 = settings.marks[i1];

        const double spanSec =
            std::max(1e-6, (k1.sourcePts - k0.sourcePts).toSecondsDouble());
        const double alpha =
            std::clamp((sourcePts - k0.sourcePts).toSecondsDouble() / spanSec, 0.0, 1.0);

        ObjectMarkKeyframe fwd = transportMark(k0, settings.track, sourcePts);
        ObjectMarkKeyframe bwd = transportMark(k1, settings.track, sourcePts);
        const auto bFwd = computeObjectMarkBounds(fwd);
        const auto bBwd = computeObjectMarkBounds(bwd);

        if (bFwd.has_value() && bBwd.has_value()) {
            const Vec2 cFwd{bFwd->x + bFwd->width * 0.5f, bFwd->y + bFwd->height * 0.5f};
            const Vec2 cBwd{bBwd->x + bBwd->width * 0.5f, bBwd->y + bBwd->height * 0.5f};
            const Vec2 cBlend = lerpValue(cFwd, cBwd, alpha);

            evaluated = (alpha < 0.5) ? std::move(fwd) : std::move(bwd);
            const Vec2 cChosen = (alpha < 0.5) ? cFwd : cBwd;
            shiftMark(evaluated, Vec2{cBlend.x - cChosen.x, cBlend.y - cChosen.y});

            if (k0.box.has_value() && k1.box.has_value() && fwd.box.has_value() && bwd.box.has_value()) {
                const float bw = lerpValue(fwd.box->width, bwd.box->width, alpha);
                const float bh = lerpValue(fwd.box->height, bwd.box->height, alpha);
                evaluated.box = RectF{cBlend.x - bw * 0.5f, cBlend.y - bh * 0.5f, bw, bh};
            }
            res.keyframeIndex = (alpha < 0.5) ? i0 : i1;
        } else {
            evaluated = std::move(fwd);
            res.keyframeIndex = i0;
        }
    }

    // Clamp evaluated box/strokes that stay at least partially inside [0 .. 1]^2
    if (evaluated.box.has_value()) {
        const float r = std::clamp(evaluated.box->x + evaluated.box->width, 0.0f, 1.0f);
        const float b = std::clamp(evaluated.box->y + evaluated.box->height, 0.0f, 1.0f);
        const float l = std::clamp(evaluated.box->x, 0.0f, 1.0f);
        const float t = std::clamp(evaluated.box->y, 0.0f, 1.0f);
        if (r > l + 1e-4f && b > t + 1e-4f) {
            evaluated.box = RectF{l, t, r - l, b - t};
        } else {
            evaluated.box.reset();
        }
    }
    const auto boundsOpt = computeObjectMarkBounds(evaluated);
    if (!boundsOpt.has_value()) {
        return res;
    }

    res.valid = true;
    res.box = std::move(evaluated.box);
    res.strokes = std::move(evaluated.strokes);
    res.bounds = *boundsOpt;
    res.center = Vec2{boundsOpt->x + boundsOpt->width * 0.5f,
                      boundsOpt->y + boundsOpt->height * 0.5f};
    return res;
}

// ---- Video Face Retouch, Body Retouch & Makeup -------------------------------------------------

const std::vector<MakeupPresetSpec>& builtInMakeupPresets() {
    static const std::vector<MakeupPresetSpec> kPresets = {
        {"none",
         "None",
         VideoMakeupSettings{"none",
                             ColorRGBA{0.72f, 0.27f, 0.34f, 1.0f}, 0.0f,
                             ColorRGBA{0.84f, 0.46f, 0.44f, 1.0f}, 0.0f,
                             ColorRGBA{0.48f, 0.33f, 0.29f, 1.0f}, 0.0f,
                             ColorRGBA{0.23f, 0.17f, 0.14f, 1.0f}, 0.0f}},
        {"everyday",
         "Everyday Soft",
         VideoMakeupSettings{"everyday",
                             ColorRGBA{0.73f, 0.31f, 0.36f, 1.0f}, 0.24f,
                             ColorRGBA{0.85f, 0.50f, 0.48f, 1.0f}, 0.18f,
                             ColorRGBA{0.56f, 0.42f, 0.36f, 1.0f}, 0.14f,
                             ColorRGBA{0.26f, 0.19f, 0.15f, 1.0f}, 0.18f}},
        {"warm_glow",
         "Warm Glow",
         VideoMakeupSettings{"warm_glow",
                             ColorRGBA{0.75f, 0.34f, 0.29f, 1.0f}, 0.30f,
                             ColorRGBA{0.86f, 0.49f, 0.37f, 1.0f}, 0.26f,
                             ColorRGBA{0.55f, 0.37f, 0.27f, 1.0f}, 0.24f,
                             ColorRGBA{0.28f, 0.20f, 0.14f, 1.0f}, 0.22f}},
        {"fresh_rose",
         "Fresh Rose",
         VideoMakeupSettings{"fresh_rose",
                             ColorRGBA{0.72f, 0.24f, 0.36f, 1.0f}, 0.34f,
                             ColorRGBA{0.84f, 0.42f, 0.50f, 1.0f}, 0.24f,
                             ColorRGBA{0.54f, 0.39f, 0.41f, 1.0f}, 0.20f,
                             ColorRGBA{0.23f, 0.17f, 0.15f, 1.0f}, 0.26f}},
        {"soft_glam",
         "Soft Glam",
         VideoMakeupSettings{"soft_glam",
                             ColorRGBA{0.62f, 0.19f, 0.28f, 1.0f}, 0.42f,
                             ColorRGBA{0.79f, 0.41f, 0.41f, 1.0f}, 0.28f,
                             ColorRGBA{0.44f, 0.29f, 0.24f, 1.0f}, 0.34f,
                             ColorRGBA{0.19f, 0.14f, 0.12f, 1.0f}, 0.34f}},
    };
    return kPresets;
}

const MakeupPresetSpec* findMakeupPreset(std::string_view presetId) noexcept {
    for (const MakeupPresetSpec& p : builtInMakeupPresets()) {
        if (presetId == p.id) {
            return &p;
        }
    }
    return nullptr;
}

namespace {

void clampColorRgb01(ColorRGBA& c) noexcept {
    c.r = std::clamp(c.r, 0.0f, 1.0f);
    c.g = std::clamp(c.g, 0.0f, 1.0f);
    c.b = std::clamp(c.b, 0.0f, 1.0f);
    c.a = 1.0f;
}

} // namespace

void sanitizeVideoBeautySettings(VideoBeautySettings& settings) {
    settings.face.smooth = std::clamp(settings.face.smooth, 0.0f, 1.0f);
    settings.face.evenTone = std::clamp(settings.face.evenTone, 0.0f, 1.0f);
    settings.face.brighten = std::clamp(settings.face.brighten, 0.0f, 1.0f);
    settings.face.whitenTeeth = std::clamp(settings.face.whitenTeeth, 0.0f, 1.0f);
    settings.face.brightenEyes = std::clamp(settings.face.brightenEyes, 0.0f, 1.0f);
    settings.face.enlargeEyes = std::clamp(settings.face.enlargeEyes, 0.0f, 1.0f);
    settings.face.slimFace = std::clamp(settings.face.slimFace, 0.0f, 1.0f);
    settings.darkCircles = std::clamp(settings.darkCircles, 0.0f, 1.0f);
    settings.noseSize = std::clamp(settings.noseSize, -1.0f, 1.0f);

    clampColorRgb01(settings.makeup.lipstickColor);
    clampColorRgb01(settings.makeup.blushColor);
    clampColorRgb01(settings.makeup.eyeShadowColor);
    clampColorRgb01(settings.makeup.eyebrowColor);
    settings.makeup.lipstickStrength = std::clamp(settings.makeup.lipstickStrength, 0.0f, 1.0f);
    settings.makeup.blushStrength = std::clamp(settings.makeup.blushStrength, 0.0f, 1.0f);
    settings.makeup.eyeShadowStrength = std::clamp(settings.makeup.eyeShadowStrength, 0.0f, 1.0f);
    settings.makeup.eyebrowStrength = std::clamp(settings.makeup.eyebrowStrength, 0.0f, 1.0f);

    settings.body.slim = std::clamp(settings.body.slim, -1.0f, 1.0f);
    settings.body.waist = std::clamp(settings.body.waist, -1.0f, 1.0f);
    settings.body.legs = std::clamp(settings.body.legs, -1.0f, 1.0f);
    settings.body.shoulders = std::clamp(settings.body.shoulders, -1.0f, 1.0f);

    if (settings.targetFaceId < -1) {
        settings.targetFaceId = -1;
    }

    std::erase_if(settings.tracks, [](const TrackedFaceTrack& t) {
        return t.id < 0 || t.samples.empty();
    });
    if (settings.tracks.size() > VideoBeautySettings::kMaxFaces) {
        settings.tracks.resize(VideoBeautySettings::kMaxFaces);
    }
    for (TrackedFaceTrack& t : settings.tracks) {
        for (TrackedFaceSample& s : t.samples) {
            s.box.x = std::clamp(s.box.x, -0.5f, 1.5f);
            s.box.y = std::clamp(s.box.y, -0.5f, 1.5f);
            s.box.width = std::clamp(s.box.width, 0.01f, 2.0f);
            s.box.height = std::clamp(s.box.height, 0.01f, 2.0f);
            s.leftEye.x = std::clamp(s.leftEye.x, -0.5f, 1.5f);
            s.leftEye.y = std::clamp(s.leftEye.y, -0.5f, 1.5f);
            s.rightEye.x = std::clamp(s.rightEye.x, -0.5f, 1.5f);
            s.rightEye.y = std::clamp(s.rightEye.y, -0.5f, 1.5f);
            s.mouth.x = std::clamp(s.mouth.x, -0.5f, 1.5f);
            s.mouth.y = std::clamp(s.mouth.y, -0.5f, 1.5f);
            s.confidence = std::clamp(s.confidence, 0.0f, 1.0f);
        }
        std::stable_sort(t.samples.begin(),
                         t.samples.end(),
                         [](const TrackedFaceSample& a, const TrackedFaceSample& b) {
                             return a.sourcePts < b.sourcePts;
                         });
    }
    std::stable_sort(settings.tracks.begin(),
                     settings.tracks.end(),
                     [](const TrackedFaceTrack& a, const TrackedFaceTrack& b) {
                         return a.id < b.id;
                     });
}

std::vector<EvaluatedVideoFace> evaluateVideoFaces(const VideoBeautySettings& settings,
                                                   const RationalTime& sourcePts) {
    std::vector<EvaluatedVideoFace> out;
    if (settings.tracks.empty()) {
        return out;
    }

    const double qSec = sourcePts.toSecondsDouble();
    constexpr double kMaxEdgeHoldSec = 0.08;

    auto makeEvaluated = [](int id, const TrackedFaceSample& s) -> EvaluatedVideoFace {
        EvaluatedVideoFace ev;
        ev.id = id;
        ev.box = s.box;
        ev.leftEye = s.leftEye;
        ev.rightEye = s.rightEye;
        ev.mouth = s.mouth;
        ev.confidence = std::clamp(s.confidence, 0.0f, 1.0f);
        const float dx = s.rightEye.x - s.leftEye.x;
        const float dy = s.rightEye.y - s.leftEye.y;
        ev.headTiltRad = (std::abs(dx) > 1e-4f || std::abs(dy) > 1e-4f)
                             ? std::clamp(std::atan2(dy, dx), -0.75f, 0.75f)
                             : 0.0f;
        return ev;
    };

    for (const TrackedFaceTrack& track : settings.tracks) {
        if (settings.targetFaceId >= 0 && track.id != settings.targetFaceId) {
            continue;
        }
        if (track.samples.empty()) {
            continue;
        }
        const auto [sFirst, sLast] = sceneAt(track.samples, sourcePts);
        const auto begin = track.samples.begin() + static_cast<std::ptrdiff_t>(sFirst);
        const auto end = track.samples.begin() + static_cast<std::ptrdiff_t>(sLast);
        if (begin == end) {
            continue;
        }

        TrackedFaceSample interp;
        const auto upper = std::upper_bound(
            begin, end, sourcePts, [](const RationalTime& t, const TrackedFaceSample& s) {
                return t < s.sourcePts;
            });
        if (upper == begin) {
            const double dist = (begin->sourcePts - sourcePts).toSecondsDouble();
            if (dist > kMaxEdgeHoldSec) continue;
            interp = *begin;
            interp.confidence *= static_cast<float>(std::clamp(1.0 - dist / kMaxEdgeHoldSec, 0.0, 1.0));
        } else if (upper == end) {
            const auto prev = std::prev(end);
            const double dist = qSec - prev->sourcePts.toSecondsDouble();
            if (dist > kMaxEdgeHoldSec) continue;
            interp = *prev;
            interp.confidence *= static_cast<float>(std::clamp(1.0 - dist / kMaxEdgeHoldSec, 0.0, 1.0));
        } else {
            const TrackedFaceSample& a = *std::prev(upper);
            const TrackedFaceSample& b = *upper;
            const double span = (b.sourcePts - a.sourcePts).toSecondsDouble();
            const double t = (span > 1e-6) ? std::clamp((sourcePts - a.sourcePts).toSecondsDouble() / span, 0.0, 1.0) : 0.0;
            interp.sourcePts = sourcePts;
            interp.box = RectF{
                lerpValue(a.box.x, b.box.x, t),
                lerpValue(a.box.y, b.box.y, t),
                lerpValue(a.box.width, b.box.width, t),
                lerpValue(a.box.height, b.box.height, t),
            };
            interp.leftEye = lerpValue(a.leftEye, b.leftEye, t);
            interp.rightEye = lerpValue(a.rightEye, b.rightEye, t);
            interp.mouth = lerpValue(a.mouth, b.mouth, t);
            interp.confidence = lerpValue(a.confidence, b.confidence, t);
        }

        if (interp.confidence <= 0.005f) {
            continue;
        }
        out.push_back(makeEvaluated(track.id, interp));
    }

    // Prioritize highest confidence * largest face when capping at `kMaxGpuFaces`
    std::stable_sort(out.begin(), out.end(), [](const EvaluatedVideoFace& a, const EvaluatedVideoFace& b) {
        return (a.box.height * a.confidence) > (b.box.height * b.confidence);
    });
    if (out.size() > VideoBeautySettings::kMaxGpuFaces) {
        out.resize(VideoBeautySettings::kMaxGpuFaces);
    }
    return out;
}

// ---- GPU Relighting ----------------------------------------------------------------------------

void sanitizeVideoRelightSettings(VideoRelightSettings& settings) {
    auto clampPos = [](Vec2 p) noexcept {
        return Vec2{std::clamp(p.x, -0.5f, 1.5f), std::clamp(p.y, -0.5f, 1.5f)};
    };
    settings.position.setStaticValue(clampPos(settings.position.staticValue()));
    if (settings.position.isAnimated()) {
        std::vector<Keyframe<Vec2>> kfs = settings.position.keyframes();
        for (auto& kf : kfs) {
            kf.value = clampPos(kf.value);
        }
        settings.position.setKeyframes(std::move(kfs));
    }

    settings.strength.setStaticValue(std::clamp(settings.strength.staticValue(), 0.0f, 1.0f));
    if (settings.strength.isAnimated()) {
        std::vector<Keyframe<float>> kfs = settings.strength.keyframes();
        for (auto& kf : kfs) {
            kf.value = std::clamp(kf.value, 0.0f, 1.0f);
        }
        settings.strength.setKeyframes(std::move(kfs));
    }

    clampColorRgb01(settings.color);
    settings.size = std::clamp(settings.size, 0.05f, 2.0f);
    settings.softness = std::clamp(settings.softness, 0.0f, 1.0f);
    settings.ambient = std::clamp(settings.ambient, 0.0f, 1.5f);
    settings.subjectBoost = std::clamp(settings.subjectBoost, 0.0f, 1.0f);
}

} // namespace cutpro::core
