#include <cutpro/render/graph/render_graph_compiler.h>

#include <cutpro/core/math/text_animation_evaluator.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <algorithm>
#include <filesystem>
#include <variant>

namespace cutpro::render {

namespace {

void appendSequenceLayers(const core::SequenceSnapshot& seq,
                          const core::RationalTime& seqTime,
                          std::uint32_t targetWidth,
                          std::uint32_t targetHeight,
                          float inheritedOpacity,
                          const DirectionalFrameLookupCallback& frameLookup,
                          const MatteLookupCallback& matteLookup,
                          std::vector<LayerRenderItem>& outLayers,
                          int depth);

void compileSingleClipLayers(const core::SequenceSnapshot& seq,
                             const core::Clip& clip,
                             const core::RationalTime& timelineTime,
                             std::uint32_t targetWidth,
                             std::uint32_t targetHeight,
                             float effectiveTrackAndInheritedOpacity,
                             const DirectionalFrameLookupCallback& frameLookup,
                             const MatteLookupCallback& matteLookup,
                             std::vector<LayerRenderItem>& outLayers,
                             int depth,
                             bool allowHandleTime) {
    if (!clip.enabled || effectiveTrackAndInheritedOpacity <= 0.0f) {
        return;
    }

    const core::RationalTime rawLocalTime = timelineTime - clip.timelineStart;
    // Clamp local time into `[0, clip.duration]` for clip-local keyframes & text animations
    const core::RationalTime zeroLocal{0, clip.duration.rate()};
    const core::RationalTime clampedLocalTime =
        (rawLocalTime < zeroLocal) ? zeroLocal
                                   : ((rawLocalTime > clip.duration) ? clip.duration : rawLocalTime);

    const float clipOpacity = std::clamp(clip.opacity.evaluate(clampedLocalTime), 0.0f, 1.0f);
    const float effectiveOpacity = effectiveTrackAndInheritedOpacity * clipOpacity;
    if (effectiveOpacity <= 0.0f) {
        return;
    }

    const EvaluatedTransform2D evalTransform =
        EvaluatedTransform2D::evaluateAt(clip.transform, clampedLocalTime);

    std::optional<FilterRenderParams> evalFilter;
    if (const auto optF =
            core::FilterPresetCatalog::evaluateClipFilter(clip, clampedLocalTime);
        optF.has_value() && optF->enabled && optF->intensity > 0.0001f) {
        evalFilter = FilterRenderParams{optF->look, optF->intensity};
    }

    if (const auto* solidSrc = std::get_if<core::SolidColorSource>(&clip.source)) {
        LayerRenderItem item;
        item.solidColor = solidSrc->color;
        item.filter = evalFilter;
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::Stretch;
        item.opacity = effectiveOpacity;
        item.blendMode = clip.blendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* mediaSrc = std::get_if<core::MediaClipSource>(&clip.source)) {
        const core::PlaceholderSlot* unfilledSlot = seq.findUnfilledSlotForClip(clip.id);
        const core::MediaAsset* asset = seq.findAsset(mediaSrc->assetId);
        const bool isMarkedPlaceholderAsset =
            (asset != nullptr && asset->filePath.empty() &&
             (seq.templateManifest().isTemplate ||
              asset->id.value().starts_with("placeholder_")));
        const bool isUnfilledPlaceholder = (unfilledSlot != nullptr) || isMarkedPlaceholderAsset;

        if (isUnfilledPlaceholder) {
            const std::string slotLabel =
                (unfilledSlot != nullptr && !unfilledSlot->label.empty()) ? unfilledSlot->label
                                                                          : clip.name;
            const std::string slotHint = (unfilledSlot != nullptr) ? unfilledSlot->hint : "";
            auto slateFrame = sharedTextRasterizer().rasterizePlaceholderSlate(
                slotLabel, slotHint, targetWidth, targetHeight);
            if (!slateFrame) {
                return;
            }
            LayerRenderItem item;
            item.rgbaFrame = std::move(slateFrame);
            item.filter = evalFilter;
            item.transform = evalTransform;
            item.fitMode = SpatialFitMode::Stretch;
            item.opacity = effectiveOpacity;
            item.blendMode = clip.blendMode;
            outLayers.push_back(std::move(item));
            return;
        }

        if (!frameLookup || asset == nullptr) {
            return;
        }
        const core::RationalTime sourcePts =
            allowHandleTime
                ? core::TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
                      clip, timelineTime, asset->duration)
                : clip.mapToSourceTime(clampedLocalTime);
        const bool reverseHint = !clip.timeRemap.isFreezeFrame() && clip.timeRemap.reverse;
        auto decodedFrame = frameLookup(*asset, sourcePts, reverseHint);
        if (!decodedFrame) {
            return;
        }
        LayerRenderItem item;
        item.videoFrame = std::move(decodedFrame);
        if (clip.backgroundRemoval.enabled && matteLookup) {
            if (auto matte = matteLookup(clip, *asset, sourcePts);
                matte != nullptr && matte->byteSize() > 0) {
                item.alphaMatte = std::move(matte);
                item.matteParams = MatteRenderParams{
                    clip.backgroundRemoval.feather,
                    clip.backgroundRemoval.edgeExpand,
                    clip.backgroundRemoval.invert,
                };
            }
        }
        item.filter = evalFilter;
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::Fit;
        item.opacity = effectiveOpacity;
        item.sourceRotationDegrees =
            asset->video.has_value() ? asset->video->rotationDegrees : 0;
        item.blendMode = clip.blendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* textSrc = std::get_if<core::TextClipSource>(&clip.source)) {
        const core::EvaluatedTextAnimation anim =
            core::TextAnimationEvaluator::evaluate(*textSrc, clampedLocalTime, clip.duration);
        const float finalOpacity =
            std::clamp(effectiveOpacity * anim.opacityMultiplier, 0.0f, 1.0f);
        if (finalOpacity <= 0.0f || anim.visibleCharRatio <= 0.0f) {
            return;
        }

        auto rasterized = sharedTextRasterizer().rasterize(
            *textSrc, anim.visibleCharRatio, targetWidth, targetHeight, clampedLocalTime);
        if (!rasterized) {
            return;
        }

        EvaluatedTransform2D animXf = evalTransform;
        animXf.position.x += anim.offsetX;
        animXf.position.y += anim.offsetY;
        animXf.scale.x *= anim.scaleMultiplier;
        animXf.scale.y *= anim.scaleMultiplier;
        animXf.rotationDegrees += anim.rotationDeltaDeg;

        LayerRenderItem item;
        item.rgbaFrame = std::move(rasterized);
        item.filter = evalFilter;
        item.transform = animXf;
        item.fitMode = SpatialFitMode::NaturalOverlay;
        item.opacity = finalOpacity;
        item.blendMode = clip.blendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* stickerSrc = std::get_if<core::StickerClipSource>(&clip.source)) {
        std::filesystem::path assetPath;
        if (!stickerSrc->stickerAssetId.empty()) {
            if (const core::MediaAsset* stAsset = seq.findAsset(stickerSrc->stickerAssetId)) {
                assetPath = stAsset->filePath;
            }
        }

        auto stickerFrame =
            sharedStickerCache().sampleFrame(*stickerSrc, clampedLocalTime, assetPath);
        if (!stickerFrame) {
            return;
        }

        LayerRenderItem item;
        item.rgbaFrame = std::move(stickerFrame);
        item.filter = evalFilter;
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::NaturalOverlay;
        item.opacity = effectiveOpacity;
        item.blendMode = clip.blendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* nestedSrc = std::get_if<core::SequenceClipSource>(&clip.source)) {
        const auto nestedSnap = seq.findNestedSequence(nestedSrc->sequenceId);
        if (nestedSnap) {
            const core::RationalTime nestedTime =
                allowHandleTime
                    ? core::TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
                          clip, timelineTime, nestedSnap->totalDuration())
                    : clip.mapToSourceTime(clampedLocalTime);
            appendSequenceLayers(*nestedSnap,
                                 nestedTime,
                                 targetWidth,
                                 targetHeight,
                                 effectiveOpacity,
                                 frameLookup,
                                 matteLookup,
                                 outLayers,
                                 depth + 1);
        }
    }
}

