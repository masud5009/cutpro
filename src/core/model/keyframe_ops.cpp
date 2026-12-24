#include <cutpro/core/model/keyframe_ops.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace cutpro::core {

namespace {

constexpr std::array<KeyframeChannelSpec, kKeyframeChannelCount> kSpecs = {{
    {KeyframeChannelId::Opacity, "opacity", "Opacity", "%", 1.0f, 0.0f, 1.0f, 100.0f, false},
    {KeyframeChannelId::PositionX, "position_x", "Position X", "", 0.0f, -2.5f, 2.5f, 1.0f, false},
    {KeyframeChannelId::PositionY, "position_y", "Position Y", "", 0.0f, -2.5f, 2.5f, 1.0f, false},
    {KeyframeChannelId::ScaleX, "scale_x", "Scale X", "%", 1.0f, 0.05f, 8.0f, 100.0f, false},
    {KeyframeChannelId::ScaleY, "scale_y", "Scale Y", "%", 1.0f, 0.05f, 8.0f, 100.0f, false},
    {KeyframeChannelId::RotationDegrees, "rotation_deg", "Rotation", " deg", 0.0f, -3600.0f, 3600.0f, 1.0f, false},
    {KeyframeChannelId::CropLeft, "crop_left", "Crop Left", "%", 0.0f, 0.0f, 0.95f, 100.0f, false},
    {KeyframeChannelId::CropTop, "crop_top", "Crop Top", "%", 0.0f, 0.0f, 0.95f, 100.0f, false},
    {KeyframeChannelId::CropRight, "crop_right", "Crop Right", "%", 0.0f, 0.0f, 0.95f, 100.0f, false},
    {KeyframeChannelId::CropBottom, "crop_bottom", "Crop Bottom", "%", 0.0f, 0.0f, 0.95f, 100.0f, false},
    {KeyframeChannelId::AudioGainDb, "audio_gain_db", "Volume (Gain)", " dB", 0.0f, -60.0f, 12.0f, 1.0f, true},
    {KeyframeChannelId::AudioPan, "audio_pan", "Pan", "", 0.0f, -1.0f, 1.0f, 1.0f, true},
    {KeyframeChannelId::RotateXDegrees, "rotate_x_deg", "3D Rotate X", " deg", 0.0f, -85.0f, 85.0f, 1.0f, false},
    {KeyframeChannelId::RotateYDegrees, "rotate_y_deg", "3D Rotate Y", " deg", 0.0f, -85.0f, 85.0f, 1.0f, false},
    {KeyframeChannelId::ZDepthOffset, "z_depth_offset", "3D Z Depth", "", 0.0f, -1.5f, 1.5f, 1.0f, false},
}};

const Rational kMicrosecondRate{1000000, 1};

[[nodiscard]] Rational effectiveClipRate(const Clip& clip) noexcept {
    if (clip.duration.isValid() && clip.duration.rate().num > 0 && clip.duration.rate().den > 0) {
        return clip.duration.rate();
    }
    return kRate30;
}

[[nodiscard]] RationalTime clampToClipBounds(const Clip& clip, const RationalTime& t) noexcept {
    const Rational rate = t.isValid() ? t.rate() : effectiveClipRate(clip);
    const RationalTime zero{0, rate};
    if (t <= zero) {
        return zero;
    }
    if (clip.duration.value() > 0 && t > clip.duration) {
        return clip.duration;
    }
    if (clip.duration.value() <= 0) {
        return zero;
    }
    return t;
}

[[nodiscard]] RationalTime absTimeDiff(const RationalTime& a, const RationalTime& b) noexcept {
    return (a >= b) ? (a - b) : (b - a);
}

[[nodiscard]] RationalTime minimumCollisionGap(const Clip& clip) noexcept {
    const Rational r = effectiveClipRate(clip);
    if (r.toDouble() >= 20.0) {
        // Use 1/10th frame or 1 ms (whichever is smaller, >= 100 us) so sub-frame scaled keyframes
        // and frame-aligned keyframes never collide yet don't waste usable timeline range.
        return RationalTime{1000, kMicrosecondRate}; // 1 ms minimum separation
    }
    return RationalTime{1000, kMicrosecondRate};
}

// Converts a legacy unified `AnimatableProperty<Vec2>` curve into separated X & Y scalar curves
// when the user edits an individual scalar X/Y channel on a clip that previously had unified Vec2 keyframes.
void promoteUnifiedVec2IfNeeded(AnimatableProperty<Vec2>& vecProp,
                                AnimatableProperty<float>& xProp,
                                AnimatableProperty<float>& yProp) {
    if (!vecProp.isAnimated()) {
        return;
    }
    const auto& srcKfs = vecProp.keyframes();
    if (!xProp.isAnimated()) {
        std::vector<Keyframe<float>> xFrames;
        xFrames.reserve(srcKfs.size());
        for (std::size_t i = 0; i < srcKfs.size(); ++i) {
            const double dtPrev =
                (i > 0)
                    ? std::max(0.0, srcKfs[i].time.toSecondsDouble() - srcKfs[i - 1].time.toSecondsDouble())
                    : 0.0;
            const double dtNext =
                (i + 1 < srcKfs.size())
                    ? std::max(0.0, srcKfs[i + 1].time.toSecondsDouble() - srcKfs[i].time.toSecondsDouble())
                    : 0.0;
            const double dvPrev = (i > 0) ? (srcKfs[i].value.x - srcKfs[i - 1].value.x) : 0.0;
            const double dvNext =
                (i + 1 < srcKfs.size()) ? (srcKfs[i + 1].value.x - srcKfs[i].value.x) : 0.0;
            xFrames.push_back(Keyframe<float>{
                srcKfs[i].time,
                srcKfs[i].value.x,
                srcKfs[i].interpolation,
                srcKfs[i].tangentMode,
                Vec2{static_cast<float>(srcKfs[i].inTangent.x * dtPrev),
                     static_cast<float>(srcKfs[i].inTangent.y * dvPrev)},
                Vec2{static_cast<float>(srcKfs[i].outTangent.x * dtNext),
                     static_cast<float>(srcKfs[i].outTangent.y * dvNext)},
            });
        }
        xProp.setStaticValue(vecProp.staticValue().x);
        xProp.setKeyframes(std::move(xFrames));
        xProp.recomputeSmoothTangents();
    }
    if (!yProp.isAnimated()) {
        std::vector<Keyframe<float>> yFrames;
        yFrames.reserve(srcKfs.size());
        for (std::size_t i = 0; i < srcKfs.size(); ++i) {
            const double dtPrev =
                (i > 0)
                    ? std::max(0.0, srcKfs[i].time.toSecondsDouble() - srcKfs[i - 1].time.toSecondsDouble())
                    : 0.0;
            const double dtNext =
                (i + 1 < srcKfs.size())
                    ? std::max(0.0, srcKfs[i + 1].time.toSecondsDouble() - srcKfs[i].time.toSecondsDouble())
                    : 0.0;
            const double dvPrev = (i > 0) ? (srcKfs[i].value.y - srcKfs[i - 1].value.y) : 0.0;
            const double dvNext =
                (i + 1 < srcKfs.size()) ? (srcKfs[i + 1].value.y - srcKfs[i].value.y) : 0.0;
            yFrames.push_back(Keyframe<float>{
                srcKfs[i].time,
                srcKfs[i].value.y,
                srcKfs[i].interpolation,
                srcKfs[i].tangentMode,
                Vec2{static_cast<float>(srcKfs[i].inTangent.x * dtPrev),
                     static_cast<float>(srcKfs[i].inTangent.y * dvPrev)},
                Vec2{static_cast<float>(srcKfs[i].outTangent.x * dtNext),
                     static_cast<float>(srcKfs[i].outTangent.y * dvNext)},
            });
        }
        yProp.setStaticValue(vecProp.staticValue().y);
        yProp.setKeyframes(std::move(yFrames));
        yProp.recomputeSmoothTangents();
    }
    vecProp.clearKeyframes();
}

[[nodiscard]] AnimatableProperty<float>& mutableScalarProperty(Clip& clip,
                                                               KeyframeChannelId channel) {
    switch (channel) {
        case KeyframeChannelId::Opacity:
            return clip.opacity;
        case KeyframeChannelId::PositionX:
            promoteUnifiedVec2IfNeeded(
                clip.transform.position, clip.transform.positionX, clip.transform.positionY);
            if (!clip.transform.positionX.isAnimated()) {
                clip.transform.positionX.setStaticValue(clip.transform.position.staticValue().x);
            }
            return clip.transform.positionX;
        case KeyframeChannelId::PositionY:
            promoteUnifiedVec2IfNeeded(
                clip.transform.position, clip.transform.positionX, clip.transform.positionY);
            if (!clip.transform.positionY.isAnimated()) {
                clip.transform.positionY.setStaticValue(clip.transform.position.staticValue().y);
            }
            return clip.transform.positionY;
        case KeyframeChannelId::ScaleX:
            promoteUnifiedVec2IfNeeded(
                clip.transform.scale, clip.transform.scaleX, clip.transform.scaleY);
            if (!clip.transform.scaleX.isAnimated()) {
                clip.transform.scaleX.setStaticValue(clip.transform.scale.staticValue().x);
            }
            return clip.transform.scaleX;
        case KeyframeChannelId::ScaleY:
            promoteUnifiedVec2IfNeeded(
                clip.transform.scale, clip.transform.scaleX, clip.transform.scaleY);
            if (!clip.transform.scaleY.isAnimated()) {
                clip.transform.scaleY.setStaticValue(clip.transform.scale.staticValue().y);
            }
            return clip.transform.scaleY;
        case KeyframeChannelId::RotationDegrees:
            return clip.transform.rotationDegrees;
        case KeyframeChannelId::CropLeft:
            return clip.transform.crop.left;
        case KeyframeChannelId::CropTop:
            return clip.transform.crop.top;
        case KeyframeChannelId::CropRight:
            return clip.transform.crop.right;
        case KeyframeChannelId::CropBottom:
            return clip.transform.crop.bottom;
        case KeyframeChannelId::AudioGainDb:
            return clip.audioSettings.gainDb;
        case KeyframeChannelId::AudioPan:
            return clip.audioSettings.pan;
        case KeyframeChannelId::RotateXDegrees:
            return clip.transform.rotateXDegrees;
        case KeyframeChannelId::RotateYDegrees:
            return clip.transform.rotateYDegrees;
        case KeyframeChannelId::ZDepthOffset:
            return clip.transform.zDepthOffset;
    }
    return clip.opacity;
}

void syncTransformStaticPairAfterEdit(Clip& clip, KeyframeChannelId channel, float staticVal) {
    switch (channel) {
        case KeyframeChannelId::PositionX: {
            Vec2 p = clip.transform.position.staticValue();
            p.x = staticVal;
            clip.transform.position.setStaticValue(p);
            if (!clip.transform.positionX.isAnimated()) {
                clip.transform.positionX = AnimatableProperty<float>{0.0f};
            }
            break;
        }
        case KeyframeChannelId::PositionY: {
            Vec2 p = clip.transform.position.staticValue();
            p.y = staticVal;
            clip.transform.position.setStaticValue(p);
            if (!clip.transform.positionY.isAnimated()) {
                clip.transform.positionY = AnimatableProperty<float>{0.0f};
            }
            break;
        }
        case KeyframeChannelId::ScaleX: {
            Vec2 s = clip.transform.scale.staticValue();
            s.x = staticVal;
            clip.transform.scale.setStaticValue(s);
            if (!clip.transform.scaleX.isAnimated()) {
                clip.transform.scaleX = AnimatableProperty<float>{1.0f};
            }
            break;
        }
        case KeyframeChannelId::ScaleY: {
            Vec2 s = clip.transform.scale.staticValue();
            s.y = staticVal;
            clip.transform.scale.setStaticValue(s);
            if (!clip.transform.scaleY.isAnimated()) {
                clip.transform.scaleY = AnimatableProperty<float>{1.0f};
            }
            break;
        }
        default:
            break;
    }
}

[[nodiscard]] const AnimatableProperty<float>* constDirectScalarProperty(
    const Clip& clip,
    KeyframeChannelId channel) noexcept {
    switch (channel) {
        case KeyframeChannelId::Opacity:
            return &clip.opacity;
        case KeyframeChannelId::PositionX:
            return clip.transform.positionX.isAnimated() ? &clip.transform.positionX : nullptr;
        case KeyframeChannelId::PositionY:
            return clip.transform.positionY.isAnimated() ? &clip.transform.positionY : nullptr;
        case KeyframeChannelId::ScaleX:
            return clip.transform.scaleX.isAnimated() ? &clip.transform.scaleX : nullptr;
        case KeyframeChannelId::ScaleY:
            return clip.transform.scaleY.isAnimated() ? &clip.transform.scaleY : nullptr;
        case KeyframeChannelId::RotationDegrees:
            return &clip.transform.rotationDegrees;
        case KeyframeChannelId::CropLeft:
            return &clip.transform.crop.left;
        case KeyframeChannelId::CropTop:
            return &clip.transform.crop.top;
        case KeyframeChannelId::CropRight:
            return &clip.transform.crop.right;
        case KeyframeChannelId::CropBottom:
            return &clip.transform.crop.bottom;
        case KeyframeChannelId::AudioGainDb:
            return &clip.audioSettings.gainDb;
        case KeyframeChannelId::AudioPan:
            return &clip.audioSettings.pan;
        case KeyframeChannelId::RotateXDegrees:
            return &clip.transform.rotateXDegrees;
        case KeyframeChannelId::RotateYDegrees:
            return &clip.transform.rotateYDegrees;
        case KeyframeChannelId::ZDepthOffset:
            return &clip.transform.zDepthOffset;
    }
    return &clip.opacity;
}

[[nodiscard]] std::vector<std::size_t> normalizeUniqueIndices(
    const std::vector<std::size_t>& raw,
    std::size_t count) {
    std::vector<std::size_t> out;
    out.reserve(raw.size());
    for (const std::size_t idx : raw) {
        if (idx < count) {
            out.push_back(idx);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace

std::span<const KeyframeChannelSpec, kKeyframeChannelCount> allKeyframeChannelSpecs() noexcept {
    return std::span<const KeyframeChannelSpec, kKeyframeChannelCount>(kSpecs);
}

const KeyframeChannelSpec& keyframeChannelSpec(KeyframeChannelId channel) noexcept {
    const auto idx = static_cast<std::size_t>(channel);
    return (idx < kSpecs.size()) ? kSpecs[idx] : kSpecs[0];
}

std::optional<KeyframeChannelId> parseKeyframeChannelId(int rawCode) noexcept {
    if (rawCode < 0 || static_cast<std::size_t>(rawCode) >= kKeyframeChannelCount) {
        return std::nullopt;
    }
    return static_cast<KeyframeChannelId>(rawCode);
}

float evaluateChannelValue(const Clip& clip,
                           KeyframeChannelId channel,
                           const RationalTime& localTime) {
    const RationalTime t = clampToClipBounds(clip, localTime);
    switch (channel) {
        case KeyframeChannelId::PositionX:
            return clip.transform.evaluatePosition(t).x;
        case KeyframeChannelId::PositionY:
            return clip.transform.evaluatePosition(t).y;
        case KeyframeChannelId::ScaleX:
            return clip.transform.evaluateScale(t).x;
        case KeyframeChannelId::ScaleY:
            return clip.transform.evaluateScale(t).y;
        default: {
            const auto* prop = constDirectScalarProperty(clip, channel);
            return (prop != nullptr) ? prop->evaluate(t) : 0.0f;
        }
    }
}

double evaluateChannelSpeed(const Clip& clip,
                            KeyframeChannelId channel,
                            const RationalTime& localTime) {
    if (const auto* prop = constDirectScalarProperty(clip, channel); prop != nullptr) {
        return prop->evaluateSpeed(localTime);
    }
    // Legacy unified Vec2 fallback via small central difference if not yet split
    if (!isChannelAnimated(clip, channel)) {
        return 0.0;
    }
    const RationalTime dt{1000, kMicrosecondRate};
    const double vPlus = evaluateChannelValue(clip, channel, localTime + dt);
    const double vMinus = evaluateChannelValue(clip, channel, localTime - dt);
    return (vPlus - vMinus) / 0.002;
}

bool isChannelAnimated(const Clip& clip, KeyframeChannelId channel) noexcept {
    switch (channel) {
        case KeyframeChannelId::PositionX:
            return clip.transform.positionX.isAnimated() || clip.transform.position.isAnimated();
        case KeyframeChannelId::PositionY:
            return clip.transform.positionY.isAnimated() || clip.transform.position.isAnimated();
        case KeyframeChannelId::ScaleX:
            return clip.transform.scaleX.isAnimated() || clip.transform.scale.isAnimated();
        case KeyframeChannelId::ScaleY:
            return clip.transform.scaleY.isAnimated() || clip.transform.scale.isAnimated();
        default: {
            const auto* prop = constDirectScalarProperty(clip, channel);
            return prop != nullptr && prop->isAnimated();
        }
    }
}

std::vector<Keyframe<float>> listChannelKeyframes(const Clip& clip, KeyframeChannelId channel) {
    if (const auto* prop = constDirectScalarProperty(clip, channel); prop != nullptr) {
        return prop->keyframes();
    }
    // Project legacy unified Vec2 keyframes if present
    if ((channel == KeyframeChannelId::PositionX || channel == KeyframeChannelId::PositionY) &&
        clip.transform.position.isAnimated()) {
        Clip temp = clip;
        return mutableScalarProperty(temp, channel).keyframes();
    }
    if ((channel == KeyframeChannelId::ScaleX || channel == KeyframeChannelId::ScaleY) &&
        clip.transform.scale.isAnimated()) {
        Clip temp = clip;
        return mutableScalarProperty(temp, channel).keyframes();
    }
    return {};
}

std::optional<std::size_t> findChannelKeyframeAt(const Clip& clip,
                                                 KeyframeChannelId channel,
                                                 const RationalTime& localTime,
                                                 const RationalTime& tolerance) {
    const auto kfs = listChannelKeyframes(clip, channel);
    if (kfs.empty()) {
        return std::nullopt;
    }
    const RationalTime nonNegTol = tolerance.isNegative() ? -tolerance : tolerance;
    std::optional<std::size_t> bestIdx;
    RationalTime bestDist = nonNegTol;
    for (std::size_t i = 0; i < kfs.size(); ++i) {
        const RationalTime dist = absTimeDiff(kfs[i].time, localTime);
        if (dist <= nonNegTol && (!bestIdx.has_value() || dist < bestDist)) {
            bestIdx = i;
            bestDist = dist;
        }
    }
    return bestIdx;
}

std::optional<RationalTime> findPrevChannelKeyframeTime(const Clip& clip,
                                                        KeyframeChannelId channel,
                                                        const RationalTime& localTime) {
    const auto kfs = listChannelKeyframes(clip, channel);
    const RationalTime eps{250, kMicrosecondRate}; // 0.25 ms guard against floating UI seek jitter
    std::optional<RationalTime> result;
    for (const auto& kf : kfs) {
        if (kf.time + eps < localTime) {
            result = kf.time;
        } else {
            break;
        }
    }
    return result;
}

std::optional<RationalTime> findNextChannelKeyframeTime(const Clip& clip,
                                                        KeyframeChannelId channel,
                                                        const RationalTime& localTime) {
    const auto kfs = listChannelKeyframes(clip, channel);
    const RationalTime eps{250, kMicrosecondRate};
    for (const auto& kf : kfs) {
        if (kf.time > localTime + eps) {
            return kf.time;
        }
    }
    return std::nullopt;
}

std::vector<RationalTime> collectAllClipKeyframeTimes(const Clip& clip) {
    std::vector<RationalTime> times;
    auto collectVec = [&](const auto& kfs) {
        for (const auto& kf : kfs) {
            if (!kf.time.isNegative() &&
                (clip.duration.value() <= 0 || kf.time <= clip.duration)) {
                times.push_back(kf.time);
            }
        }
    };

    collectVec(clip.opacity.keyframes());
    collectVec(clip.transform.position.keyframes());
    collectVec(clip.transform.scale.keyframes());
    collectVec(clip.transform.positionX.keyframes());
    collectVec(clip.transform.positionY.keyframes());
    collectVec(clip.transform.scaleX.keyframes());
    collectVec(clip.transform.scaleY.keyframes());
    collectVec(clip.transform.rotationDegrees.keyframes());
    collectVec(clip.transform.rotateXDegrees.keyframes());
    collectVec(clip.transform.rotateYDegrees.keyframes());
    collectVec(clip.transform.zDepthOffset.keyframes());
    collectVec(clip.transform.anchor.keyframes());
    collectVec(clip.transform.crop.left.keyframes());
    collectVec(clip.transform.crop.top.keyframes());
    collectVec(clip.transform.crop.right.keyframes());
    collectVec(clip.transform.crop.bottom.keyframes());
    collectVec(clip.audioSettings.gainDb.keyframes());
    collectVec(clip.audioSettings.pan.keyframes());

    std::sort(times.begin(), times.end());
    const RationalTime dedupEps{500, kMicrosecondRate}; // 0.5 ms deduplication tolerance
    std::vector<RationalTime> uniqueTimes;
    uniqueTimes.reserve(times.size());
    for (const RationalTime& t : times) {
        if (uniqueTimes.empty() || (t - uniqueTimes.back()) > dedupEps) {
            uniqueTimes.push_back(t);
        }
    }
    return uniqueTimes;
}

void setChannelValueAtTime(Clip& clip,
                           KeyframeChannelId channel,
                           const RationalTime& localTime,
                           float value,
                           const RationalTime& matchTolerance) {
    const auto& spec = keyframeChannelSpec(channel);
    const float clampedVal = std::clamp(value, spec.minValue, spec.maxValue);
    const RationalTime clampedTime = clampToClipBounds(clip, localTime);

    if (!isChannelAnimated(clip, channel)) {
        AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
        prop.setStaticValue(clampedVal);
        syncTransformStaticPairAfterEdit(clip, channel, clampedVal);
        return;
    }

    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (const auto hit = findChannelKeyframeAt(clip, channel, clampedTime, matchTolerance);
        hit.has_value()) {
        std::vector<Keyframe<float>> kfs = prop.keyframes();
        kfs[*hit].value = clampedVal;
        prop.setKeyframes(std::move(kfs));
        prop.recomputeSmoothTangents();
        return;
    }

    Keyframe<float> newKf;
    newKf.time = clampedTime;
    newKf.value = clampedVal;
    newKf.interpolation = InterpolationMode::Bezier;
    newKf.tangentMode = TangentMode::Smooth;
    prop.upsertKeyframe(std::move(newKf));
    prop.recomputeSmoothTangents();
}

std::size_t upsertChannelKeyframe(Clip& clip, KeyframeChannelId channel, Keyframe<float> kf) {
    const auto& spec = keyframeChannelSpec(channel);
    kf.time = clampToClipBounds(clip, kf.time);
    kf.value = std::clamp(kf.value, spec.minValue, spec.maxValue);
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    const std::size_t idx = prop.upsertKeyframe(std::move(kf));
    prop.recomputeSmoothTangents();
    return idx;
}

bool toggleChannelKeyframeAtTime(Clip& clip,
                                 KeyframeChannelId channel,
                                 const RationalTime& localTime,
                                 const RationalTime& tolerance) {
    const RationalTime clampedTime = clampToClipBounds(clip, localTime);
    if (const auto hit = findChannelKeyframeAt(clip, channel, clampedTime, tolerance);
        hit.has_value()) {
        (void)removeChannelKeyframes(clip, channel, {*hit});
        return false;
    }

    const float currentVal = evaluateChannelValue(clip, channel, clampedTime);
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    prop.setStaticValue(currentVal);
    Keyframe<float> kf;
    kf.time = clampedTime;
    kf.value = currentVal;
    kf.interpolation = InterpolationMode::Bezier;
    kf.tangentMode = TangentMode::Smooth;
    prop.upsertKeyframe(std::move(kf));
    prop.recomputeSmoothTangents();
    return true;
}

Result<void> removeChannelKeyframes(Clip& clip,
                                    KeyframeChannelId channel,
                                    const std::vector<std::size_t>& indices) {
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (!prop.isAnimated()) {
        return Result<void>::ok();
    }

    const auto sorted = normalizeUniqueIndices(indices, prop.keyframeCount());
    if (sorted.empty()) {
        return Err(ErrorCode::InvalidArgument, "No valid keyframe indices selected for removal");
    }

    const auto& oldKfs = prop.keyframes();
    if (sorted.size() >= oldKfs.size()) {
        // Removing the last keyframe cleanly reverts to static fast-path!
        const float revertVal = oldKfs[sorted.back()].value;
        prop.clearKeyframes();
        prop.setStaticValue(revertVal);
        syncTransformStaticPairAfterEdit(clip, channel, revertVal);
        return Result<void>::ok();
    }

    std::unordered_set<std::size_t> dropSet(sorted.begin(), sorted.end());
    std::vector<Keyframe<float>> kept;
    kept.reserve(oldKfs.size() - sorted.size());
    for (std::size_t i = 0; i < oldKfs.size(); ++i) {
        if (!dropSet.contains(i)) {
            kept.push_back(oldKfs[i]);
        }
    }
    prop.setKeyframes(std::move(kept));
    prop.recomputeSmoothTangents();
    return Result<void>::ok();
}

Result<KeyframeMoveResult> moveChannelKeyframes(Clip& clip,
                                                KeyframeChannelId channel,
                                                const std::vector<std::size_t>& selectedIndices,
                                                const RationalTime& deltaTime,
                                                float deltaValue) {
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (!prop.isAnimated()) {
        return Err(ErrorCode::InvalidState, "Cannot move keyframes on a static property");
    }

    const auto sel = normalizeUniqueIndices(selectedIndices, prop.keyframeCount());
    if (sel.empty()) {
        return Err(ErrorCode::InvalidArgument, "No valid keyframes selected to move");
    }

    std::vector<Keyframe<float>> kfs = prop.keyframes();
    std::unordered_set<std::size_t> selSet(sel.begin(), sel.end());

    const Rational rate = deltaTime.isValid() ? deltaTime.rate() : effectiveClipRate(clip);
    const RationalTime zero{0, rate};
    const RationalTime maxTime =
        (clip.duration.value() > 0) ? clip.duration : kfs.back().time;
    const RationalTime minGap = minimumCollisionGap(clip);

    // Compute uniform allowed `[minDelta, maxDelta]` across all selected keyframes:
    //   1. Clamped within `[0, clip.duration]`
    //   2. Bounded by adjacent unselected keyframes (`>= prevUnselected + minGap` and `<= nextUnselected - minGap`)
    RationalTime minAllowed = zero - maxTime;
    RationalTime maxAllowed = maxTime;

    for (std::size_t idx : sel) {
        const RationalTime curT = kfs[idx].time;
        minAllowed = std::max(minAllowed, zero - curT);
        maxAllowed = std::min(maxAllowed, maxTime - curT);

        // Find nearest unselected keyframe to the left
        for (std::size_t left = idx; left > 0; --left) {
            const std::size_t cand = left - 1U;
            if (!selSet.contains(cand)) {
                const RationalTime minPos = kfs[cand].time + minGap;
                minAllowed = std::max(minAllowed, minPos - curT);
                break;
            }
        }
        // Find nearest unselected keyframe to the right
        for (std::size_t right = idx + 1U; right < kfs.size(); ++right) {
            if (!selSet.contains(right)) {
                const RationalTime maxPos = kfs[right].time - minGap;
                maxAllowed = std::min(maxAllowed, maxPos - curT);
                break;
            }
        }
    }

    if (minAllowed > maxAllowed) {
        minAllowed = zero;
        maxAllowed = zero;
    }

    const RationalTime effectiveDeltaTime = std::clamp(deltaTime, minAllowed, maxAllowed);
    const auto& spec = keyframeChannelSpec(channel);

    float actualValueDelta = 0.0f;
    bool recordedDelta = false;
    for (std::size_t idx : sel) {
        const Rational targetRate =
            (kfs[idx].time.rate() == effectiveDeltaTime.rate()) ? kfs[idx].time.rate()
                                                                : kMicrosecondRate;
        kfs[idx].time = clampToClipBounds(
            clip, (kfs[idx].time + effectiveDeltaTime).rescaledTo(targetRate));
        const float oldVal = kfs[idx].value;
        kfs[idx].value = std::clamp(oldVal + deltaValue, spec.minValue, spec.maxValue);
        if (!recordedDelta) {
            actualValueDelta = kfs[idx].value - oldVal;
            recordedDelta = true;
        }
    }

    prop.setKeyframes(std::move(kfs));
    prop.recomputeSmoothTangents();

    return KeyframeMoveResult{
        sel, // Relative ordering is strictly preserved!
        effectiveDeltaTime,
        actualValueDelta,
    };
}

Result<std::vector<std::size_t>> scaleChannelKeyframesTime(
    Clip& clip,
    KeyframeChannelId channel,
    const std::vector<std::size_t>& selectedIndices,
    const RationalTime& anchorTime,
    double scaleFactor) {
    if (!std::isfinite(scaleFactor) || scaleFactor <= 1e-3) {
        return Err(ErrorCode::InvalidArgument, "Keyframe time-scale factor must be > 0");
    }

    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (!prop.isAnimated()) {
        return Err(ErrorCode::InvalidState, "Cannot time-scale keyframes on a static property");
    }

    const auto sel = normalizeUniqueIndices(selectedIndices, prop.keyframeCount());
    if (sel.size() < 2) {
        return sel;
    }

    std::vector<Keyframe<float>> kfs = prop.keyframes();
    std::unordered_set<std::size_t> selSet(sel.begin(), sel.end());

    const double anchorSec = std::clamp(
        anchorTime.toSecondsDouble(),
        0.0,
        std::max(0.0, clip.duration.toSecondsDouble()));
    const double clipDurSec = std::max(0.0, clip.duration.toSecondsDouble());
    const double minGapSec = minimumCollisionGap(clip).toSecondsDouble();

    // Clamp `effectiveFactor` so every selected keyframe remains inside `[0, clipDurSec]`
    // and respects unselected boundary neighbors while preserving exact relative spacing!
    double maxFactor = scaleFactor;
    double minFactor = 0.0;
    for (std::size_t idx : sel) {
        const double tSec = kfs[idx].time.toSecondsDouble();
        const double rel = tSec - anchorSec;
        if (rel > 1e-7 && clipDurSec > anchorSec) {
            maxFactor = std::min(maxFactor, (clipDurSec - anchorSec) / rel);
        } else if (rel < -1e-7 && anchorSec > 0.0) {
            maxFactor = std::min(maxFactor, (0.0 - anchorSec) / rel);
        }

        // Bound against nearest unselected neighbors
        for (std::size_t left = idx; left > 0; --left) {
            const std::size_t cand = left - 1U;
            if (!selSet.contains(cand)) {
                const double boundSec = kfs[cand].time.toSecondsDouble() + minGapSec;
                if (rel < -1e-7 && boundSec < anchorSec) {
                    maxFactor = std::min(maxFactor, (boundSec - anchorSec) / rel);
                } else if (rel > 1e-7 && boundSec > anchorSec) {
                    minFactor = std::max(minFactor, (boundSec - anchorSec) / rel);
                }
                break;
            }
        }
        for (std::size_t right = idx + 1U; right < kfs.size(); ++right) {
            if (!selSet.contains(right)) {
                const double boundSec = kfs[right].time.toSecondsDouble() - minGapSec;
                if (rel > 1e-7 && boundSec > anchorSec) {
                    maxFactor = std::min(maxFactor, (boundSec - anchorSec) / rel);
                } else if (rel < -1e-7 && boundSec < anchorSec) {
                    minFactor = std::max(minFactor, (boundSec - anchorSec) / rel);
                }
                break;
            }
        }
    }

    double effectiveFactor = std::clamp(scaleFactor, std::max(1e-3, minFactor), std::max(1e-3, maxFactor));
    // Ensure adjacent selected keyframes stay separated by at least `minGapSec`
    for (std::size_t k = 0; k + 1U < sel.size(); ++k) {
        const double dtSel =
            kfs[sel[k + 1U]].time.toSecondsDouble() - kfs[sel[k]].time.toSecondsDouble();
        if (dtSel > 1e-9 && dtSel * effectiveFactor < minGapSec) {
            effectiveFactor = std::max(effectiveFactor, minGapSec / dtSel);
        }
    }

    const Rational clipRate = effectiveClipRate(clip);
    for (std::size_t idx : sel) {
        const double oldSec = kfs[idx].time.toSecondsDouble();
        const double newSec = std::clamp(anchorSec + (oldSec - anchorSec) * effectiveFactor,
                                         0.0,
                                         clipDurSec > 0.0 ? clipDurSec : 1e9);

        // Snap cleanly to exact `clipRate` frame ticks when within 0.05 us, else store exact microseconds
        const double exactFrames = newSec * clipRate.toDouble();
        const auto roundedFrame = static_cast<std::int64_t>(std::llround(exactFrames));
        const RationalTime frameCand{roundedFrame, clipRate};
        if (std::abs(frameCand.toSecondsDouble() - newSec) < 5e-8) {
            kfs[idx].time = frameCand;
        } else {
            const auto usTicks = static_cast<std::int64_t>(std::llround(newSec * 1000000.0));
            kfs[idx].time = RationalTime{usTicks, kMicrosecondRate};
        }

        // Proportionally scale horizontal Bezier tangent offsets (`dtSeconds`)
        kfs[idx].inTangent.x = static_cast<float>(kfs[idx].inTangent.x * effectiveFactor);
        kfs[idx].outTangent.x = static_cast<float>(kfs[idx].outTangent.x * effectiveFactor);
    }

    prop.setKeyframes(std::move(kfs));
    prop.recomputeSmoothTangents();
    return sel;
}

Result<void> setChannelKeyframeInterpolation(Clip& clip,
                                             KeyframeChannelId channel,
                                             const std::vector<std::size_t>& indices,
                                             InterpolationMode mode) {
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (!prop.isAnimated()) {
        return Err(ErrorCode::InvalidState, "Channel has no keyframes");
    }
    const auto sel = normalizeUniqueIndices(indices, prop.keyframeCount());
    if (sel.empty()) {
        return Err(ErrorCode::InvalidArgument, "No valid keyframe indices specified");
    }
    for (std::size_t idx : sel) {
        prop.setKeyframeInterpolation(idx, mode);
    }
    prop.recomputeSmoothTangents();
    return Result<void>::ok();
}

Result<void> setChannelKeyframeTangentMode(Clip& clip,
                                           KeyframeChannelId channel,
                                           const std::vector<std::size_t>& indices,
                                           TangentMode mode) {
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (!prop.isAnimated()) {
        return Err(ErrorCode::InvalidState, "Channel has no keyframes");
    }
    const auto sel = normalizeUniqueIndices(indices, prop.keyframeCount());
    if (sel.empty()) {
        return Err(ErrorCode::InvalidArgument, "No valid keyframe indices specified");
    }
    for (std::size_t idx : sel) {
        prop.setKeyframeTangentMode(idx, mode);
    }
    return Result<void>::ok();
}

Result<void> setChannelKeyframeTangentHandle(Clip& clip,
                                             KeyframeChannelId channel,
                                             std::size_t keyframeIndex,
                                             bool editedOutHandle,
                                             Vec2 handleOffset,
                                             bool promoteSmoothToAlignedOnDrag) {
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (keyframeIndex >= prop.keyframeCount()) {
        return Err(ErrorCode::OutOfRange, "Keyframe index out of range");
    }

    if (promoteSmoothToAlignedOnDrag) {
        std::vector<Keyframe<float>> kfs = prop.keyframes();
        if (editedOutHandle) {
            kfs[keyframeIndex].interpolation = InterpolationMode::Bezier;
        } else if (keyframeIndex > 0U &&
                   kfs[keyframeIndex - 1U].interpolation == InterpolationMode::Linear) {
            const double dt = std::max(
                1e-4,
                kfs[keyframeIndex].time.toSecondsDouble() -
                    kfs[keyframeIndex - 1U].time.toSecondsDouble());
            const float dv = kfs[keyframeIndex].value - kfs[keyframeIndex - 1U].value;
            kfs[keyframeIndex - 1U].interpolation = InterpolationMode::Bezier;
            if (kfs[keyframeIndex - 1U].tangentMode == TangentMode::Smooth) {
                kfs[keyframeIndex - 1U].tangentMode = TangentMode::Broken;
            }
            kfs[keyframeIndex - 1U].outTangent =
                Vec2{static_cast<float>(dt / 3.0), dv / 3.0f};
        }
        if (kfs[keyframeIndex].tangentMode == TangentMode::Smooth) {
            kfs[keyframeIndex].tangentMode = TangentMode::Aligned;
        }
        prop.setKeyframes(std::move(kfs));
    }

    const auto& curKf = prop.keyframes()[keyframeIndex];
    const Vec2 newIn = editedOutHandle ? curKf.inTangent : handleOffset;
    const Vec2 newOut = editedOutHandle ? handleOffset : curKf.outTangent;
    prop.setKeyframeTangents(keyframeIndex, newIn, newOut, editedOutHandle);
    return Result<void>::ok();
}

Result<void> applyChannelEasingPreset(Clip& clip,
                                      KeyframeChannelId channel,
                                      const std::vector<std::size_t>& selectedIndices,
                                      EasingPreset preset) {
    AnimatableProperty<float>& prop = mutableScalarProperty(clip, channel);
    if (!prop.isAnimated()) {
        return Err(ErrorCode::InvalidState, "Channel has no keyframes");
    }

    std::vector<Keyframe<float>> kfs = prop.keyframes();
    std::vector<std::size_t> targets = normalizeUniqueIndices(selectedIndices, kfs.size());
    if (targets.empty()) {
        targets.resize(kfs.size());
        for (std::size_t i = 0; i < kfs.size(); ++i) {
            targets[i] = i;
        }
    }

    if (preset == EasingPreset::Linear || preset == EasingPreset::Hold) {
        const InterpolationMode mode =
            (preset == EasingPreset::Hold) ? InterpolationMode::Hold : InterpolationMode::Linear;
        for (std::size_t idx : targets) {
            kfs[idx].interpolation = mode;
        }
        prop.setKeyframes(std::move(kfs));
        return Result<void>::ok();
    }

    // Bezier easing presets (`EaseIn`, `EaseOut`, `EaseInOut`) operate on segments `[segIdx, segIdx + 1]`
    std::unordered_set<std::size_t> segIndices;
    if (targets.size() >= 2) {
        for (std::size_t k = 0; k + 1U < targets.size(); ++k) {
            if (targets[k + 1U] == targets[k] + 1U) {
                segIndices.insert(targets[k]);
            }
        }
    }
    if (segIndices.empty()) {
        for (std::size_t idx : targets) {
            if (idx + 1U < kfs.size()) {
                segIndices.insert(idx);
            } else if (idx > 0U) {
                segIndices.insert(idx - 1U);
            }
        }
    }

    for (std::size_t i : segIndices) {
        Keyframe<float>& k0 = kfs[i];
        Keyframe<float>& k1 = kfs[i + 1U];
        const float dt = static_cast<float>(
            std::max(1e-4, k1.time.toSecondsDouble() - k0.time.toSecondsDouble()));
        const float dv = k1.value - k0.value;

        k0.interpolation = InterpolationMode::Bezier;
        if (k0.tangentMode == TangentMode::Smooth) {
            k0.tangentMode = TangentMode::Broken;
        }
        if (k1.tangentMode == TangentMode::Smooth) {
            k1.tangentMode = TangentMode::Broken;
        }

        switch (preset) {
            case EasingPreset::EaseIn:
                // Slow acceleration out of k0 (zero initial slope), brisk arrival into k1
                k0.outTangent = Vec2{0.42f * dt, 0.0f};
                k1.inTangent = Vec2{-0.25f * dt, -0.25f * dv};
                break;
            case EasingPreset::EaseOut:
                // Brisk launch out of k0, smooth zero-slope landing into k1
                k0.outTangent = Vec2{0.25f * dt, 0.25f * dv};
                k1.inTangent = Vec2{-0.42f * dt, 0.0f};
                break;
            case EasingPreset::EaseInOut:
            default:
                // Classic S-curve: zero slope at both endpoints, peak speed at midpoint
                k0.outTangent = Vec2{0.42f * dt, 0.0f};
                k1.inTangent = Vec2{-0.42f * dt, 0.0f};
                break;
        }
    }

    prop.setKeyframes(std::move(kfs));
    prop.recomputeSmoothTangents();
    return Result<void>::ok();
}

// ============================================================================
// Custom Spatial Motion Path Waypoint & Curve Helpers (Step B)
// ============================================================================

std::vector<MotionPathWaypoint> collectMotionPathWaypoints(const Clip& clip) {
    std::vector<RationalTime> rawTimes;
    auto pushValid = [&](const auto& kfs) {
        for (const auto& kf : kfs) {
            if (!kf.time.isNegative() &&
                (clip.duration.value() <= 0 || kf.time <= clip.duration)) {
                rawTimes.push_back(kf.time);
            }
        }
    };

    pushValid(clip.transform.positionX.keyframes());
    pushValid(clip.transform.positionY.keyframes());
    if (!clip.transform.positionX.isAnimated() && !clip.transform.positionY.isAnimated()) {
        pushValid(clip.transform.position.keyframes());
    }

    if (rawTimes.empty()) {
        return {};
    }

    std::sort(rawTimes.begin(), rawTimes.end());
    const RationalTime dedupTol{1000, kMicrosecondRate}; // 1 ms merge tolerance
    std::vector<RationalTime> mergedTimes;
    mergedTimes.reserve(rawTimes.size());
    for (const RationalTime& t : rawTimes) {
        if (mergedTimes.empty() || (t - mergedTimes.back()) > dedupTol) {
            mergedTimes.push_back(t);
        }
    }

    std::vector<MotionPathWaypoint> waypoints;
    waypoints.reserve(mergedTimes.size());
    for (const RationalTime& wt : mergedTimes) {
        MotionPathWaypoint wp;
        wp.localTime = wt;
        wp.position = clip.transform.evaluatePosition(wt);
        wp.hasExplicitX =
            findChannelKeyframeAt(clip, KeyframeChannelId::PositionX, wt, dedupTol).has_value();
        wp.hasExplicitY =
            findChannelKeyframeAt(clip, KeyframeChannelId::PositionY, wt, dedupTol).has_value();
        waypoints.push_back(wp);
    }
    return waypoints;
}

std::vector<Vec2> sampleMotionPathCurve(const Clip& clip, std::size_t samplesPerSpan) {
    const auto waypoints = collectMotionPathWaypoints(clip);
    if (waypoints.size() < 2U) {
        return {};
    }

    const std::size_t steps = std::clamp<std::size_t>(samplesPerSpan, 2U, 64U);
    std::vector<Vec2> samples;
    samples.reserve((waypoints.size() - 1U) * steps + 1U);

    for (std::size_t seg = 0; seg + 1U < waypoints.size(); ++seg) {
        const double t0 = waypoints[seg].localTime.toSecondsDouble();
        const double t1 = waypoints[seg + 1U].localTime.toSecondsDouble();
        const std::size_t limit = (seg + 2U == waypoints.size()) ? steps : (steps - 1U);
        for (std::size_t k = 0; k <= limit; ++k) {
            RationalTime sampleT = waypoints[seg].localTime;
            if (k == steps) {
                sampleT = waypoints[seg + 1U].localTime;
            } else if (k > 0U) {
                const double u = static_cast<double>(k) / static_cast<double>(steps);
                const double tSec = t0 + (t1 - t0) * u;
                sampleT = RationalTime{static_cast<std::int64_t>(std::llround(tSec * 1000000.0)),
                                       kMicrosecondRate};
            }
            samples.push_back(clip.transform.evaluatePosition(sampleT));
        }
    }
    return samples;
}

Result<void> moveMotionPathWaypoint(Clip& clip,
                                    std::size_t waypointIndex,
                                    Vec2 newPosition) {
    const auto waypoints = collectMotionPathWaypoints(clip);
    if (waypointIndex >= waypoints.size()) {
        return Err(ErrorCode::OutOfRange, "Motion path waypoint index out of range");
    }

    const RationalTime targetTime = waypoints[waypointIndex].localTime;
    const RationalTime matchTol{1500, kMicrosecondRate};

    const KeyframeChannelSpec& specX = keyframeChannelSpec(KeyframeChannelId::PositionX);
    const KeyframeChannelSpec& specY = keyframeChannelSpec(KeyframeChannelId::PositionY);
    const float clampedX = std::clamp(newPosition.x, specX.minValue, specX.maxValue);
    const float clampedY = std::clamp(newPosition.y, specY.minValue, specY.maxValue);

    promoteUnifiedVec2IfNeeded(
        clip.transform.position, clip.transform.positionX, clip.transform.positionY);

    auto upsertSmoothOrUpdateAt = [&](KeyframeChannelId ch, float val) {
        AnimatableProperty<float>& prop = mutableScalarProperty(clip, ch);
        if (!prop.isAnimated()) {
            // Seed current static value at every existing waypoint before setting `targetTime`
            const float baseVal = prop.staticValue();
            std::vector<Keyframe<float>> seeded;
            seeded.reserve(waypoints.size());
            for (const auto& wp : waypoints) {
                seeded.push_back(Keyframe<float>{
                    wp.localTime,
                    baseVal,
                    InterpolationMode::Bezier,
                    TangentMode::Smooth,
                });
            }
            prop.setKeyframes(std::move(seeded));
        }
        std::vector<Keyframe<float>> kfs = prop.keyframes();
        bool updatedExisting = false;
        for (auto& kf : kfs) {
            if (absTimeDiff(kf.time, targetTime) <= matchTol) {
                kf.value = val;
                updatedExisting = true;
                break;
            }
        }
        if (!updatedExisting) {
            kfs.push_back(Keyframe<float>{
                targetTime,
                val,
                InterpolationMode::Bezier,
                TangentMode::Smooth,
            });
        }
        prop.setKeyframes(std::move(kfs));
        prop.recomputeSmoothTangents();
    };

    upsertSmoothOrUpdateAt(KeyframeChannelId::PositionX, clampedX);
    upsertSmoothOrUpdateAt(KeyframeChannelId::PositionY, clampedY);
    return Result<void>::ok();
}

} // namespace cutpro::core
