#include <cutpro/core/model/vfx_effects.h>

#include <cutpro/core/model/clip.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace cutpro::core {

namespace {

[[nodiscard]] float smoothstep01(float edge0, float edge1, float x) noexcept {
    const float span = std::max(1e-5f, edge1 - edge0);
    const float t = std::clamp((x - edge0) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] float readFloatParam(const ParameterMap& params,
                                   const char* key,
                                   const RationalTime& localTime,
                                   float fallback) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return fallback;
    }
    if (const auto* anim = std::get_if<AnimatableProperty<float>>(&it->second)) {
        return anim->evaluate(localTime);
    }
    return fallback;
}

[[nodiscard]] std::int64_t readIntParam(const ParameterMap& params,
                                        const char* key,
                                        std::int64_t fallback) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return fallback;
    }
    if (const auto* iv = std::get_if<std::int64_t>(&it->second)) {
        return *iv;
    }
    return fallback;
}

[[nodiscard]] ColorRGBA readColorParam(const ParameterMap& params,
                                       const char* key,
                                       const RationalTime& localTime,
                                       const ColorRGBA& fallback) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return fallback;
    }
    if (const auto* anim = std::get_if<AnimatableProperty<ColorRGBA>>(&it->second)) {
        return anim->evaluate(localTime);
    }
    return fallback;
}

struct YCbCrSample {
    float y = 0.0f;
    float cb = 0.0f;
    float cr = 0.0f;
};

[[nodiscard]] YCbCrSample rgbToYCbCr709(float r, float g, float b) noexcept {
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const float cb = 0.538909f * (b - y);
    const float cr = 0.635001f * (r - y);
    return YCbCrSample{y, cb, cr};
}

[[nodiscard]] Vec3 yCbCr709ToRgb(float y, float cb, float cr) noexcept {
    const float r = y + 1.5748f * cr;
    const float b = y + 1.8556f * cb;
    const float g = (y - 0.2126f * r - 0.0722f * b) / 0.7152f;
    return Vec3{
        std::clamp(r, 0.0f, 1.0f),
        std::clamp(g, 0.0f, 1.0f),
        std::clamp(b, 0.0f, 1.0f),
    };
}

struct InterpStabPose {
    float dx = 0.0f;
    float dy = 0.0f;
    float scale = 1.0f;
    float rotDeg = 0.0f;
};

[[nodiscard]] InterpStabPose samplePoseArrayByTime(
    const std::vector<StabilizationSample>& rawSamples,
    const std::vector<InterpStabPose>& poses,
    double targetSec) noexcept {
    if (poses.empty() || rawSamples.empty()) {
        return {};
    }
    if (poses.size() == 1U || targetSec <= rawSamples.front().sourcePts.toSecondsDouble()) {
        return poses.front();
    }
    if (targetSec >= rawSamples.back().sourcePts.toSecondsDouble()) {
        return poses.back();
    }

    auto upper = std::upper_bound(
        rawSamples.begin(),
        rawSamples.end(),
        targetSec,
        [](double t, const StabilizationSample& s) noexcept {
            return t < s.sourcePts.toSecondsDouble();
        });
    const std::size_t i1 = static_cast<std::size_t>(std::distance(rawSamples.begin(), upper));
    const std::size_t i0 = (i1 > 0U) ? (i1 - 1U) : 0U;
    const double t0 = rawSamples[i0].sourcePts.toSecondsDouble();
    const double t1 = rawSamples[i1].sourcePts.toSecondsDouble();
    const float alpha = (t1 > t0 + 1e-7)
                            ? static_cast<float>(std::clamp((targetSec - t0) / (t1 - t0), 0.0, 1.0))
                            : 0.0f;
    const InterpStabPose& a = poses[i0];
    const InterpStabPose& b = poses[i1];
    return InterpStabPose{
        a.dx + (b.dx - a.dx) * alpha,
        a.dy + (b.dy - a.dy) * alpha,
        a.scale + (b.scale - a.scale) * alpha,
        a.rotDeg + (b.rotDeg - a.rotDeg) * alpha,
    };
}

} // namespace

