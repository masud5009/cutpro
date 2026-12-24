#include <cutpro/core/timeline/preview_detail.h>

#include <cutpro/core/model/clip_placement.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <variant>

namespace cutpro::core {

namespace {

constexpr float kTolerance = 1.1f; // Hardly visible, and nearly the same size is a common case

[[nodiscard]] float largest(const AnimatableProperty<float>& value) {
    float most = std::abs(value.staticValue());
    for (const Keyframe<float>& key : value.keyframes()) {
        most = std::max(most, std::abs(key.value));
    }
    return most;
}

// The largest zoom of the clip at any time
[[nodiscard]] float largestZoom(const Clip& clip) {
    const Transform2D& transform = clip.transform;
    const auto side = [](const Vec2& v) { return std::max(std::abs(v.x), std::abs(v.y)); };
    float zoom = side(transform.scale.staticValue());
    for (const Keyframe<Vec2>& key : transform.scale.keyframes()) {
        zoom = std::max(zoom, side(key.value));
    }
    if (transform.scaleX.isAnimated()) {
        zoom = std::max(zoom, largest(transform.scaleX));
    }
    if (transform.scaleY.isAnimated()) {
        zoom = std::max(zoom, largest(transform.scaleY));
    }
    if (clip.reframe.active()) {
        zoom *= clip.reframe.keepSize ? ReframeSettings::kMaxZoom : std::max(1.0f, clip.reframe.zoom);
    }
    return zoom;
}

void collect(const SequenceSnapshot& sequence, float outerZoom, std::unordered_map<AssetId, int>& out,
             std::unordered_set<SequenceId>& open) {
    if (!open.insert(sequence.id()).second) {
        return;
    }
    const auto canvasW = static_cast<float>(sequence.width());
    const auto canvasH = static_cast<float>(sequence.height());
    for (const TrackSnapshot& track : sequence.tracks()) {
        for (const Clip& clip : track.clips()) {
            const float zoom = largestZoom(clip) * outerZoom;
            if (const auto* nested = std::get_if<SequenceClipSource>(&clip.source)) {
                if (const auto inner = sequence.findNestedSequence(nested->sequenceId)) {
                    collect(*inner, std::max(1.0f, zoom), out, open);
                }
                continue;
            }
            const auto* media = std::get_if<MediaClipSource>(&clip.source);
            const MediaAsset* asset = media != nullptr ? sequence.findAsset(media->assetId) : nullptr;
            if (asset == nullptr || asset->kind == MediaKind::Image || !asset->video.has_value()) {
                continue;
            }
            const Vec2 size = uprightSize(*asset->video);
            int shrink = 1;
            if (size.x >= 1.0f && size.y >= 1.0f) {
                const float toWidth = canvasW / size.x;
                const float toHeight = canvasH / size.y;
                const bool fills = clip.reframe.active() || sequence.defaultScalingMode() == CanvasFitMode::Fill;
                const float shown = (fills ? std::max(toWidth, toHeight) : std::min(toWidth, toHeight)) * zoom;
                shrink = shown <= 0.25f * kTolerance ? 4 : shown <= 0.5f * kTolerance ? 2 : 1;
            }
            const auto [it, added] = out.emplace(asset->id, shrink);
            if (!added) {
                it->second = std::min(it->second, shrink);
            }
        }
    }
    open.erase(sequence.id());
}

} // namespace

std::unordered_map<AssetId, int> previewShrinks(const SequenceSnapshot& sequence) {
    std::unordered_map<AssetId, int> out;
    std::unordered_set<SequenceId> open;
    collect(sequence, 1.0f, out, open);
    std::erase_if(out, [](const auto& entry) { return entry.second <= 1; });
    return out;
}

} // namespace cutpro::core
