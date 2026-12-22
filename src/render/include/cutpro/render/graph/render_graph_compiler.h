#pragma once

#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_types.h>

#include <functional>
#include <memory>

namespace cutpro::render {

using FrameLookupCallback = std::function<std::shared_ptr<const media::VideoFrame>(
    const core::MediaAsset& asset,
    const core::RationalTime& sourcePts)>;

// Evaluates an immutable `SequenceSnapshot` at `timelineTime` into a GPU `RenderFrameDescriptor`,
// resolving `AnimatableProperty<T>` keyframes (`Transform2D`, `CropSettings`, clip & track `opacity`)
// and `TimeRemap` clip-to-source timestamps off the UI thread.
class RenderGraphCompiler {
public:
    [[nodiscard]] static RenderFrameDescriptor compile(
        const core::SequenceSnapshot& snapshot,
        const core::RationalTime& timelineTime,
        PreviewScale previewScale,
        const FrameLookupCallback& frameLookup,
        core::ColorRGBA clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f});
};

} // namespace cutpro::render
