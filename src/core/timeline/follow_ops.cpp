#include <cutpro/core/timeline/follow_ops.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

struct Pose {
    RationalTime time{0, kRate30}; // Clip time
    double seconds = 0.0;
    float x = 0.0f;
    float y = 0.0f;
    float logScale = 0.0f;
    float rotation = 0.0f;
};

// Takes out the trembling of the tracker with a weighted average over the neighbours
[[nodiscard]] std::vector<Pose> smoothed(const std::vector<Pose>& in, float smoothness) {
    const double sigma = 0.35 * std::clamp(smoothness, 0.0f, 1.0f);
    if (sigma < 0.01 || in.size() < 3) {
        return in;
    }
    std::vector<Pose> out = in;
    for (std::size_t i = 0; i < in.size(); ++i) {
        // The window gets narrower towards the ends so the path keeps its ends
        const double room = std::min(in[i].seconds - in.front().seconds, in.back().seconds - in[i].seconds);
        const double reach = std::min(3.0 * sigma, room) + 1e-9;
        double w = 0.0;
        double x = 0.0;
        double y = 0.0;
        double s = 0.0;
        double r = 0.0;
        const auto add = [&](const Pose& p) {
            const double d = p.seconds - in[i].seconds;
            if (std::abs(d) > reach) {
                return false;
            }
            const double k = std::exp(-0.5 * d * d / (sigma * sigma));
            w += k;
            x += k * p.x;
            y += k * p.y;
            s += k * p.logScale;
            r += k * p.rotation;
            return true;
        };
        for (std::size_t j = i; j < in.size() && add(in[j]); ++j) {
        }
        for (std::size_t j = i; j > 0 && add(in[j - 1]); --j) {
        }
        out[i].x = static_cast<float>(x / w);
        out[i].y = static_cast<float>(y / w);
        out[i].logScale = static_cast<float>(s / w);
        out[i].rotation = static_cast<float>(r / w);
    }
    return out;
}

// Keeps only the points that a straight line between the kept ones would miss by more than
// `tolerance`, so the curve stays easy to edit by hand
template <typename Value>
[[nodiscard]] AnimatableProperty<float> channel(const std::vector<Pose>& poses, float rest, float tolerance, Value value) {
    std::vector<char> keep(poses.size(), 0);
    keep.front() = 1;
    keep.back() = 1;
    std::vector<std::pair<std::size_t, std::size_t>> open{{0, poses.size() - 1}};
    while (!open.empty()) {
        const auto [a, b] = open.back();
        open.pop_back();
        const double span = poses[b].seconds - poses[a].seconds;
        double worst = tolerance;
        std::size_t at = 0;
        for (std::size_t i = a + 1; i < b; ++i) {
            const double t = span > 0.0 ? (poses[i].seconds - poses[a].seconds) / span : 0.0;
            const double line = value(poses[a]) + (value(poses[b]) - value(poses[a])) * t;
            const double miss = std::abs(value(poses[i]) - line);
            if (miss > worst) {
                worst = miss;
                at = i;
            }
        }
        if (at != 0) {
            keep[at] = 1;
            open.emplace_back(a, at);
            open.emplace_back(at, b);
        }
    }
    AnimatableProperty<float> out{rest};
    std::vector<Keyframe<float>> frames;
    for (std::size_t i = 0; i < poses.size(); ++i) {
        if (keep[i] != 0) {
            frames.push_back(Keyframe<float>{poses[i].time, static_cast<float>(value(poses[i])), InterpolationMode::Linear});
        }
    }
    out.setKeyframes(std::move(frames));
    return out;
}

} // namespace

std::vector<TrackedPoint> trackedPointsOnCanvas(const Clip& videoClip,
                                                std::span<const SimilarityDelta2D> samples,
                                                Vec2 pivotStored,
                                                const VideoStreamInfo& video,
                                                Vec2 canvasSize,
                                                CanvasFitMode mode) {
    std::vector<TrackedPoint> out;
    out.reserve(samples.size());
    for (const SimilarityDelta2D& s : samples) {
        if (s.occluded) {
            continue;
        }
        const ClipPlacement placement =
            evaluatePlacement(videoClip, s.clipLocalTime, uprightSize(video), canvasSize, mode);
        const Vec2 stored{pivotStored.x + s.translationNorm.x, pivotStored.y + s.translationNorm.y};
        const Vec2 upright = storedToUpright(stored, video.rotationDegrees);
        const float turn = placement.flipHorizontal != placement.flipVertical ? -s.rotationDegrees : s.rotationDegrees;
        out.push_back(TrackedPoint{
            videoClip.timelineStart + s.clipLocalTime,
            pictureToCanvas(placement, canvasSize, upright),
            std::max(0.02f, s.scale) * placement.base.y * std::max(0.001f, std::abs(placement.scale.y)),
            turn + placement.rotationDegrees,
        });
    }
    std::sort(out.begin(), out.end(), [](const TrackedPoint& a, const TrackedPoint& b) { return a.timelineTime < b.timelineTime; });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const TrackedPoint& a, const TrackedPoint& b) { return a.timelineTime == b.timelineTime; }),
              out.end());
    return out;
}

