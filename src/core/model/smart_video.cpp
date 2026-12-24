#include <cutpro/core/model/smart_video.h>

#include <algorithm>
#include <cmath>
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

} // namespace cutpro::core
