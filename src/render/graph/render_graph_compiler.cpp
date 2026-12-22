#include <cutpro/render/graph/render_graph_compiler.h>

#include <algorithm>
#include <variant>

namespace cutpro::render {

namespace {

void appendSequenceLayers(const core::SequenceSnapshot& seq,
                          const core::RationalTime& seqTime,
                          float inheritedOpacity,
                          const FrameLookupCallback& frameLookup,
                          std::vector<LayerRenderItem>& outLayers,
                          int depth) {
    if (depth > 8 || inheritedOpacity <= 0.0f) {
        return;
    }

    for (const core::TrackSnapshot& track : seq.tracks()) {
        if (track.type() == core::TrackType::Audio || !track.visible() || track.muted()) {
            continue;
        }

        const core::Clip* clip = track.clipAt(seqTime);
        if (clip == nullptr || !clip->enabled) {
            continue;
        }

        const core::RationalTime clipLocalTime = seqTime - clip->timelineStart;
        const float trackOpacity = std::clamp(track.opacity().evaluate(seqTime), 0.0f, 1.0f);
        const float clipOpacity = std::clamp(clip->opacity.evaluate(clipLocalTime), 0.0f, 1.0f);
        const float effectiveOpacity = inheritedOpacity * trackOpacity * clipOpacity;
        if (effectiveOpacity <= 0.0f) {
            continue;
        }

        const EvaluatedTransform2D evalTransform =
            EvaluatedTransform2D::evaluateAt(clip->transform, clipLocalTime);

        if (const auto* solidSrc = std::get_if<core::SolidColorSource>(&clip->source)) {
            LayerRenderItem item;
            item.solidColor = solidSrc->color;
            item.transform = evalTransform;
            item.fitMode = SpatialFitMode::Stretch;
            item.opacity = effectiveOpacity;
            item.blendMode = clip->blendMode;
            outLayers.push_back(std::move(item));
        } else if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip->source)) {
            if (!frameLookup) {
                continue;
            }
            const core::MediaAsset* asset = seq.findAsset(mediaSrc->assetId);
            if (asset == nullptr) {
                continue;
            }
            const core::RationalTime sourcePts = clip->mapToSourceTime(clipLocalTime);
            auto decodedFrame = frameLookup(*asset, sourcePts);
            if (!decodedFrame) {
                continue;
            }
            LayerRenderItem item;
            item.videoFrame = std::move(decodedFrame);
            item.transform = evalTransform;
            item.fitMode = SpatialFitMode::Fit;
            item.opacity = effectiveOpacity;
            item.sourceRotationDegrees =
                asset->video.has_value() ? asset->video->rotationDegrees : 0;
            item.blendMode = clip->blendMode;
            outLayers.push_back(std::move(item));
        } else if (const auto* nestedSrc = std::get_if<core::SequenceClipSource>(&clip->source)) {
            const auto nestedSnap = seq.findNestedSequence(nestedSrc->sequenceId);
            if (nestedSnap) {
                const core::RationalTime nestedTime = clip->mapToSourceTime(clipLocalTime);
                appendSequenceLayers(*nestedSnap,
                                     nestedTime,
                                     effectiveOpacity,
                                     frameLookup,
                                     outLayers,
                                     depth + 1);
            }
        }
    }
}

} // namespace

RenderFrameDescriptor RenderGraphCompiler::compile(const core::SequenceSnapshot& snapshot,
                                                   const core::RationalTime& timelineTime,
                                                   PreviewScale previewScale,
                                                   const FrameLookupCallback& frameLookup,
                                                   core::ColorRGBA clearColor) {
    const auto [targetW, targetH] =
        computePreviewTargetSize(snapshot.width(), snapshot.height(), previewScale);

    RenderFrameDescriptor desc;
    desc.targetWidth = targetW;
    desc.targetHeight = targetH;
    desc.clearColor = clearColor;
    desc.outputColorSpace = snapshot.colorSpace();

    appendSequenceLayers(snapshot, timelineTime, 1.0f, frameLookup, desc.layers, 0);
    return desc;
}

} // namespace cutpro::render