// ============================================================================
// Chroma Key
// ============================================================================

std::optional<ChromaKeySettings> VfxEffectCatalog::evaluateChromaKey(
    const Clip& clip,
    const RationalTime& clipLocalTime) {
    for (const EffectInstance& fx : clip.effects) {
        if (fx.definitionId != kChromaKeyDefinitionId) {
            continue;
        }
        ChromaKeySettings out;
        out.enabled = fx.enabled;
        out.keyColor = readColorParam(
            fx.parameters, "keyColor", clipLocalTime, ColorRGBA{0.0f, 0.85f, 0.10f, 1.0f});
        out.keyColor.a = 1.0f;
        out.similarity = std::clamp(
            readFloatParam(fx.parameters, "similarity", clipLocalTime, 0.28f), 0.0f, 1.0f);
        out.smoothness = std::clamp(
            readFloatParam(fx.parameters, "smoothness", clipLocalTime, 0.10f), 0.0f, 1.0f);
        out.spillSuppression = std::clamp(
            readFloatParam(fx.parameters, "spillSuppression", clipLocalTime, 0.65f), 0.0f, 1.0f);
        out.feather = std::clamp(
            readFloatParam(fx.parameters, "feather", clipLocalTime, 0.08f), 0.0f, 1.0f);
        return out;
    }
    return std::nullopt;
}

void VfxEffectCatalog::setOrUpdateChromaKey(Clip& clip, const ChromaKeySettings& settings) {
    ColorRGBA kc = settings.keyColor;
    kc.r = std::clamp(kc.r, 0.0f, 1.0f);
    kc.g = std::clamp(kc.g, 0.0f, 1.0f);
    kc.b = std::clamp(kc.b, 0.0f, 1.0f);
    kc.a = 1.0f;

    const float sim = std::clamp(settings.similarity, 0.0f, 1.0f);
    const float sm = std::clamp(settings.smoothness, 0.0f, 1.0f);
    const float spill = std::clamp(settings.spillSuppression, 0.0f, 1.0f);
    const float feath = std::clamp(settings.feather, 0.0f, 1.0f);

    for (EffectInstance& fx : clip.effects) {
        if (fx.definitionId == kChromaKeyDefinitionId) {
            fx.enabled = settings.enabled;
            fx.displayName = "Chroma Key";
            fx.parameters["keyColor"] = AnimatableProperty<ColorRGBA>{kc};
            fx.parameters["similarity"] = AnimatableProperty<float>{sim};
            fx.parameters["smoothness"] = AnimatableProperty<float>{sm};
            fx.parameters["spillSuppression"] = AnimatableProperty<float>{spill};
            fx.parameters["feather"] = AnimatableProperty<float>{feath};
            return;
        }
    }

    EffectInstance newFx;
    newFx.id = EffectId{"fx_chromakey_" + clip.id.value()};
    newFx.definitionId = std::string(kChromaKeyDefinitionId);
    newFx.displayName = "Chroma Key";
    newFx.enabled = settings.enabled;
    newFx.parameters["keyColor"] = AnimatableProperty<ColorRGBA>{kc};
    newFx.parameters["similarity"] = AnimatableProperty<float>{sim};
    newFx.parameters["smoothness"] = AnimatableProperty<float>{sm};
    newFx.parameters["spillSuppression"] = AnimatableProperty<float>{spill};
    newFx.parameters["feather"] = AnimatableProperty<float>{feath};
    clip.effects.push_back(std::move(newFx));
}

bool VfxEffectCatalog::removeChromaKey(Clip& clip) {
    const auto prev = clip.effects.size();
    std::erase_if(clip.effects, [](const EffectInstance& fx) {
        return fx.definitionId == kChromaKeyDefinitionId;
    });
    return clip.effects.size() != prev;
}

