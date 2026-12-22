#pragma once

#include <cutpro/core/math/cubic_bezier.h>
#include <cutpro/core/math/vec.h>
#include <cutpro/core/time/rational_time.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

namespace cutpro::core {

enum class InterpolationMode : std::uint8_t {
    Hold = 0,
    Linear = 1,
    Bezier = 2,
};

enum class TangentMode : std::uint8_t {
    Smooth = 0,
    Aligned = 1,
    Broken = 2,
};

template <typename T>
struct Keyframe {
    RationalTime time{0, Rational{1, 1}};
    T value{};
    InterpolationMode interpolation = InterpolationMode::Linear;
    TangentMode tangentMode = TangentMode::Smooth;
    // For scalar T (float/double): { dtSecondsOffset (<=0 for in, >=0 for out), dvOffset }
    // For composite T (Vec2/ColorRGBA/BezierPath): normalized temporal easing offsets from (0,0)/(1,1)
    Vec2 inTangent{-0.333333f, 0.0f};
    Vec2 outTangent{0.333333f, 0.0f};

    [[nodiscard]] friend bool operator==(const Keyframe&, const Keyframe&) noexcept = default;
};

template <typename T>
class AnimatableProperty {
public:
    AnimatableProperty() = default;
    explicit AnimatableProperty(T initialStaticValue) : staticValue_(std::move(initialStaticValue)) {}

    [[nodiscard]] const T& staticValue() const noexcept { return staticValue_; }
    void setStaticValue(T val) { staticValue_ = std::move(val); }

    [[nodiscard]] bool isAnimated() const noexcept { return !keyframes_.empty(); }
    [[nodiscard]] std::size_t keyframeCount() const noexcept { return keyframes_.size(); }
    [[nodiscard]] const std::vector<Keyframe<T>>& keyframes() const noexcept { return keyframes_; }

    void clearKeyframes() noexcept { keyframes_.clear(); }

    void setKeyframes(std::vector<Keyframe<T>> frames) {
        std::stable_sort(frames.begin(),
                         frames.end(),
                         [](const Keyframe<T>& a, const Keyframe<T>& b) noexcept {
                             return a.time < b.time;
                         });
        keyframes_.clear();
        keyframes_.reserve(frames.size());
        for (Keyframe<T>& kf : frames) {
            if (!keyframes_.empty() && keyframes_.back().time == kf.time) {
                keyframes_.back() = std::move(kf);
            } else {
                keyframes_.push_back(std::move(kf));
            }
        }
    }

    std::size_t upsertKeyframe(Keyframe<T> kf) {
        const auto it = std::lower_bound(
            keyframes_.begin(),
            keyframes_.end(),
            kf.time,
            [](const Keyframe<T>& existing, const RationalTime& targetTime) noexcept {
                return existing.time < targetTime;
            });
        if (it != keyframes_.end() && it->time == kf.time) {
            *it = std::move(kf);
            return static_cast<std::size_t>(std::distance(keyframes_.begin(), it));
        }
        const auto inserted = keyframes_.insert(it, std::move(kf));
        return static_cast<std::size_t>(std::distance(keyframes_.begin(), inserted));
    }

    bool removeKeyframeAt(const RationalTime& targetTime) {
        const auto it = std::lower_bound(
            keyframes_.begin(),
            keyframes_.end(),
            targetTime,
            [](const Keyframe<T>& existing, const RationalTime& t) noexcept {
                return existing.time < t;
            });
        if (it != keyframes_.end() && it->time == targetTime) {
            keyframes_.erase(it);
            return true;
        }
        return false;
    }

    // Updates tangents on a keyframe while enforcing Smooth / Aligned / Broken constraints
    void setKeyframeTangents(std::size_t index,
                             Vec2 newInTangent,
                             Vec2 newOutTangent,
                             bool editedOutHandle = true) {
        if (index >= keyframes_.size()) {
            return;
        }
        Keyframe<T>& kf = keyframes_[index];
        newInTangent.x = std::min(0.0f, newInTangent.x);
        newOutTangent.x = std::max(0.0f, newOutTangent.x);

        switch (kf.tangentMode) {
            case TangentMode::Broken:
                kf.inTangent = newInTangent;
                kf.outTangent = newOutTangent;
                break;

            case TangentMode::Aligned: {
                if (editedOutHandle) {
                    kf.outTangent = newOutTangent;
                    const float outLen =
                        std::hypot(newOutTangent.x, newOutTangent.y);
                    const float inLen = std::hypot(kf.inTangent.x, kf.inTangent.y);
                    if (outLen > 1e-6f && inLen > 1e-6f) {
                        const float scale = inLen / outLen;
                        kf.inTangent = Vec2{-newOutTangent.x * scale, -newOutTangent.y * scale};
                    } else {
                        kf.inTangent = newInTangent;
                    }
                } else {
                    kf.inTangent = newInTangent;
                    const float inLen = std::hypot(newInTangent.x, newInTangent.y);
                    const float outLen = std::hypot(kf.outTangent.x, kf.outTangent.y);
                    if (inLen > 1e-6f && outLen > 1e-6f) {
                        const float scale = outLen / inLen;
                        kf.outTangent = Vec2{-newInTangent.x * scale, -newInTangent.y * scale};
                    } else {
                        kf.outTangent = newOutTangent;
                    }
                }
                break;
            }

            case TangentMode::Smooth:
                recomputeSmoothTangentAt(index);
                break;
        }
    }