Result<std::size_t> followObject(Clip& clip,
                                 const ClipId& videoClipId,
                                 std::vector<TrackedPoint> points,
                                 const RationalTime& referenceTime,
                                 Vec2 canvasSize,
                                 const FollowOptions& options) {
    if (std::holds_alternative<AdjustmentLayerSource>(clip.source)) {
        return Err(ErrorCode::InvalidArgument, "An adjustment layer cannot follow an object");
    }
    const Rational rate = clip.duration.rate();
    std::erase_if(points, [&](const TrackedPoint& p) {
        return p.timelineTime < clip.timelineStart || p.timelineTime > clip.timelineRange().end();
    });
    if (points.empty()) {
        return Err(ErrorCode::InvalidState, "The object is not visible while this clip is on screen");
    }

    std::vector<Pose> poses;
    poses.reserve(points.size());
    for (const TrackedPoint& p : points) {
        const RationalTime local = (p.timelineTime - clip.timelineStart).rescaledTo(rate);
        if (poses.empty() || poses.back().time < local) {
            poses.push_back(Pose{local, local.toSecondsDouble(), p.canvas.x, p.canvas.y, std::log(p.scale), p.rotationDegrees});
        }
    }
    poses = smoothed(poses, options.smoothness);

    const RationalTime zero{0, rate};
    const RationalTime reference = std::clamp((referenceTime - clip.timelineStart).rescaledTo(rate), zero, clip.duration);
    const double refSeconds = reference.toSecondsDouble();
    const Pose ref = *std::min_element(poses.begin(), poses.end(), [&](const Pose& a, const Pose& b) {
        return std::abs(a.seconds - refSeconds) < std::abs(b.seconds - refSeconds);
    });

    const Vec2 restPosition = clip.transform.evaluatePosition(reference);
    const Vec2 restScale = clip.transform.evaluateScale(reference);
    const float restRotation = clip.transform.rotationDegrees.evaluate(reference);
    const Vec2 distance = options.centerOnObject ? Vec2{} : Vec2{restPosition.x + 0.5f - ref.x, restPosition.y + 0.5f - ref.y};
    const float aspect = canvasSize.y > 0.0f ? canvasSize.x / canvasSize.y : 16.0f / 9.0f;

    // The clip keeps its place next to the object, also when that comes closer or turns
    for (Pose& p : poses) {
        const float grow = options.size ? std::clamp(std::exp(p.logScale - ref.logScale), 0.05f, 20.0f) : 1.0f;
        const float turn = options.rotation ? p.rotation - ref.rotation : 0.0f;
        const float rad = turn * (std::numbers::pi_v<float> / 180.0f);
        const float dx = distance.x * grow;
        const float dy = distance.y * grow;
        p.x += dx * std::cos(rad) - dy * std::sin(rad) / aspect - 0.5f;
        p.y += dx * aspect * std::sin(rad) + dy * std::cos(rad) - 0.5f;
        p.logScale = grow;
        p.rotation = restRotation + turn;
    }

    Transform2D& t = clip.transform;
    t.position = AnimatableProperty<Vec2>{restPosition};
    t.positionX = channel(poses, restPosition.x, 0.0006f, [](const Pose& p) { return p.x; });
    t.positionY = channel(poses, restPosition.y, 0.0006f, [](const Pose& p) { return p.y; });
    if (options.size) {
        t.scale = AnimatableProperty<Vec2>{restScale};
        t.scaleX = channel(poses, restScale.x, 0.004f * restScale.x, [&](const Pose& p) { return p.logScale * restScale.x; });
        t.scaleY = channel(poses, restScale.y, 0.004f * restScale.y, [&](const Pose& p) { return p.logScale * restScale.y; });
    }
    if (options.rotation) {
        t.rotationDegrees = channel(poses, restRotation, 0.15f, [](const Pose& p) { return p.rotation; });
    }
    clip.follow = ObjectFollow{videoClipId, options.size, options.rotation};
    return t.positionX.keyframeCount() + t.positionY.keyframeCount();
}

void stopFollowing(Clip& clip, const RationalTime& clipLocalTime) {
    if (!clip.follow.has_value()) {
        return;
    }
    Transform2D& t = clip.transform;
    const Vec2 position = t.evaluatePosition(clipLocalTime);
    t.position = AnimatableProperty<Vec2>{position};
    t.positionX = AnimatableProperty<float>{position.x};
    t.positionY = AnimatableProperty<float>{position.y};
    if (clip.follow->size) {
        const Vec2 scale = t.evaluateScale(clipLocalTime);
        t.scale = AnimatableProperty<Vec2>{scale};
        t.scaleX = AnimatableProperty<float>{scale.x};
        t.scaleY = AnimatableProperty<float>{scale.y};
    }
    if (clip.follow->rotation) {
        t.rotationDegrees = AnimatableProperty<float>{t.rotationDegrees.evaluate(clipLocalTime)};
    }
    clip.follow.reset();
}

} // namespace cutpro::core