ColorRGBA VfxEffectCatalog::evaluateChromaKeyPixelCpu(const ColorRGBA& straightRgba,
                                                      const ChromaKeySettings& settings) noexcept {
    const float inAlpha = std::clamp(straightRgba.a, 0.0f, 1.0f);
    if (inAlpha <= 1e-6f) {
        return ColorRGBA{0.0f, 0.0f, 0.0f, 0.0f};
    }
    const float r = std::clamp(straightRgba.r, 0.0f, 1.0f);
    const float g = std::clamp(straightRgba.g, 0.0f, 1.0f);
    const float b = std::clamp(straightRgba.b, 0.0f, 1.0f);
    if (!settings.enabled) {
        return ColorRGBA{r * inAlpha, g * inAlpha, b * inAlpha, inAlpha};
    }

    const YCbCrSample srcYcc = rgbToYCbCr709(r, g, b);
    const YCbCrSample keyYcc = rgbToYCbCr709(std::clamp(settings.keyColor.r, 0.0f, 1.0f),
                                             std::clamp(settings.keyColor.g, 0.0f, 1.0f),
                                             std::clamp(settings.keyColor.b, 0.0f, 1.0f));

    const float dCb = srcYcc.cb - keyYcc.cb;
    const float dCr = srcYcc.cr - keyYcc.cr;
    const float dLuma = std::abs(srcYcc.y - keyYcc.y) * 0.18f;
    // Normalized chroma distance (`max possible CbCr distance ~ 1.0`)
    const float dist = std::sqrt(dCb * dCb + dCr * dCr + dLuma * dLuma);

    const float low = std::clamp(settings.similarity, 0.0f, 1.0f) * 0.78f;
    const float high = low + std::max(0.003f, std::clamp(settings.smoothness, 0.0f, 1.0f) * 0.45f);
    const float keyAlpha = smoothstep01(low, high, dist);

    // Directional CbCr projection despill: removes green/blue fringe along the key chroma axis
    // while preserving luminance `Y` and orthogonal skin/fabric hues!
    float outY = srcYcc.y;
    float outCb = srcYcc.cb;
    float outCr = srcYcc.cr;
    const float keyMag = std::sqrt(keyYcc.cb * keyYcc.cb + keyYcc.cr * keyYcc.cr);
    const float spill = std::clamp(settings.spillSuppression, 0.0f, 1.0f);
    if (keyMag > 0.02f && spill > 0.001f) {
        const float dirCb = keyYcc.cb / keyMag;
        const float dirCr = keyYcc.cr / keyMag;
        const float proj = outCb * dirCb + outCr * dirCr;
        if (proj > 0.0f) {
            const float removeAmt = proj * spill;
            outCb -= dirCb * removeAmt;
            outCr -= dirCr * removeAmt;
            outY = std::clamp(outY - removeAmt * 0.42f, 0.0f, 1.0f);
        }
    }

    const Vec3 despilled = yCbCr709ToRgb(outY, outCb, outCr);
    const float finalAlpha = std::clamp(inAlpha * keyAlpha, 0.0f, 1.0f);
    return ColorRGBA{
        despilled.x * finalAlpha,
        despilled.y * finalAlpha,
        despilled.z * finalAlpha,
        finalAlpha,
    };
}

// ============================================================================
// Motion Blur
// ============================================================================

std::optional<MotionBlurSettings> VfxEffectCatalog::evaluateMotionBlur(
    const Clip& clip,
    const RationalTime& clipLocalTime) {
    for (const EffectInstance& fx : clip.effects) {
        if (fx.definitionId != kMotionBlurDefinitionId) {
            continue;
        }
        MotionBlurSettings out;
        out.enabled = fx.enabled;
        out.shutterAngleDegrees = std::clamp(
            readFloatParam(fx.parameters, "shutterAngle", clipLocalTime, 180.0f), 0.0f, 360.0f);
        out.samples = static_cast<int>(
            std::clamp<std::int64_t>(readIntParam(fx.parameters, "samples", 8), 2, 16));
        return out;
    }
    return std::nullopt;
}

