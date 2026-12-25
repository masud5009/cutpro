#include <cutpro/render/graph/render_graph_compiler.h>

#include <cutpro/core/math/clip_animation_evaluator.h>
#include <cutpro/core/math/text_animation_evaluator.h>
#include <cutpro/core/model/clip_placement.h>
#include <cutpro/core/model/color_grade_ops.h>
#include <cutpro/core/model/filter_preset_catalog.h>
#include <cutpro/core/model/mask_ops.h>
#include <cutpro/core/model/transition_catalog.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/model/video_fx_catalog.h>
#include <cutpro/core/timeline/transition_handle_validator.h>
#include <cutpro/render/passes/cube_lut_cache.h>
#include <cutpro/render/passes/luma_matte_cache.h>
#include <cutpro/render/passes/mask_rasterizer.h>
#include <cutpro/render/passes/sticker_cache.h>
#include <cutpro/render/passes/text_rasterizer.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <variant>

namespace cutpro::render {

namespace {

[[nodiscard]] core::BlendMode resolveEffectiveBlendMode(const core::Clip& clip,
                                                        core::BlendMode trackBlendMode) noexcept {
    if (clip.blendMode != core::BlendMode::Normal) {
        return clip.blendMode;
    }
    return trackBlendMode;
}

[[nodiscard]] bool isRigidTransformIdentity(const EvaluatedTransform2D& xf) noexcept {
    return std::abs(xf.position.x) <= 1e-6f && std::abs(xf.position.y) <= 1e-6f &&
           std::abs(xf.scale.x - 1.0f) <= 1e-6f && std::abs(xf.scale.y - 1.0f) <= 1e-6f &&
           std::abs(xf.rotationDegrees) <= 1e-4f && std::abs(xf.rotateXDegrees) <= 1e-4f &&
           std::abs(xf.rotateYDegrees) <= 1e-4f && std::abs(xf.zDepthOffset) <= 1e-5f &&
           !xf.flipHorizontal && !xf.flipVertical;
}

void applyEvaluatedClipAnimation(EvaluatedTransform2D& ioXf,
                                 const core::EvaluatedClipAnimation& anim) noexcept {
    if (anim.isIdentity()) {
        return;
    }
    ioXf.position.x += anim.offsetX;
    ioXf.position.y += anim.offsetY;
    ioXf.scale.x *= anim.scaleMultiplier;
    ioXf.scale.y *= anim.scaleMultiplier;
    ioXf.rotationDegrees += anim.rotationDeltaDeg;
    ioXf.rotateXDegrees = std::clamp(ioXf.rotateXDegrees + anim.rotateXDeltaDeg, -85.0f, 85.0f);
    ioXf.rotateYDegrees = std::clamp(ioXf.rotateYDegrees + anim.rotateYDeltaDeg, -85.0f, 85.0f);
    ioXf.zDepthOffset = std::clamp(ioXf.zDepthOffset + anim.zDepthDelta, -1.5f, 1.5f);
}

[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> computeNestedTargetSize(
    std::uint32_t parentSeqW,
    std::uint32_t parentSeqH,
    std::uint32_t parentTargetW,
    std::uint32_t parentTargetH,
    std::uint32_t childSeqW,
    std::uint32_t childSeqH) noexcept {
    if (childSeqW == parentSeqW && childSeqH == parentSeqH) {
        return {
            std::max<std::uint32_t>(2U, parentTargetW),
            std::max<std::uint32_t>(2U, parentTargetH),
        };
    }

    const double scaleX =
        static_cast<double>(parentTargetW) / static_cast<double>(std::max<std::uint32_t>(1U, parentSeqW));
    const double scaleY =
        static_cast<double>(parentTargetH) / static_cast<double>(std::max<std::uint32_t>(1U, parentSeqH));
    const double scale = std::clamp(std::max(scaleX, scaleY), 0.05, 2.0);

    auto toClampedEven = [](double v) noexcept -> std::uint32_t {
        const auto r = static_cast<std::int64_t>(std::llround(v));
        const std::int64_t even = (r + 1) & ~std::int64_t{1};
        return static_cast<std::uint32_t>(std::clamp<std::int64_t>(even, 2, 4096));
    };

    return {
        toClampedEven(static_cast<double>(std::max<std::uint32_t>(2U, childSeqW)) * scale),
        toClampedEven(static_cast<double>(std::max<std::uint32_t>(2U, childSeqH)) * scale),
    };
}

void appendSequenceLayers(const core::SequenceSnapshot& seq,
                          const core::RationalTime& seqTime,
                          std::uint32_t targetWidth,
                          std::uint32_t targetHeight,
                          const DirectionalFrameLookupCallback& frameLookup,
                          const MatteLookupCallback& matteLookup,
                          const ClipFramePatchCallback& clipFramePatch,
                          PreviewEffects previewEffects,
                          std::vector<LayerRenderItem>& outLayers,
                          int depth);

// The user's transform on top of what the clip's camera shows.
[[nodiscard]] EvaluatedTransform2D reframedTransform(const EvaluatedTransform2D& user,
                                                     const core::Clip& clip,
                                                     const core::RationalTime& sourcePts,
                                                     core::Vec2 pictureSize,
                                                     core::Vec2 canvasSize,
                                                     const core::EvaluatedStabilizationTransform& stab) {
    core::ClipPlacement p;
    p.position = user.position;
    p.scale = user.scale;
    p.rotationDegrees = user.rotationDegrees;
    p.anchor = user.anchor;
    p.flipHorizontal = user.flipHorizontal;
    p.flipVertical = user.flipVertical;
    p.cropLeft = user.cropLeft;
    p.cropTop = user.cropTop;
    p.cropRight = user.cropRight;
    p.cropBottom = user.cropBottom;
    core::applyReframe(p, clip, sourcePts, pictureSize, canvasSize, stab);
    EvaluatedTransform2D out = user;
    out.position = p.position;
    out.scale = p.scale;
    out.rotationDegrees = p.rotationDegrees;
    out.anchor = p.anchor;
    out.cropLeft = p.cropLeft;
    out.cropTop = p.cropTop;
    out.cropRight = p.cropRight;
    out.cropBottom = p.cropBottom;
    return out;
}

void compileSingleClipLayers(const core::SequenceSnapshot& seq,
                             const core::Clip& clip,
                             const core::RationalTime& timelineTime,
                             std::uint32_t targetWidth,
                             std::uint32_t targetHeight,
                             float trackOpacity,
                             core::BlendMode trackBlendMode,
                             const DirectionalFrameLookupCallback& frameLookup,
                             const MatteLookupCallback& matteLookup,
                             const ClipFramePatchCallback& clipFramePatch,
                             PreviewEffects previewEffects,
                             std::vector<LayerRenderItem>& outLayers,
                             int depth,
                             bool allowHandleTime) {
    if (!clip.enabled || trackOpacity <= 0.0f) {
        return;
    }

    const core::RationalTime rawLocalTime = timelineTime - clip.timelineStart;
    // Clamp local time into `[0, clip.duration]` for clip-local keyframes & text animations
    const core::RationalTime zeroLocal{0, clip.duration.rate()};
    const core::RationalTime clampedLocalTime =
        (rawLocalTime < zeroLocal) ? zeroLocal
                                   : ((rawLocalTime > clip.duration) ? clip.duration : rawLocalTime);

    const core::EvaluatedClipAnimation evalClipAnim =
        core::ClipAnimationEvaluator::evaluateForClip(clip, clampedLocalTime);

    const float clipOpacity = std::clamp(clip.opacity.evaluate(clampedLocalTime), 0.0f, 1.0f);
    const float effectiveOpacity =
        std::clamp(trackOpacity * clipOpacity * evalClipAnim.opacityMultiplier, 0.0f, 1.0f);
    if (effectiveOpacity <= 0.0f) {
        return;
    }

    const core::BlendMode effectiveBlendMode = resolveEffectiveBlendMode(clip, trackBlendMode);

    EvaluatedTransform2D evalTransform =
        EvaluatedTransform2D::evaluateAt(clip.transform, clampedLocalTime);
    applyEvaluatedClipAnimation(evalTransform, evalClipAnim);

    std::optional<FilterRenderParams> evalFilter;
    if (const auto optF =
            core::FilterPresetCatalog::evaluateClipFilter(clip, clampedLocalTime);
        optF.has_value() && optF->enabled && optF->intensity > 0.0001f) {
        FilterRenderParams fp{optF->look, optF->intensity, nullptr};
        for (const core::EffectInstance& fx : clip.effects) {
            if (fx.enabled && fx.definitionId == core::FilterPresetCatalog::kFilterDefinitionId &&
                core::hasEnabledMasks(fx.masks)) {
                fp.effectMask = sharedMaskRasterizer().rasterizeCombined(
                    fx.masks, clampedLocalTime, targetWidth, targetHeight);
                break;
            }
        }
        evalFilter = std::move(fp);
    }

    // Chroma Key (`cutpro.chroma_key`) & Motion Blur (`cutpro.motion_blur`) evaluation
    std::optional<ChromaKeyRenderParams> evalChromaKey;
    if (const auto optCk = core::VfxEffectCatalog::evaluateChromaKey(clip, clampedLocalTime);
        optCk.has_value() && optCk->enabled) {
        ChromaKeyRenderParams ckp{*optCk, nullptr};
        for (const core::EffectInstance& fx : clip.effects) {
            if (fx.enabled && fx.definitionId == core::VfxEffectCatalog::kChromaKeyDefinitionId &&
                core::hasEnabledMasks(fx.masks)) {
                ckp.effectMask = sharedMaskRasterizer().rasterizeCombined(
                    fx.masks, clampedLocalTime, targetWidth, targetHeight);
                break;
            }
        }
        evalChromaKey = std::move(ckp);
    }

    std::optional<MotionBlurRenderParams> evalMotionBlur;
    const bool fullEffects = previewEffects == PreviewEffects::Full;
    const auto optMb = fullEffects ? core::VfxEffectCatalog::evaluateMotionBlur(clip, clampedLocalTime) : std::nullopt;
    if (optMb.has_value() && optMb->enabled && optMb->shutterAngleDegrees > 0.1f) {
        const core::MotionBlurVelocity2D vel = core::VfxEffectCatalog::computeClipMotionVelocity(
            clip, clampedLocalTime, seq.frameRate(), optMb->shutterAngleDegrees);
        if (vel.hasNonZeroMotion()) {
            MotionBlurRenderParams mbp{*optMb, vel, nullptr};
            for (const core::EffectInstance& fx : clip.effects) {
                if (fx.enabled &&
                    fx.definitionId == core::VfxEffectCatalog::kMotionBlurDefinitionId &&
                    core::hasEnabledMasks(fx.masks)) {
                    mbp.effectMask = sharedMaskRasterizer().rasterizeCombined(
                        fx.masks, clampedLocalTime, targetWidth, targetHeight);
                    break;
                }
            }
            evalMotionBlur = std::move(mbp);
        }
    }

    // Stackable Procedural GPU Video FX (`cutpro.video_fx`) — fast-path skips when empty/zero!
    std::vector<VideoFxPassParams> evalVideoFx;
    {
        const auto activeVfx =
            core::VideoFxCatalog::evaluateClipVideoFxStack(clip, clampedLocalTime);
        if (!activeVfx.empty()) {
            evalVideoFx.reserve(activeVfx.size());
            for (const core::EvaluatedVideoFx& ev : activeVfx) {
                VideoFxPassParams pp;
                pp.shaderPass = ev.shaderPass;
                pp.shaderMode = ev.shaderMode;
                pp.intensity = ev.intensity;
                pp.speed = ev.speed;
                pp.paramA = ev.paramA;
                pp.paramB = ev.paramB;
                pp.tintColor = ev.tintColor;
                pp.timeSeconds = ev.timeSeconds;
                if (ev.sourceInstance != nullptr &&
                    core::hasEnabledMasks(ev.sourceInstance->masks)) {
                    pp.effectMask = sharedMaskRasterizer().rasterizeCombined(
                        ev.sourceInstance->masks, clampedLocalTime, targetWidth, targetHeight);
                }
                evalVideoFx.push_back(std::move(pp));
            }
        }
    }

    // Fast-path: `rasterizeCombined` returns `nullptr` in `< 10 ns` when `clip.masks` has no enabled masks!
    std::shared_ptr<const R8MattePlane> evalUserMask;
    if (core::hasEnabledMasks(clip.masks)) {
        evalUserMask = sharedMaskRasterizer().rasterizeCombined(
            clip.masks, clampedLocalTime, targetWidth, targetHeight);
    }

    // Consolidated GPU Color Grading fast-path: zero pass overhead when identity or bypassed!
    std::optional<ColorGradeRenderParams> evalColorGrade;
    if (!core::isColorGradeIdentity(clip.colorGrade, clampedLocalTime)) {
        ColorGradeRenderParams gp;
        gp.grade = clip.colorGrade;
        if (!core::isColorCurvesIdentity(clip.colorGrade.curves)) {
            gp.bakedCurves = core::bakeColorGradeCurveLut(clip.colorGrade);
        }
        const bool hasNonLutAdjustments =
            !core::isBasicColorIdentity(clip.colorGrade.basic) ||
            !core::isColorWheelsIdentity(clip.colorGrade.wheels) ||
            !core::isHslSecondaryIdentity(clip.colorGrade.hslSecondary) ||
            !core::isSharpenIdentity(clip.colorGrade.sharpen) ||
            gp.bakedCurves.primaryActive || gp.bakedCurves.secondaryActive;
        bool hasValidLut = false;
        if (clip.colorGrade.lut.enabled && !clip.colorGrade.lut.lutPath.empty()) {
            const float lutInt =
                std::clamp(clip.colorGrade.lut.intensity.evaluate(clampedLocalTime), 0.0f, 1.0f);
            if (lutInt > 0.0001f) {
                auto lutRes = sharedCubeLutCache().getOrLoad(clip.colorGrade.lut.lutPath);
                if (lutRes.hasValue() && lutRes.value() != nullptr) {
                    gp.packedLut3D = lutRes.value();
                    gp.evaluatedLutIntensity = lutInt;
                    hasValidLut = true;
                }
            }
        }
        if (hasNonLutAdjustments || hasValidLut) {
            evalColorGrade = std::move(gp);
        }
    }

    if (std::holds_alternative<core::AdjustmentLayerSource>(clip.source)) {
        if (!evalFilter.has_value() && !evalColorGrade.has_value() && evalVideoFx.empty() &&
            effectiveBlendMode == core::BlendMode::Normal &&
            isRigidTransformIdentity(evalTransform)) {
            return;
        }
        LayerRenderItem item;
        item.isAdjustmentLayer = true;
        item.userMask = std::move(evalUserMask);
        item.filter = evalFilter;
        item.colorGrade = std::move(evalColorGrade);
        item.videoFxPasses = std::move(evalVideoFx);
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::Stretch;
        item.opacity = effectiveOpacity;
        item.blendMode = effectiveBlendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* solidSrc = std::get_if<core::SolidColorSource>(&clip.source)) {
        LayerRenderItem item;
        item.solidColor = solidSrc->color;
        item.userMask = std::move(evalUserMask);
        item.chromaKey = std::move(evalChromaKey);
        item.filter = evalFilter;
        item.colorGrade = std::move(evalColorGrade);
        item.videoFxPasses = std::move(evalVideoFx);
        item.motionBlur = std::move(evalMotionBlur);
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::Stretch;
        item.opacity = effectiveOpacity;
        item.blendMode = effectiveBlendMode;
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
            item.userMask = std::move(evalUserMask);
            item.filter = evalFilter;
            item.colorGrade = std::move(evalColorGrade);
            item.videoFxPasses = std::move(evalVideoFx);
            item.transform = evalTransform;
            item.fitMode = SpatialFitMode::Stretch;
            item.opacity = effectiveOpacity;
            item.blendMode = effectiveBlendMode;
            outLayers.push_back(std::move(item));
            return;
        }

        if (!frameLookup || asset == nullptr) {
            return;
        }
        const bool wantsSubframeBlend =
            !allowHandleTime && !clip.timeRemap.isFreezeFrame() &&
            clip.timeRemap.frameBlend != core::FrameBlendMode::Nearest;
        const core::RationalTime sourcePts =
            allowHandleTime
                ? core::TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
                      clip, timelineTime, asset->duration)
                : (wantsSubframeBlend ? clip.mapToExactSourceTime(clampedLocalTime)
                                      : clip.mapToSourceTime(clampedLocalTime));
        const bool reverseHint = !clip.timeRemap.isFreezeFrame() && clip.timeRemap.reverse;
        // Noise reduction also looks at the frames around. The one before is asked for first, so a
        // file that is read forwards is not wound back.
        const bool isStill = asset->kind == core::MediaKind::Image;
        const bool wantsNeighbours = fullEffects && clip.cleanup.noiseReduction > 0.001f && !isStill;
        const core::Rational mediaRate = asset->video.has_value() && asset->video->nominalFps.num > 0
                                             ? asset->video->nominalFps
                                             : seq.frameRate();
        const core::RationalTime oneFrame = core::RationalTime{1, mediaRate}.rescaledTo(sourcePts.rate());
        if (wantsNeighbours && !reverseHint && sourcePts > oneFrame) {
            (void)frameLookup(*asset, sourcePts - oneFrame, reverseHint);
        }
        auto patchIfNeeded = [&](std::shared_ptr<const media::VideoFrame> frame)
            -> std::shared_ptr<const media::VideoFrame> {
            if (frame != nullptr && clipFramePatch && clip.objectRemoval.active()) {
                if (auto patched = clipFramePatch(clip, *asset, frame)) {
                    return patched;
                }
            }
            return frame;
        };

        auto decodedFrame = patchIfNeeded(frameLookup(*asset, sourcePts, reverseHint));
        if (!decodedFrame) {
            return;
        }
        LayerRenderItem item;
        item.videoFrame = std::move(decodedFrame);
        if (const core::EvaluatedInputColor inCol =
                core::resolveClipInputColor(asset, clip.inputColor);
            inCol.active()) {
            item.inputColor = inCol;
        }

        // Smooth Slow Motion (`FrameBlend` & `OpticalFlow` sub-frame interpolation)
        if (wantsSubframeBlend && item.videoFrame->duration.value() > 0) {
            const double frameStartSec = item.videoFrame->pts.toSecondsDouble();
            const double frameDurSec = item.videoFrame->duration.toSecondsDouble();
            const double exactSec = sourcePts.toSecondsDouble();
            if (frameDurSec > 1e-5 && exactSec > frameStartSec) {
                const float alpha = static_cast<float>(
                    std::clamp((exactSec - frameStartSec) / frameDurSec, 0.0, 1.0));
                if (alpha > 0.015f && alpha < 0.985f) {
                    const core::RationalTime nextPts =
                        item.videoFrame->pts + item.videoFrame->duration;
                    if (!asset->duration.isValid() || asset->duration.value() <= 0 ||
                        nextPts < asset->duration) {
                        auto nextDecoded = patchIfNeeded(frameLookup(*asset, nextPts, reverseHint));
                        if (nextDecoded != nullptr &&
                            nextDecoded->pts != item.videoFrame->pts &&
                            nextDecoded->width == item.videoFrame->width &&
                            nextDecoded->height == item.videoFrame->height) {
                            item.subframeBlend = SubframeBlendParams{
                                std::move(nextDecoded),
                                alpha,
                                clip.timeRemap.frameBlend,
                            };
                        }
                    }
                }
            }
        }

        if (fullEffects && clip.cleanup.active() && !isStill) {
            VideoCleanupRenderParams cleanup;
            cleanup.noiseReduction = clip.cleanup.noiseReduction;
            const core::RationalTime pts = item.videoFrame->pts;
            const auto neighbour = [&](const core::RationalTime& at) -> std::shared_ptr<const media::VideoFrame> {
                if (at.isNegative() || (asset->duration.value() > 0 && at >= asset->duration)) {
                    return nullptr;
                }
                auto frame = frameLookup(*asset, at, reverseHint);
                return frame != nullptr && frame->pts != pts ? patchIfNeeded(std::move(frame)) : nullptr;
            };
            const core::RationalTime length =
                item.videoFrame->duration.value() > 0 ? item.videoFrame->duration : core::RationalTime{1, mediaRate};
            // Aims at the middle of the frames, so rounded time stamps do not lead to this one again
            const core::RationalTime half{length.value(), core::Rational{length.rate().num * 2, length.rate().den}};
            if (wantsNeighbours) {
                cleanup.previousFrame = neighbour(pts - half);
            }
            if (item.subframeBlend.has_value()) {
                cleanup.nextFrame = item.subframeBlend->nextVideoFrame;
            } else if (wantsNeighbours) {
                cleanup.nextFrame = neighbour(pts + length + half);
            }
            cleanup.gains = core::evaluateFlickerGains(clip.cleanup, pts);
            cleanup.previousGains = cleanup.previousFrame != nullptr
                                        ? core::evaluateFlickerGains(clip.cleanup, cleanup.previousFrame->pts)
                                        : cleanup.gains;
            cleanup.nextGains = cleanup.nextFrame != nullptr
                                    ? core::evaluateFlickerGains(clip.cleanup, cleanup.nextFrame->pts)
                                    : cleanup.gains;
            item.cleanup = std::move(cleanup);
        }

        if (fullEffects && clip.beauty.active() && !isStill) {
            auto activeFaces = core::evaluateVideoFaces(clip.beauty, item.videoFrame->pts);
            if (!activeFaces.empty()) {
                BeautyRenderParams bp;
                bp.face = clip.beauty.face;
                bp.darkCircles = clip.beauty.darkCircles;
                bp.noseSize = clip.beauty.noseSize;
                bp.makeup = clip.beauty.makeup;
                bp.body = clip.beauty.body;
                bp.bodyEnabled = clip.beauty.bodyAvailable && clip.beauty.hasBodyChanges();
                bp.faces = std::move(activeFaces);
                item.beauty = std::move(bp);
            }
        }

        if (fullEffects && clip.relight.active() && !isStill) {
            const float relStr = std::clamp(clip.relight.strength.evaluate(clampedLocalTime), 0.0f, 1.0f);
            if (relStr > 1e-4f) {
                RelightRenderParams rp;
                rp.position = clip.relight.position.evaluate(clampedLocalTime);
                rp.strength = relStr;
                rp.color = clip.relight.color;
                rp.size = clip.relight.size;
                rp.softness = clip.relight.softness;
                rp.ambient = clip.relight.ambient;
                rp.subjectBoost = clip.relight.subjectBoost;
                if (clip.beauty.hasTracks()) {
                    rp.faces = core::evaluateVideoFaces(clip.beauty, item.videoFrame->pts);
                }
                item.relight = std::move(rp);
            }
        }

        // Video Stabilization (`PlanarPointMotionTracker` 4-DOF trajectory + auto-zoom padding)
        EvaluatedTransform2D effectiveXf = evalTransform;
        const bool reframed = clip.reframe.active() && asset->video.has_value();
        if (reframed) {
            const core::Vec2 canvas{static_cast<float>(targetWidth), static_cast<float>(targetHeight)};
            const core::EvaluatedStabilizationTransform stab = core::VfxEffectCatalog::evaluateClipStabilization(
                clip, sourcePts, canvas.x / std::max(1.0f, canvas.y));
            effectiveXf = reframedTransform(evalTransform, clip, sourcePts, core::uprightSize(*asset->video), canvas, stab);
        } else if (clip.stabilization.enabled && clip.stabilization.hasTrajectory()) {
            const float canvasAspect =
                (targetHeight > 0U)
                    ? (static_cast<float>(targetWidth) / static_cast<float>(targetHeight))
                    : (16.0f / 9.0f);
            const core::EvaluatedStabilizationTransform stabXf =
                core::VfxEffectCatalog::evaluateClipStabilization(clip, sourcePts, canvasAspect);
            if (stabXf.active) {
                effectiveXf.position.x += stabXf.translationOffsetNorm.x;
                effectiveXf.position.y += stabXf.translationOffsetNorm.y;
                effectiveXf.rotationDegrees += stabXf.rotationOffsetDegrees;
                effectiveXf.scale.x *= stabXf.scaleMultiplier;
                effectiveXf.scale.y *= stabXf.scaleMultiplier;
                item.edgeMirrorPadding = stabXf.edgeMirrorPadding;
                item.mirrorZoomRatio = stabXf.mirrorUvOverscan;
            }
        }

        if (clip.backgroundRemoval.enabled && matteLookup) {
            if (auto matte = matteLookup(clip, *asset, sourcePts);
                matte != nullptr && matte->byteSize() > 0) {
                item.alphaMatte = std::move(matte);
                item.matteParams = MatteRenderParams{
                    clip.backgroundRemoval.feather,
                    clip.backgroundRemoval.edgeExpand,
                    clip.backgroundRemoval.invert,
                };
                // Subtle foreground depth parallax pop when an AI R8 matte is paired with 3D Zoom
                if (evalClipAnim.isZoom3DPreset) {
                    effectiveXf.zDepthOffset =
                        std::clamp(effectiveXf.zDepthOffset - 0.06f, -1.5f, 1.5f);
                    effectiveXf.scale.x *= 1.04f;
                    effectiveXf.scale.y *= 1.04f;
                }
            }
        }
        if (item.alphaMatte == nullptr && !item.videoFrame->planeA.empty()) {
            // The transparency of the picture itself, used as it is
            auto own = std::make_shared<R8MattePlane>();
            own->width = item.videoFrame->width;
            own->height = item.videoFrame->height;
            own->strideBytes = item.videoFrame->width;
            own->externalData = item.videoFrame->planeA.data();
            own->externalByteSize = item.videoFrame->planeA.size();
            own->ownerKeepAlive = item.videoFrame;
            item.alphaMatte = std::move(own);
            item.matteParams = MatteRenderParams{};
        }
        item.userMask = std::move(evalUserMask);
        item.chromaKey = std::move(evalChromaKey);
        item.filter = evalFilter;
        item.colorGrade = std::move(evalColorGrade);
        item.videoFxPasses = std::move(evalVideoFx);
        item.motionBlur = std::move(evalMotionBlur);
        item.transform = effectiveXf;
        item.fitMode = (reframed || seq.defaultScalingMode() == core::CanvasFitMode::Fill)
                           ? SpatialFitMode::Fill
                           : SpatialFitMode::Fit;
        item.opacity = effectiveOpacity;
        item.sourceRotationDegrees =
            asset->video.has_value() ? asset->video->rotationDegrees : 0;
        item.blendMode = effectiveBlendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* textSrc = std::get_if<core::TextClipSource>(&clip.source)) {
        if (evalClipAnim.visibleCharRatio <= 0.0f) {
            return;
        }

        auto rasterized = sharedTextRasterizer().rasterize(*textSrc,
                                                           evalClipAnim.visibleCharRatio,
                                                           targetWidth,
                                                           targetHeight,
                                                           clampedLocalTime,
                                                           clip.duration);
        if (!rasterized) {
            return;
        }

        LayerRenderItem item;
        item.rgbaFrame = std::move(rasterized);
        item.userMask = std::move(evalUserMask);
        item.chromaKey = std::move(evalChromaKey);
        item.filter = evalFilter;
        item.colorGrade = std::move(evalColorGrade);
        item.videoFxPasses = std::move(evalVideoFx);
        item.motionBlur = std::move(evalMotionBlur);
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::NaturalOverlay;
        item.opacity = effectiveOpacity;
        item.blendMode = effectiveBlendMode;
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
        item.userMask = std::move(evalUserMask);
        item.chromaKey = std::move(evalChromaKey);
        item.filter = evalFilter;
        item.colorGrade = std::move(evalColorGrade);
        item.videoFxPasses = std::move(evalVideoFx);
        item.motionBlur = std::move(evalMotionBlur);
        item.transform = evalTransform;
        item.fitMode = SpatialFitMode::NaturalOverlay;
        item.opacity = effectiveOpacity;
        item.blendMode = effectiveBlendMode;
        outLayers.push_back(std::move(item));
    } else if (const auto* nestedSrc = std::get_if<core::SequenceClipSource>(&clip.source)) {
        if (depth >= kMaxRenderNestingDepth) {
            return;
        }
        const auto nestedSnap = seq.findNestedSequence(nestedSrc->sequenceId);
        if (!nestedSnap) {
            return;
        }

        const core::RationalTime nestedTime =
            allowHandleTime
                ? core::TransitionHandleValidator::mapTimelineToHandleSafeSourceTime(
                      clip, timelineTime, nestedSnap->totalDuration())
                : clip.mapToSourceTime(clampedLocalTime);

        const auto [childW, childH] = computeNestedTargetSize(seq.width(),
                                                              seq.height(),
                                                              targetWidth,
                                                              targetHeight,
                                                              nestedSnap->width(),
                                                              nestedSnap->height());

        auto childDesc = std::make_shared<RenderFrameDescriptor>();
        childDesc->targetWidth = childW;
        childDesc->targetHeight = childH;
        // Transparent offscreen canvas so empty areas & child adjustment layers never leak to parent!
        childDesc->clearColor = core::ColorRGBA{0.0f, 0.0f, 0.0f, 0.0f};
        childDesc->outputColorSpace = nestedSnap->colorSpace();

        appendSequenceLayers(*nestedSnap,
                             nestedTime,
                             childW,
                             childH,
                             frameLookup,
                             matteLookup,
                             clipFramePatch,
                             previewEffects,
                             childDesc->layers,
                             depth + 1);

        if (childDesc->layers.empty()) {
            return;
        }

        LayerRenderItem item;
        item.nestedSequencePass = std::move(childDesc);
        item.userMask = std::move(evalUserMask);
        item.chromaKey = std::move(evalChromaKey);
        item.filter = evalFilter;
        item.colorGrade = std::move(evalColorGrade);
        item.videoFxPasses = std::move(evalVideoFx);
        item.motionBlur = std::move(evalMotionBlur);
        item.transform = evalTransform;
        item.fitMode = (seq.defaultScalingMode() == core::CanvasFitMode::Fill)
                           ? SpatialFitMode::Fill
                           : SpatialFitMode::Fit;
        item.opacity = effectiveOpacity;
        item.blendMode = effectiveBlendMode;
        outLayers.push_back(std::move(item));
    }
}

void appendSequenceLayers(const core::SequenceSnapshot& seq,
                          const core::RationalTime& seqTime,
                          std::uint32_t targetWidth,
                          std::uint32_t targetHeight,
                          const DirectionalFrameLookupCallback& frameLookup,
                          const MatteLookupCallback& matteLookup,
                          const ClipFramePatchCallback& clipFramePatch,
                          PreviewEffects previewEffects,
                          std::vector<LayerRenderItem>& outLayers,
                          int depth) {
    if (depth > kMaxRenderNestingDepth) {
        return;
    }

    for (const core::TrackSnapshot& track : seq.tracks()) {
        if (track.type() == core::TrackType::Audio || !track.visible() || track.muted()) {
            continue;
        }

        const float trackOpacity = std::clamp(track.opacity().evaluate(seqTime), 0.0f, 1.0f);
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
                sub->progress01 = core::TransitionCatalog::applyEasing(
                    core::TransitionCatalog::readEasing(*optTr->transition), optTr->progress01);
                sub->softness = core::TransitionCatalog::readSoftness(
                    *optTr->transition, (spec != nullptr) ? spec->defaultSoftness : 0.06f);
                sub->blurRadius = core::TransitionCatalog::readBlurRadius(
                    *optTr->transition, (spec != nullptr) ? spec->defaultBlurRadius : 0.035f);
                sub->zoomFactor = core::TransitionCatalog::readZoomFactor(
                    *optTr->transition, (spec != nullptr) ? spec->defaultZoomFactor : 1.6f);
                sub->directionAngleDegrees = core::TransitionCatalog::readDirectionAngle(
                    *optTr->transition, (spec != nullptr) ? spec->defaultDirectionAngle : 0.0f);
                sub->colorTint = core::TransitionCatalog::readColorTint(*optTr->transition);
                if (spec != nullptr) {
                    sub->invert = !spec->invertLabel.empty() &&
                                  core::TransitionCatalog::readInvert(*optTr->transition);
                    const std::string mattePath =
                        spec->usesLumaMatte
                            ? core::TransitionCatalog::readLumaMattePath(*optTr->transition)
                            : std::string();
                    if (!mattePath.empty()) {
                        // A missing or broken matte falls back to the linear gradient
                        const auto matte = sharedLumaMatteCache().getOrLoad(std::filesystem::path(
                            std::u8string(mattePath.begin(), mattePath.end())));
                        if (matte) {
                            sub->lumaMatte = matte.value();
                        }
                    }
                }

                if (optTr->outgoingClip != nullptr) {
                    compileSingleClipLayers(seq,
                                            *optTr->outgoingClip,
                                            seqTime,
                                            targetWidth,
                                            targetHeight,
                                            1.0f,
                                            core::BlendMode::Normal,
                                            frameLookup,
                                            matteLookup,
                                            clipFramePatch,
                                            previewEffects,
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
                                            core::BlendMode::Normal,
                                            frameLookup,
                                            matteLookup,
                                            clipFramePatch,
                                            previewEffects,
                                            sub->incomingLayers,
                                            depth,
                                            /*allowHandleTime=*/true);
                }

                if (!sub->outgoingLayers.empty() || !sub->incomingLayers.empty()) {
                    LayerRenderItem trItem;
                    trItem.transitionPass = std::move(sub);
                    trItem.fitMode = SpatialFitMode::Stretch;
                    trItem.opacity = trackOpacity;
                    trItem.blendMode = track.blendMode();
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
                                    track.blendMode(),
                                    frameLookup,
                                    matteLookup,
                                    clipFramePatch,
                                    previewEffects,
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
    const MatteLookupCallback& matteLookup,
    const ClipFramePatchCallback& clipFramePatch,
    PreviewEffects previewEffects) {
    const auto [targetW, targetH] =
        computePreviewTargetSize(snapshot.width(), snapshot.height(), previewScale);
    return compileForTargetSizeWithHints(
        snapshot, timelineTime, targetW, targetH, frameLookup, clearColor, matteLookup, clipFramePatch, previewEffects);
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
    const MatteLookupCallback& matteLookup,
    const ClipFramePatchCallback& clipFramePatch,
    PreviewEffects previewEffects) {
    RenderFrameDescriptor desc;
    desc.targetWidth = std::max<std::uint32_t>(2U, targetWidth);
    desc.targetHeight = std::max<std::uint32_t>(2U, targetHeight);

    const core::CanvasBackgroundSettings& bg = snapshot.background();
    if (clearColor == core::ColorRGBA{0.0f, 0.0f, 0.0f, 1.0f}) {
        desc.clearColor = core::ColorRGBA{
            std::clamp(bg.solidColor.r, 0.0f, 1.0f),
            std::clamp(bg.solidColor.g, 0.0f, 1.0f),
            std::clamp(bg.solidColor.b, 0.0f, 1.0f),
            1.0f,
        };
    } else {
        desc.clearColor = clearColor;
    }
    desc.outputColorSpace = snapshot.colorSpace();

    appendSequenceLayers(snapshot,
                         timelineTime,
                         desc.targetWidth,
                         desc.targetHeight,
                         frameLookup,
                         matteLookup,
                         clipFramePatch,
                         previewEffects,
                         desc.layers,
                         0);

    if (bg.mode == core::CanvasBackgroundMode::BlurBackdrop && !desc.layers.empty()) {
        const LayerRenderItem* primaryCandidate = nullptr;
        for (const LayerRenderItem& candidate : desc.layers) {
            if (candidate.isAdjustmentLayer) {
                continue;
            }
            if (candidate.videoFrame != nullptr || candidate.nestedSequencePass != nullptr ||
                candidate.transitionPass != nullptr) {
                primaryCandidate = &candidate;
                break;
            }
        }
        if (primaryCandidate == nullptr) {
            for (const LayerRenderItem& candidate : desc.layers) {
                if (!candidate.isAdjustmentLayer && candidate.rgbaFrame != nullptr) {
                    primaryCandidate = &candidate;
                    break;
                }
            }
        }

        if (primaryCandidate != nullptr) {
            auto configureFillBackdropLeaf = [](LayerRenderItem& leaf) {
                leaf.fitMode = SpatialFitMode::Fill;
                leaf.transform.position = core::Vec2{0.0f, 0.0f};
                leaf.transform.scale = core::Vec2{1.08f, 1.08f};
                leaf.transform.rotationDegrees = 0.0f;
                leaf.transform.rotateXDegrees = 0.0f;
                leaf.transform.rotateYDegrees = 0.0f;
                leaf.transform.zDepthOffset = 0.0f;
                leaf.transform.anchor = core::Vec2{0.5f, 0.5f};
                leaf.transform.cropLeft = 0.0f;
                leaf.transform.cropTop = 0.0f;
                leaf.transform.cropRight = 0.0f;
                leaf.transform.cropBottom = 0.0f;
                leaf.alphaMatte.reset();
                leaf.matteParams.reset();
                leaf.userMask.reset();
                leaf.chromaKey.reset();
                leaf.videoFxPasses.clear();
                leaf.motionBlur.reset();
                if (leaf.cleanup.has_value()) { // Noise does not survive the blur, flicker does
                    leaf.cleanup->noiseReduction = 0.0f;
                }
                leaf.opacity = 1.0f;
                leaf.blendMode = core::BlendMode::Normal;
            };

            LayerRenderItem backdrop = *primaryCandidate;
            backdrop.isBlurBackdrop = true;
            backdrop.blurBackdropStrength = std::clamp(bg.blurStrength, 0.0f, 1.0f);
            backdrop.blurBackdropDarken = std::clamp(bg.backdropDarken, 0.0f, 0.85f);
            if (backdrop.transitionPass != nullptr) {
                auto clonedTr = std::make_shared<TransitionSubPass>(*backdrop.transitionPass);
                for (LayerRenderItem& ol : clonedTr->outgoingLayers) {
                    configureFillBackdropLeaf(ol);
                }
                for (LayerRenderItem& il : clonedTr->incomingLayers) {
                    configureFillBackdropLeaf(il);
                }
                backdrop.transitionPass = std::move(clonedTr);
                backdrop.fitMode = SpatialFitMode::Stretch;
                backdrop.opacity = 1.0f;
                backdrop.blendMode = core::BlendMode::Normal;
            } else {
                configureFillBackdropLeaf(backdrop);
            }

            desc.layers.insert(desc.layers.begin(), std::move(backdrop));
        }
    }

    return desc;
}

} // namespace cutpro::render