void appendSequenceLayers(const core::SequenceSnapshot& seq,
                          const core::RationalTime& seqTime,
                          std::uint32_t targetWidth,
                          std::uint32_t targetHeight,
                          float inheritedOpacity,
                          const DirectionalFrameLookupCallback& frameLookup,
                          const MatteLookupCallback& matteLookup,
                          std::vector<LayerRenderItem>& outLayers,
                          int depth) {
    if (depth > 8 || inheritedOpacity <= 0.0f) {
        return;
    }

    for (const core::TrackSnapshot& track : seq.tracks()) {
        if (track.type() == core::TrackType::Audio || !track.visible() || track.muted()) {
            continue;
        }

        const float trackOpacity =
            inheritedOpacity * std::clamp(track.opacity().evaluate(seqTime), 0.0f, 1.0f);
        if (trackOpacity <= 0.0f) {
            continue;
        }

        // 1. Check whether `seqTime` falls inside an active single-clip or cross-clip transition on `track`
        if (!track.transitions().empty()) {
            const auto optTr = core::TransitionHandleValidator::findActiveTransitionAt(
                track.clips(), track.transitions(), seqTime);
            if (optTr.has_value() && optTr->transition != nullptr) {
                auto sub = std::make_shared<TransitionSubPass>();
                const core::TransitionSpec* spec =
                    core::TransitionCatalog::findTransition(optTr->transition->shaderId);
                sub->shaderMode = (spec != nullptr) ? spec->shaderMode : 0;
                sub->progress01 = optTr->progress01;
                sub->softness = core::TransitionCatalog::readSoftness(
                    *optTr->transition, (spec != nullptr) ? spec->defaultSoftness : 0.06f);
                sub->blurRadius = core::TransitionCatalog::readBlurRadius(
                    *optTr->transition, (spec != nullptr) ? spec->defaultBlurRadius : 0.035f);
                sub->zoomFactor = core::TransitionCatalog::readZoomFactor(
                    *optTr->transition, (spec != nullptr) ? spec->defaultZoomFactor : 1.6f);

                if (optTr->outgoingClip != nullptr) {
                    compileSingleClipLayers(seq,
                                            *optTr->outgoingClip,
                                            seqTime,
                                            targetWidth,
                                            targetHeight,
                                            1.0f,
                                            frameLookup,
                                            matteLookup,
                                            sub->outgoingLayers,
                                            depth,
                                            /*allowHandleTime=*/true);
                }
                if (optTr->incomingClip != nullptr) {
                    compileSingleClipLayers(seq,
                                            *optTr->incomingClip,
                                            seqTime,
                                            targetWidth,
                                            targetHeight,
                                            1.0f,
                                            frameLookup,
                                            matteLookup,
                                            sub->incomingLayers,
                                            depth,
                                            /*allowHandleTime=*/true);
                }

                if (!sub->outgoingLayers.empty() || !sub->incomingLayers.empty()) {
                    LayerRenderItem trItem;
                    trItem.transitionPass = std::move(sub);
                    trItem.fitMode = SpatialFitMode::Stretch;
                    trItem.opacity = trackOpacity;
                    outLayers.push_back(std::move(trItem));
                }
                continue;
            }
        }

        // 2. Normal non-transition clip lookup
        const core::Clip* clip = track.clipAt(seqTime);
        if (clip != nullptr) {
            compileSingleClipLayers(seq,
                                    *clip,
                                    seqTime,
                                    targetWidth,
                                    targetHeight,
                                    trackOpacity,
                                    frameLookup,
                                    matteLookup,
                                    outLayers,
                                    depth,
                                    /*allowHandleTime=*/false);
        }
    }
}

} // namespace