    void recomputeSmoothTangents() {
        for (std::size_t i = 0; i < keyframes_.size(); ++i) {
            if (keyframes_[i].tangentMode == TangentMode::Smooth) {
                recomputeSmoothTangentAt(i);
            }
        }
    }

    void setKeyframeInterpolation(std::size_t index, InterpolationMode mode) {
        if (index >= keyframes_.size()) {
            return;
        }
        keyframes_[index].interpolation = mode;
        if (mode == InterpolationMode::Bezier &&
            keyframes_[index].tangentMode == TangentMode::Smooth) {
            recomputeSmoothTangentAt(index);
        }
    }

    void setKeyframeTangentMode(std::size_t index, TangentMode mode) {
        if (index >= keyframes_.size()) {
            return;
        }
        Keyframe<T>& kf = keyframes_[index];
        kf.tangentMode = mode;
        if (mode == TangentMode::Smooth) {
            kf.interpolation = InterpolationMode::Bezier;
            recomputeSmoothTangentAt(index);
        } else if (mode == TangentMode::Aligned) {
            kf.interpolation = InterpolationMode::Bezier;
            const float outLen = std::hypot(kf.outTangent.x, kf.outTangent.y);
            const float inLen = std::hypot(kf.inTangent.x, kf.inTangent.y);
            if (outLen > 1e-6f && inLen > 1e-6f) {
                const float scale = inLen / outLen;
                kf.inTangent = Vec2{-kf.outTangent.x * scale, -kf.outTangent.y * scale};
            }
        }
    }

    [[nodiscard]] T evaluate(const RationalTime& localTime) const {
        if (keyframes_.empty()) {
            return staticValue_;
        }
        if (keyframes_.size() == 1 || localTime <= keyframes_.front().time) {
            return keyframes_.front().value;
        }
        if (localTime >= keyframes_.back().time) {
            return keyframes_.back().value;
        }

        const auto upper = std::upper_bound(
            keyframes_.begin(),
            keyframes_.end(),
            localTime,
            [](const RationalTime& t, const Keyframe<T>& kf) noexcept { return t < kf.time; });

        const auto idx = static_cast<std::size_t>(std::distance(keyframes_.begin(), upper) - 1);
        const Keyframe<T>& k0 = keyframes_[idx];
        const Keyframe<T>& k1 = keyframes_[idx + 1];

        if (k0.interpolation == InterpolationMode::Hold) {
            return k0.value;
        }

        const double t0 = k0.time.toSecondsDouble();
        const double t1 = k1.time.toSecondsDouble();
        const double dt = t1 - t0;
        if (dt <= 1e-12) {
            return k0.value;
        }

        const double tSec = localTime.toSecondsDouble();
        const double linearU = std::clamp((tSec - t0) / dt, 0.0, 1.0);

        if (k0.interpolation == InterpolationMode::Linear) {
            return lerpValue(k0.value, k1.value, linearU);
        }

        // InterpolationMode::Bezier
        if constexpr (std::is_floating_point_v<T>) {
            const double c1x = std::clamp(t0 + static_cast<double>(k0.outTangent.x), t0, t1);
            const double c1y =
                static_cast<double>(k0.value) + static_cast<double>(k0.outTangent.y);
            const double c2x = std::clamp(t1 + static_cast<double>(k1.inTangent.x), t0, t1);
            const double c2y =
                static_cast<double>(k1.value) + static_cast<double>(k1.inTangent.y);
            return static_cast<T>(CubicBezier::evaluateSegmentAtX(
                t0,
                static_cast<double>(k0.value),
                c1x,
                c1y,
                c2x,
                c2y,
                t1,
                static_cast<double>(k1.value),
                tSec));
        } else {
            const double x1 = std::clamp(static_cast<double>(k0.outTangent.x), 0.0, 1.0);
            const double y1 = static_cast<double>(k0.outTangent.y);
            const double x2 = std::clamp(1.0 + static_cast<double>(k1.inTangent.x), 0.0, 1.0);
            const double y2 = 1.0 + static_cast<double>(k1.inTangent.y);
            const double easedU = CubicBezier::evaluateUnitEasing(x1, y1, x2, y2, linearU);
            return lerpValue(k0.value, k1.value, easedU);
        }
    }

