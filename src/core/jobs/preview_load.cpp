#include <cutpro/core/jobs/preview_load.h>

#include <algorithm>
#include <set>
#include <variant>

namespace cutpro::core {

namespace {

constexpr double kFullHdPixels = 1920.0 * 1088.0;
constexpr std::uint32_t kProxySide = 540; // The shorter one
constexpr int kMaxDepth = 8;

[[nodiscard]] double pixelsOf(const VideoStreamInfo& video) noexcept {
    return static_cast<double>(video.width) * static_cast<double>(video.height);
}

[[nodiscard]] bool isTenBit(const VideoStreamInfo& video) noexcept {
    const std::string& format = video.pixelFormat;
    return format.find("p10") != std::string::npos || format.find("p12") != std::string::npos ||
           format.find("p010") != std::string::npos || format.find("p16") != std::string::npos;
}

// Milliseconds for one frame, roughly, on a laptop with an integrated graphics chip
[[nodiscard]] double clipCost(const SequenceSnapshot& sequence, const Clip& clip, const RationalTime& at,
                              bool useProxies, int depth);

[[nodiscard]] double frameCost(const SequenceSnapshot& sequence, const RationalTime& at, bool useProxies, int depth) {
    double cost = 2.0;
    for (const SequenceSnapshot::ActiveClipRef& ref : sequence.clipsAt(at)) {
        if (ref.track->type() != TrackType::Audio && ref.track->visible() && ref.clip->enabled) {
            cost += clipCost(sequence, *ref.clip, at, useProxies, depth);
        }
    }
    return cost;
}

double clipCost(const SequenceSnapshot& sequence, const Clip& clip, const RationalTime& at, bool useProxies, int depth) {
    double cost = 1.0;
    if (const auto* media = std::get_if<MediaClipSource>(&clip.source)) {
        const MediaAsset* asset = sequence.findAsset(media->assetId);
        if (asset != nullptr && asset->video.has_value() && asset->kind != MediaKind::Image) {
            const bool small = useProxies && asset->proxy.status == ProxyStatus::Ready;
            const double size = small ? 0.25 : pixelsOf(*asset->video) / kFullHdPixels;
            double decode = 5.0 * size * (!small && isTenBit(*asset->video) ? 1.6 : 1.0);
            if (clip.cleanup.active()) {
                decode += clip.cleanup.noiseReduction > 0.0f ? 9.0 * std::min(1.0, size) : 1.0;
            }
            if (clip.timeRemap.frameBlend != FrameBlendMode::Nearest) {
                decode += 4.0 * std::min(1.0, size);
            }
            cost += decode;
        }
    } else if (const auto* nested = std::get_if<SequenceClipSource>(&clip.source)) {
        if (const auto inner = sequence.findNestedSequence(nested->sequenceId); inner && depth < kMaxDepth) {
            cost += frameCost(*inner, clip.mapToSourceTime(at - clip.timelineStart), useProxies, depth + 1);
        }
    }
    cost += 1.5 * static_cast<double>(clip.effects.size());
    cost += clip.backgroundRemoval.enabled ? 3.0 : 0.0;
    cost += clip.objectRemoval.active() ? 2.5 : 0.0;
    cost += clip.beauty.active() ? 1.5 : 0.0;
    cost += clip.relight.active() ? 0.5 : 0.0;
    cost += clip.masks.empty() ? 0.0 : 2.0;
    return cost;
}

} // namespace

bool isHeavyVideo(const VideoStreamInfo& video, bool smallComputer) noexcept {
    const double size = pixelsOf(video) / kFullHdPixels;
    if (size > 1.05) {
        return true;
    }
    const double fps = video.nominalFps.den > 0 ? video.nominalFps.toDouble() : 30.0;
    const bool fast = fps > 35.0;
    if (size < 0.9) {
        return false;
    }
    return smallComputer ? fast || isTenBit(video) : fast && isTenBit(video);
}

bool wantsProxy(const MediaAsset& asset, ProxyMode mode, bool smallComputer) noexcept {
    if (mode == ProxyMode::Off || asset.kind == MediaKind::Image || !asset.video.has_value() || asset.filePath.empty() ||
        std::min(asset.video->width, asset.video->height) <= kProxySide) {
        return false;
    }
    return mode == ProxyMode::All || isHeavyVideo(*asset.video, smallComputer);
}

std::vector<FrameSpan> heavySpans(const SequenceSnapshot& sequence, bool useProxies) {
    const Rational fps = sequence.frameRate();
    const std::int64_t end = sequence.totalDuration().toFrameIndex(fps, RoundingMode::Ceil);
    if (fps.num <= 0 || end <= 0) {
        return {};
    }
    // What is shown only changes where a clip begins or ends
    std::set<std::int64_t> cuts{0, end};
    for (const TrackSnapshot& track : sequence.tracks()) {
        if (track.type() == TrackType::Audio) {
            continue;
        }
        for (const Clip& clip : track.clips()) {
            for (const RationalTime& at : {clip.timelineStart, clip.timelineRange().end()}) {
                cuts.insert(std::clamp<std::int64_t>(at.toFrameIndex(fps, RoundingMode::Nearest), 0, end));
            }
        }
    }
    const double limit = 800.0 / std::max(1.0, fps.toDouble());
    std::vector<FrameSpan> out;
    for (auto it = cuts.begin(), next = std::next(it); next != cuts.end(); ++it, ++next) {
        const RationalTime middle{*it * 2 + (*next - *it), Rational{fps.num * 2, fps.den}};
        if (frameCost(sequence, middle, useProxies, 0) <= limit) {
            continue;
        }
        if (!out.empty() && out.back().end() == *it) {
            out.back().count += *next - *it;
        } else {
            out.push_back({*it, *next - *it});
        }
    }
    return out;
}

} // namespace cutpro::core