void VfxEffectCatalog::setOrUpdateMotionBlur(Clip& clip, const MotionBlurSettings& settings) {
    const float angle = std::clamp(settings.shutterAngleDegrees, 0.0f, 360.0f);
    const auto samples = static_cast<std::int64_t>(std::clamp(settings.samples, 2, 16));

    for (EffectInstance& fx : clip.effects) {
        if (fx.definitionId == kMotionBlurDefinitionId) {
            fx.enabled = settings.enabled;
            fx.displayName = "Motion Blur";
            fx.parameters["shutterAngle"] = AnimatableProperty<float>{angle};
            fx.parameters["samples"] = samples;
            return;
        }
    }

    EffectInstance newFx;
    newFx.id = EffectId{"fx_motionblur_" + clip.id.value()};
    newFx.definitionId = std::string(kMotionBlurDefinitionId);
    newFx.displayName = "Motion Blur";
    newFx.enabled = settings.enabled;
    newFx.parameters["shutterAngle"] = AnimatableProperty<float>{angle};
    newFx.parameters["samples"] = samples;
    clip.effects.push_back(std::move(newFx));
}

bool VfxEffectCatalog::removeMotionBlur(Clip& clip) {
    const auto prev = clip.effects.size();
    std::erase_if(clip.effects, [](const EffectInstance& fx) {
        return fx.definitionId == kMotionBlurDefinitionId;
    });
    return clip.effects.size() != prev;
}

MotionBlurVelocity2D VfxEffectCatalog::computeClipMotionVelocity(
    const Clip& clip,
    const RationalTime& clipLocalTime,
    const Rational& sequenceFrameRate,
    float shutterAngleDegrees) {
    MotionBlurVelocity2D out;
    const double fps =
        (sequenceFrameRate.num > 0 && sequenceFrameRate.den > 0) ? sequenceFrameRate.toDouble() : 30.0;
    const double clampedAngle = std::clamp(static_cast<double>(shutterAngleDegrees), 0.0, 360.0);
    if (clampedAngle <= 0.1 || fps <= 0.1) {
        return out;
    }

    const double shutterFraction = clampedAngle / 360.0;
    const double dtShutterSec = shutterFraction / fps;
    const double durSec = std::max(0.0, clip.duration.toSecondsDouble());
    const double curSec = std::clamp(clipLocalTime.toSecondsDouble(), 0.0, durSec);

    // Sample centered finite difference `[t0, t1]` (`±0.5 * dtShutterSec`, with one-sided boundary
    // scaling near clip start/end so first and last frames still receive accurate velocity!).
    const double halfDt = 0.5 * dtShutterSec;
    const double t0Sec = std::max(0.0, curSec - halfDt);
    const double t1Sec = std::min(durSec, curSec + halfDt);
    const double actualSpanSec = t1Sec - t0Sec;
    if (actualSpanSec <= 1e-6) {
        return out;
    }

    const Rational microRate{1000000, 1};
    const RationalTime rt0{static_cast<std::int64_t>(std::llround(t0Sec * 1000000.0)), microRate};
    const RationalTime rt1{static_cast<std::int64_t>(std::llround(t1Sec * 1000000.0)), microRate};

    const Vec2 posNow = clip.transform.evaluatePosition(clipLocalTime);
    const Vec2 scaleNow = clip.transform.evaluateScale(clipLocalTime);
    const Vec2 pos0 = clip.transform.evaluatePosition(rt0);
    const Vec2 pos1 = clip.transform.evaluatePosition(rt1);
    const Vec2 sc0 = clip.transform.evaluateScale(rt0);
    const Vec2 sc1 = clip.transform.evaluateScale(rt1);
    const float rot0 = clip.transform.rotationDegrees.evaluate(rt0);
    const float rot1 = clip.transform.rotationDegrees.evaluate(rt1);

    const auto shutterGain = static_cast<float>(dtShutterSec / actualSpanSec);
    out.translationUv = Vec2{
        std::clamp((pos1.x - pos0.x) * shutterGain, -0.30f, 0.30f),
        std::clamp((pos1.y - pos0.y) * shutterGain, -0.30f, 0.30f),
    };
    out.pivotUv = Vec2{
        std::clamp(0.5f + posNow.x, -1.0f, 2.0f),
        std::clamp(0.5f + posNow.y, -1.0f, 2.0f),
    };

    const float meanScale = std::max(0.05f, 0.5f * (std::abs(scaleNow.x) + std::abs(scaleNow.y)));
    const float dScale = 0.5f * ((sc1.x - sc0.x) + (sc1.y - sc0.y)) * shutterGain;
    out.radialZoomDelta = std::clamp(dScale / meanScale, -0.35f, 0.35f);
    out.rotationDeltaRad = std::clamp(
        (rot1 - rot0) * shutterGain * (std::numbers::pi_v<float> / 180.0f), -0.80f, 0.80f);
    return out;
}

