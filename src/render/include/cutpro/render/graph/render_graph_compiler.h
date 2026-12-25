#pragma once

#include <cutpro/core/timeline/sequence_snapshot.h>
#include <cutpro/render/graph/render_types.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace cutpro::render {

// Fast is only requested by live preview. Offline renders always default to Full.
enum class PreviewEffects { Full, Fast };

using FrameLookupCallback = std::function<std::shared_ptr<const media::VideoFrame>(
    const core::MediaAsset& asset,
    const core::RationalTime& sourcePts)>;

using DirectionalFrameLookupCallback = std::function<std::shared_ptr<const media::VideoFrame>(
    const core::MediaAsset& asset,
    const core::RationalTime& sourcePts,
    bool reversePlaybackHint)>;

using MatteLookupCallback = std::function<std::shared_ptr<const R8MattePlane>(
    const core::Clip& clip,
    const core::MediaAsset& asset,
    const core::RationalTime& sourcePts)>;

using ClipFramePatchCallback = std::function<std::shared_ptr<const media::VideoFrame>(
    const core::Clip& clip,
    const core::MediaAsset& asset,
    std::shared_ptr<const media::VideoFrame> frame)>;

// Evaluates an immutable `SequenceSnapshot` at `timelineTime` into a GPU `RenderFrameDescriptor`,
// resolving `AnimatableProperty<T>` keyframes, `TimeRemap` clip-to-source timestamps,
// `TextClipSource` (`TextAnimationEvaluator` + `TextRasterizer`), `StickerClipSource`
// (`StickerCache`), and optional `R8` AI background-removal alpha mattes off the UI thread.
class RenderGraphCompiler {
public:
    [[nodiscard]] static RenderFrameDescriptor compile(
        const core::SequenceSnapshot& snapshot,
        const core::RationalTime& timelineTime,
        PreviewScale previewScale,
        const FrameLookupCallback& frameLookup,
        core::ColorRGBA clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f});

    [[nodiscard]] static RenderFrameDescriptor compileWithHints(
        const core::SequenceSnapshot& snapshot,
        const core::RationalTime& timelineTime,
        PreviewScale previewScale,
        const DirectionalFrameLookupCallback& frameLookup,
        core::ColorRGBA clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
        const MatteLookupCallback& matteLookup = {},
        const ClipFramePatchCallback& clipFramePatch = {},
        PreviewEffects effects = PreviewEffects::Full);

    [[nodiscard]] static RenderFrameDescriptor compileForTargetSize(
        const core::SequenceSnapshot& snapshot,
        const core::RationalTime& timelineTime,
        std::uint32_t targetWidth,
        std::uint32_t targetHeight,
        const FrameLookupCallback& frameLookup,
        core::ColorRGBA clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f});

    [[nodiscard]] static RenderFrameDescriptor compileForTargetSizeWithHints(
        const core::SequenceSnapshot& snapshot,
        const core::RationalTime& timelineTime,
        std::uint32_t targetWidth,
        std::uint32_t targetHeight,
        const DirectionalFrameLookupCallback& frameLookup,
        core::ColorRGBA clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f},
        const MatteLookupCallback& matteLookup = {},
        const ClipFramePatchCallback& clipFramePatch = {},
        PreviewEffects effects = PreviewEffects::Full);
};

} // namespace cutpro::render
