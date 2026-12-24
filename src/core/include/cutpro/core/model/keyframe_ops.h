#pragma once

#include <cutpro/core/model/clip.h>
#include <cutpro/core/result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace cutpro::core {

// Unified scalar clip animation channel identifiers (Phase 4 Step 4.2).
enum class KeyframeChannelId : std::uint8_t {
    Opacity = 0,
    PositionX = 1,
    PositionY = 2,
    ScaleX = 3,
    ScaleY = 4,
    RotationDegrees = 5,
    CropLeft = 6,
    CropTop = 7,
    CropRight = 8,
    CropBottom = 9,
    AudioGainDb = 10,
    AudioPan = 11,
    RotateXDegrees = 12,
    RotateYDegrees = 13,
    ZDepthOffset = 14,
};

inline constexpr std::size_t kKeyframeChannelCount = 15U;

struct KeyframeChannelSpec {
    KeyframeChannelId id = KeyframeChannelId::Opacity;
    std::string_view key = "opacity";
    std::string_view displayName = "Opacity";
    std::string_view unitSuffix = "%";
    float defaultValue = 1.0f;
    float minValue = 0.0f;
    float maxValue = 1.0f;
    float displayScale = 100.0f; // UI multiplier (e.g. 100.0 for %, 1.0 for raw/dB/deg)
    bool isAudioChannel = false;
};

enum class EasingPreset : std::uint8_t {
    Linear = 0,
    Hold = 1,
    EaseIn = 2,
    EaseOut = 3,
    EaseInOut = 4,
};

struct KeyframeMoveResult {
    std::vector<std::size_t> updatedSelectedIndices;
    RationalTime appliedDeltaTime{0, kRate30};
    float appliedDeltaValue = 0.0f;
};

[[nodiscard]] std::span<const KeyframeChannelSpec, kKeyframeChannelCount>
allKeyframeChannelSpecs() noexcept;

[[nodiscard]] const KeyframeChannelSpec& keyframeChannelSpec(KeyframeChannelId channel) noexcept;

[[nodiscard]] std::optional<KeyframeChannelId> parseKeyframeChannelId(int rawCode) noexcept;

// Evaluates value & instantaneous speed (`dValue / dSeconds`) on `channel` at `localTime`.
[[nodiscard]] float evaluateChannelValue(const Clip& clip,
                                         KeyframeChannelId channel,
                                         const RationalTime& localTime);

[[nodiscard]] double evaluateChannelSpeed(const Clip& clip,
                                          KeyframeChannelId channel,
                                          const RationalTime& localTime);

[[nodiscard]] bool isChannelAnimated(const Clip& clip, KeyframeChannelId channel) noexcept;

[[nodiscard]] std::vector<Keyframe<float>> listChannelKeyframes(const Clip& clip,
                                                                KeyframeChannelId channel);

[[nodiscard]] std::optional<std::size_t> findChannelKeyframeAt(
    const Clip& clip,
    KeyframeChannelId channel,
    const RationalTime& localTime,
    const RationalTime& tolerance = RationalTime{0, kRate30});

[[nodiscard]] std::optional<RationalTime> findPrevChannelKeyframeTime(
    const Clip& clip,
    KeyframeChannelId channel,
    const RationalTime& localTime);

[[nodiscard]] std::optional<RationalTime> findNextChannelKeyframeTime(
    const Clip& clip,
    KeyframeChannelId channel,
    const RationalTime& localTime);

// Collects sorted, deduplicated keyframe timestamps (clamped/within `[0, clip.duration]`)
// across all animated properties on `clip` for lightweight timeline diamond rendering.
[[nodiscard]] std::vector<RationalTime> collectAllClipKeyframeTimes(const Clip& clip);

// Updates static value when unanimated, or updates/inserts a keyframe at `localTime` when animated.
void setChannelValueAtTime(Clip& clip,
                           KeyframeChannelId channel,
                           const RationalTime& localTime,
                           float value,
                           const RationalTime& matchTolerance = RationalTime{1, Rational{2000, 1}});

// Inserts or updates an explicit scalar keyframe on `channel` (clamping time to `[0, clip.duration]`).
std::size_t upsertChannelKeyframe(Clip& clip, KeyframeChannelId channel, Keyframe<float> kf);

// Toggles a keyframe at `localTime` (within `tolerance`).
// Returns `true` if a keyframe was added, `false` if an existing keyframe was removed.
// Removing the last keyframe cleanly reverts the channel to its static fast-path value.
bool toggleChannelKeyframeAtTime(
    Clip& clip,
    KeyframeChannelId channel,
    const RationalTime& localTime,
    const RationalTime& tolerance = RationalTime{1, Rational{120, 1}});