// ============================================================================
// Video Stabilization (Zero-Phase Gaussian Trajectory Filter + Uniform Auto-Zoom)
// ============================================================================

EvaluatedStabilizationTransform VfxEffectCatalog::evaluateClipStabilization(
    const Clip& clip,
    const RationalTime& currentSourcePts,
    float canvasAspectWOverH) {
    EvaluatedStabilizationTransform out;
    const StabilizationSettings& stab = clip.stabilization;
    if (!stab.enabled || stab.samples.size() < 2U) {
        return out;
    }

    const float smoothness = std::clamp(stab.smoothness, 0.0f, 1.0f);
    if (smoothness <= 0.001f) {
        return out;
    }

    // Determine the active source media window `[winMinSec, winMaxSec]` used by this clip so
    // uniform `autoZoom` only crops for shake inside the trimmed clip span!
    const double startSrcSec = clip.mapToSourceTime(RationalTime{0, clip.duration.rate()}).toSecondsDouble();
    const double endSrcSec = clip.mapToSourceTime(clip.duration).toSecondsDouble();
    const double winMinSec = std::min(startSrcSec, endSrcSec) - 0.05;
    const double winMaxSec = std::max(startSrcSec, endSrcSec) + 0.05;

    const std::size_t n = stab.samples.size();
    std::vector<InterpStabPose> rawPoses(n);
    for (std::size_t i = 0; i < n; ++i) {
        rawPoses[i] = InterpStabPose{
            stab.samples[i].translationNorm.x,
            stab.samples[i].translationNorm.y,
            std::max(0.25f, stab.samples[i].scale),
            stab.samples[i].rotationDegrees,
        };
    }

    // Zero-phase symmetric Gaussian smoothing kernel (`sigma` scales up to 48 frames at `1.0`)
    const float sigma = 0.75f + smoothness * smoothness * 46.0f;
    const int radius = std::min<int>(static_cast<int>(n), std::max(1, static_cast<int>(std::ceil(sigma * 2.5f))));
    const float invTwoSigmaSq = 1.0f / std::max(1e-4f, 2.0f * sigma * sigma);

    std::vector<InterpStabPose> smoothedPoses(n);
    for (std::size_t i = 0; i < n; ++i) {
        float wSum = 0.0f;
        float accX = 0.0f;
        float accY = 0.0f;
        float accLogScale = 0.0f;
        float accRot = 0.0f;

        const int minJ = std::max(0, static_cast<int>(i) - radius);
        const int maxJ = std::min(static_cast<int>(n) - 1, static_cast<int>(i) + radius);
        for (int j = minJ; j <= maxJ; ++j) {
            const auto d = static_cast<float>(j - static_cast<int>(i));
            const float w = std::exp(-d * d * invTwoSigmaSq);
            const InterpStabPose& p = rawPoses[static_cast<std::size_t>(j)];
            accX += p.dx * w;
            accY += p.dy * w;
            accLogScale += std::log(p.scale) * w;
            accRot += p.rotDeg * w;
            wSum += w;
        }
        const float invW = (wSum > 1e-6f) ? (1.0f / wSum) : 1.0f;
        smoothedPoses[i] = InterpStabPose{
            accX * invW,
            accY * invW,
            std::exp(accLogScale * invW),
            accRot * invW,
        };
    }

    // Compute exact minimum uniform auto-zoom across active clip samples to prevent black borders
    const float safeAspect = std::clamp(canvasAspectWOverH, 0.25f, 4.0f);
    const float rotCornerFactor = 0.52f * (safeAspect + (1.0f / safeAspect));
    float requiredZoom = 1.0f;

    for (std::size_t i = 0; i < n; ++i) {
        const double ptsSec = stab.samples[i].sourcePts.toSecondsDouble();
        if (ptsSec < winMinSec || ptsSec > winMaxSec) {
            continue;
        }
        const float corrDx = smoothedPoses[i].dx - rawPoses[i].dx;
        const float corrDy = smoothedPoses[i].dy - rawPoses[i].dy;
        const float corrRotRad =
            std::abs(smoothedPoses[i].rotDeg - rawPoses[i].rotDeg) *
            (std::numbers::pi_v<float> / 180.0f);
        const float invScaleShake = smoothedPoses[i].scale / std::max(0.25f, rawPoses[i].scale);

        const float frameZoomNeeded =
            (1.0f / std::min(1.0f, invScaleShake)) *
            (1.0f + 2.02f * std::max(std::abs(corrDx), std::abs(corrDy)) +
             std::sin(std::min(corrRotRad, 0.75f)) * rotCornerFactor);
        requiredZoom = std::max(requiredZoom, frameZoomNeeded);
    }

    const float maxAllowedZoom = 1.0f + std::clamp(stab.maxAutoCrop, 0.0f, 0.35f) * 2.0f;
    const float uniformAutoZoom = std::clamp(requiredZoom, 1.0f, maxAllowedZoom);
    const float quadZoom =
        stab.edgeMirrorPadding ? std::clamp(requiredZoom, 1.0f, 2.5f) : uniformAutoZoom;
    // When `edgeMirrorPadding` is enabled, `mirrorOverscan == quadZoom` counter-scales UV sampling
    // inside `nv12_layer.frag` so the center 1.0x image stays completely un-cropped (`scale / overscan = 1.0`)
    // while the expanded quad borders fill seamlessly with reflected texels!
    const float mirrorOverscan = stab.edgeMirrorPadding ? quadZoom : 1.0f;

    const double querySec = currentSourcePts.toSecondsDouble();
    const InterpStabPose curRaw = samplePoseArrayByTime(stab.samples, rawPoses, querySec);
    const InterpStabPose curSmoothed = samplePoseArrayByTime(stab.samples, smoothedPoses, querySec);

    const float corrDx = curSmoothed.dx - curRaw.dx;
    const float corrDy = curSmoothed.dy - curRaw.dy;
    const float corrRotDeg = curSmoothed.rotDeg - curRaw.rotDeg;
    const float corrScale = curSmoothed.scale / std::max(0.25f, curRaw.scale);

    out.active = true;
    out.translationOffsetNorm = Vec2{
        std::clamp(corrDx, -0.45f, 0.45f),
        std::clamp(corrDy, -0.45f, 0.45f),
    };
    out.rotationOffsetDegrees = std::clamp(corrRotDeg, -35.0f, 35.0f);
    out.scaleMultiplier = std::clamp(quadZoom * corrScale, 0.5f, 3.0f);
    out.mirrorUvOverscan = mirrorOverscan;
    out.edgeMirrorPadding = stab.edgeMirrorPadding;
    return out;
}

} // namespace cutpro::core