RenderFrameDescriptor RenderGraphCompiler::compile(const core::SequenceSnapshot& snapshot,
                                                   const core::RationalTime& timelineTime,
                                                   PreviewScale previewScale,
                                                   const FrameLookupCallback& frameLookup,
                                                   core::ColorRGBA clearColor) {
    DirectionalFrameLookupCallback wrapped;
    if (frameLookup) {
        wrapped = [&frameLookup](const core::MediaAsset& asset,
                                 const core::RationalTime& pts,
                                 bool) { return frameLookup(asset, pts); };
    }
    return compileWithHints(snapshot, timelineTime, previewScale, wrapped, clearColor);
}

RenderFrameDescriptor RenderGraphCompiler::compileWithHints(
    const core::SequenceSnapshot& snapshot,
    const core::RationalTime& timelineTime,
    PreviewScale previewScale,
    const DirectionalFrameLookupCallback& frameLookup,
    core::ColorRGBA clearColor,
    const MatteLookupCallback& matteLookup) {
    const auto [targetW, targetH] =
        computePreviewTargetSize(snapshot.width(), snapshot.height(), previewScale);
    return compileForTargetSizeWithHints(
        snapshot, timelineTime, targetW, targetH, frameLookup, clearColor, matteLookup);
}

RenderFrameDescriptor RenderGraphCompiler::compileForTargetSize(
    const core::SequenceSnapshot& snapshot,
    const core::RationalTime& timelineTime,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight,
    const FrameLookupCallback& frameLookup,
    core::ColorRGBA clearColor) {
    DirectionalFrameLookupCallback wrapped;
    if (frameLookup) {
        wrapped = [&frameLookup](const core::MediaAsset& asset,
                                 const core::RationalTime& pts,
                                 bool) { return frameLookup(asset, pts); };
    }
    return compileForTargetSizeWithHints(
        snapshot, timelineTime, targetWidth, targetHeight, wrapped, clearColor);
}

RenderFrameDescriptor RenderGraphCompiler::compileForTargetSizeWithHints(
    const core::SequenceSnapshot& snapshot,
    const core::RationalTime& timelineTime,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight,
    const DirectionalFrameLookupCallback& frameLookup,
    core::ColorRGBA clearColor,
    const MatteLookupCallback& matteLookup) {
    RenderFrameDescriptor desc;
    desc.targetWidth = std::max<std::uint32_t>(2U, targetWidth);
    desc.targetHeight = std::max<std::uint32_t>(2U, targetHeight);
    desc.clearColor = clearColor;
    desc.outputColorSpace = snapshot.colorSpace();

    appendSequenceLayers(snapshot,
                         timelineTime,
                         desc.targetWidth,
                         desc.targetHeight,
                         1.0f,
                         frameLookup,
                         matteLookup,
                         desc.layers,
                         0);
    return desc;
}

} // namespace cutpro::render