// Removes selected keyframe indices. When the last keyframe is removed, reverts the property
// to its static fast-path holding the last evaluated value.
[[nodiscard]] Result<void> removeChannelKeyframes(Clip& clip,
                                                  KeyframeChannelId channel,
                                                  const std::vector<std::size_t>& indices);

// Moves one or more selected keyframes by `(deltaTime, deltaValue)`, clamping uniformly to
// `[0, clip.duration]` and preventing timestamp collisions with unselected keyframes while
// preserving relative spacing between selected keyframes.
[[nodiscard]] Result<KeyframeMoveResult> moveChannelKeyframes(
    Clip& clip,
    KeyframeChannelId channel,
    const std::vector<std::size_t>& selectedIndices,
    const RationalTime& deltaTime,
    float deltaValue);

// Proportionally stretches/compresses selected keyframes around `anchorTime` by `scaleFactor > 0`,
// clamping cleanly inside `[0, clip.duration]`, preventing unselected collisions, and scaling
// scalar horizontal Bezier tangent offsets (`dtSeconds`) proportionally.
[[nodiscard]] Result<std::vector<std::size_t>> scaleChannelKeyframesTime(
    Clip& clip,
    KeyframeChannelId channel,
    const std::vector<std::size_t>& selectedIndices,
    const RationalTime& anchorTime,
    double scaleFactor);

[[nodiscard]] Result<void> setChannelKeyframeInterpolation(
    Clip& clip,
    KeyframeChannelId channel,
    const std::vector<std::size_t>& indices,
    InterpolationMode mode);

[[nodiscard]] Result<void> setChannelKeyframeTangentMode(
    Clip& clip,
    KeyframeChannelId channel,
    const std::vector<std::size_t>& indices,
    TangentMode mode);

// Edits incoming (`editedOutHandle = false`) or outgoing (`editedOutHandle = true`) 2D Bezier
// tangent handle on `keyframeIndex`, enforcing `Smooth` / `Aligned` / `Broken` constraints.
// When `promoteSmoothToAlignedOnDrag == true`, dragging a `Smooth` handle promotes it to `Aligned`
// (and promotes `Hold`/`Linear` to `Bezier`) for intuitive interactive graph editing.
[[nodiscard]] Result<void> setChannelKeyframeTangentHandle(
    Clip& clip,
    KeyframeChannelId channel,
    std::size_t keyframeIndex,
    bool editedOutHandle,
    Vec2 handleOffset,
    bool promoteSmoothToAlignedOnDrag = false);

// Applies an easing preset (`Linear`, `Hold`, `EaseIn`, `EaseOut`, `EaseInOut`) to selected
// keyframes (or all segments on `channel` when `selectedIndices` is empty).
[[nodiscard]] Result<void> applyChannelEasingPreset(
    Clip& clip,
    KeyframeChannelId channel,
    const std::vector<std::size_t>& selectedIndices,
    EasingPreset preset);

// ---- Custom Spatial Motion Path Waypoint & Curve Helpers (Step B) ----

struct MotionPathWaypoint {
    RationalTime localTime{0, kRate30};
    Vec2 position{0.0f, 0.0f}; // Normalized sequence canvas offset `(posX, posY)`
    bool hasExplicitX = false;
    bool hasExplicitY = false;

    [[nodiscard]] friend bool operator==(const MotionPathWaypoint&,
                                         const MotionPathWaypoint&) noexcept = default;
};

// Collects sorted, deduplicated `(localTime, posX, posY)` waypoints across `PositionX`,
// `PositionY`, and legacy `Transform2D::position` keyframes within `[0, clip.duration]`.
[[nodiscard]] std::vector<MotionPathWaypoint> collectMotionPathWaypoints(const Clip& clip);

// Samples smooth spatial Bezier curve points `(posX, posY)` between the first and last
// `MotionPathWaypoint` on `clip` (`empty` when fewer than 2 waypoints exist).
[[nodiscard]] std::vector<Vec2> sampleMotionPathCurve(const Clip& clip,
                                                      std::size_t samplesPerSpan = 16);

// Atomically moves waypoint `waypointIndex` to `newPosition` on BOTH `PositionX` and `PositionY`
// (preserving Bezier interpolation & tangent modes on existing keyframes).
[[nodiscard]] Result<void> moveMotionPathWaypoint(Clip& clip,
                                                  std::size_t waypointIndex,
                                                  Vec2 newPosition);

} // namespace cutpro::core