    // Evaluates instantaneous rate of change `dValue / dSeconds` for scalar `AnimatableProperty<T>`
    // (returns `0.0` when static, outside `[first, last]` keyframe range, or on `Hold` segments).
    [[nodiscard]] double evaluateDerivative(const RationalTime& localTime) const
        requires std::is_floating_point_v<T>
    {
        if (keyframes_.size() < 2) {
            return 0.0;
        }
        if (localTime < keyframes_.front().time || localTime > keyframes_.back().time) {
            return 0.0;
        }

        std::size_t idx = 0;
        if (localTime == keyframes_.back().time) {
            idx = keyframes_.size() - 2;
        } else {
            const auto upper = std::upper_bound(
                keyframes_.begin(),
                keyframes_.end(),
                localTime,
                [](const RationalTime& t, const Keyframe<T>& kf) noexcept { return t < kf.time; });
            idx = static_cast<std::size_t>(std::distance(keyframes_.begin(), upper) - 1);
        }

        const Keyframe<T>& k0 = keyframes_[idx];
        const Keyframe<T>& k1 = keyframes_[idx + 1];
        if (k0.interpolation == InterpolationMode::Hold) {
            return 0.0;
        }

        const double t0 = k0.time.toSecondsDouble();
        const double t1 = k1.time.toSecondsDouble();
        const double dt = t1 - t0;
        if (dt <= 1e-12) {
            return 0.0;
        }

        const double v0 = static_cast<double>(k0.value);
        const double v1 = static_cast<double>(k1.value);
        if (k0.interpolation == InterpolationMode::Linear) {
            return (v1 - v0) / dt;
        }

        const double c1x = std::clamp(t0 + static_cast<double>(k0.outTangent.x), t0, t1);
        const double c1y = v0 + static_cast<double>(k0.outTangent.y);
        const double c2x = std::clamp(t1 + static_cast<double>(k1.inTangent.x), t0, t1);
        const double c2y = v1 + static_cast<double>(k1.inTangent.y);
        const double tSec = std::clamp(localTime.toSecondsDouble(), t0, t1);
        return CubicBezier::evaluateSegmentSlopeAtX(t0, v0, c1x, c1y, c2x, c2y, t1, v1, tSec);
    }

    [[nodiscard]] double evaluateSpeed(const RationalTime& localTime) const
        requires std::is_floating_point_v<T>
    {
        return evaluateDerivative(localTime);
    }

    [[nodiscard]] friend bool operator==(const AnimatableProperty& lhs,
                                         const AnimatableProperty& rhs) noexcept = default;

private:
    void recomputeSmoothTangentAt(std::size_t index) {
        if (index >= keyframes_.size()) {
            return;
        }
        Keyframe<T>& kf = keyframes_[index];
        if constexpr (std::is_floating_point_v<T>) {
            const double tCurr = kf.time.toSecondsDouble();
            const double dtPrev =
                index > 0 ? std::max(0.0, tCurr - keyframes_[index - 1].time.toSecondsDouble())
                          : 0.0;
            const double dtNext =
                (index + 1 < keyframes_.size())
                    ? std::max(0.0, keyframes_[index + 1].time.toSecondsDouble() - tCurr)
                    : 0.0;

            double slope = 0.0;
            if (index > 0 && (index + 1) < keyframes_.size()) {
                const double dvPrev =
                    static_cast<double>(kf.value) - static_cast<double>(keyframes_[index - 1].value);
                const double dvNext =
                    static_cast<double>(keyframes_[index + 1].value) - static_cast<double>(kf.value);
                // Auto-flatten at local extrema AND apply Fritsch-Carlson monotonic clamp
                // so `Auto-Smooth` curves never overshoot peaks, valleys, or flat plateaus.
                if (dvPrev * dvNext > 0.0 && dtPrev > 1e-9 && dtNext > 1e-9) {
                    const double secPrev = dvPrev / dtPrev;
                    const double secNext = dvNext / dtNext;
                    const double rawSlope =
                        (static_cast<double>(keyframes_[index + 1].value) -
                         static_cast<double>(keyframes_[index - 1].value)) /
                        (dtPrev + dtNext);
                    const double maxMag =
                        3.0 * std::min(std::abs(secPrev), std::abs(secNext));
                    slope = std::clamp(rawSlope, -maxMag, maxMag);
                }
            }

            kf.inTangent = Vec2{
                static_cast<float>(-dtPrev / 3.0),
                static_cast<float>(-slope * (dtPrev / 3.0)),
            };
            kf.outTangent = Vec2{
                static_cast<float>(dtNext / 3.0),
                static_cast<float>(slope * (dtNext / 3.0)),
            };
        } else {
            kf.inTangent = Vec2{-0.333333f, 0.0f};
            kf.outTangent = Vec2{0.333333f, 0.0f};
        }
    }

    T staticValue_{};
    std::vector<Keyframe<T>> keyframes_;
};

} // namespace cutpro::core
