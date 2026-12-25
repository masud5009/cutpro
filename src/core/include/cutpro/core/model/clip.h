#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/animatable.h>
#include <cutpro/core/model/audio_model.h>
#include <cutpro/core/model/captions_and_templates.h>
#include <cutpro/core/model/clip_animation.h>
#include <cutpro/core/model/color_grade.h>
#include <cutpro/core/model/effects.h>
#include <cutpro/core/model/ids.h>
#include <cutpro/core/model/mask.h>
#include <cutpro/core/model/media_asset.h>
#include <cutpro/core/model/multicam.h>
#include <cutpro/core/model/smart_video.h>
#include <cutpro/core/model/time_remap.h>
#include <cutpro/core/model/transform.h>
#include <cutpro/core/model/vfx_effects.h>
#include <cutpro/core/time/time_range.h>

#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace cutpro::core {

struct MediaClipSource {
    AssetId assetId;

    [[nodiscard]] friend bool operator==(const MediaClipSource&,
                                         const MediaClipSource&) noexcept = default;
};

struct SequenceClipSource {
    SequenceId sequenceId;

    [[nodiscard]] friend bool operator==(const SequenceClipSource&,
                                         const SequenceClipSource&) noexcept = default;
};

struct AdjustmentLayerSource {
    [[nodiscard]] friend bool operator==(const AdjustmentLayerSource&,
                                         const AdjustmentLayerSource&) noexcept = default;
};

struct TextClipSource {
    std::string text;
    CaptionStyle style;
    std::optional<CaptionSegment> captionData;
    TextInOutAnimation inAnimation{};
    TextInOutAnimation outAnimation{};
    TextLoopAnimation loopAnimation{};

    [[nodiscard]] friend bool operator==(const TextClipSource&,
                                         const TextClipSource&) noexcept = default;
};

struct StickerClipSource {
    AssetId stickerAssetId;
    bool loopAnimation = true;
    std::string stickerId;          // Optional built-in ID (e.g. "builtin:rec_badge")
    std::filesystem::path filePath; // Optional direct UTF-8 file path to image/GIF/SVG/sprite JSON
    double playbackRate = 1.0;

    [[nodiscard]] friend bool operator==(const StickerClipSource&,
                                         const StickerClipSource&) noexcept = default;
};

struct SolidColorSource {
    ColorRGBA color{0.0f, 0.0f, 0.0f, 1.0f};

    [[nodiscard]] friend bool operator==(const SolidColorSource&,
                                         const SolidColorSource&) noexcept = default;
};

using ClipSource = std::variant<MediaClipSource,
                                SequenceClipSource,
                                AdjustmentLayerSource,
                                TextClipSource,
                                StickerClipSource,
                                SolidColorSource>;

// Per-clip AI Background Removal (`ONNX Runtime` + `.cpmt` R8 matte cache) settings
// (Step 3.2 — defaulted for backward-compatible `schemaVersion = 1` projects & templates).
struct BackgroundRemovalSettings {
    bool enabled = false;
    std::string modelId = "modnet-apache2";
    std::filesystem::path modelPath{};      // Optional custom `.onnx` file override
    std::filesystem::path matteCachePath{}; // Generated `.cpmt` compressed R8 matte file
    std::string matteCacheKey{};
    RationalTime matteSourceIn{0, Rational{30, 1}};
    RationalTime matteSourceDuration{0, Rational{30, 1}};
    std::uint64_t sourceFileSizeSnapshot = 0;
    std::int64_t sourceLastWriteTicksSnapshot = 0;
    float feather = 0.08f;    // [0.0 .. 1.0] soft edge transition
    float edgeExpand = 0.0f;  // [-1.0 .. +1.0] negative = choke/shrink, positive = expand
    bool invert = false;

    [[nodiscard]] friend bool operator==(const BackgroundRemovalSettings&,
                                         const BackgroundRemovalSettings&) noexcept = default;
};

struct Clip {
    ClipId id;
    std::string name;
    bool enabled = true;
    ClipSource source = SolidColorSource{};
    RationalTime timelineStart{0, Rational{30, 1}};
    RationalTime duration{0, Rational{30, 1}};
    RationalTime sourceIn{0, Rational{30, 1}};
    std::optional<LinkGroupId> linkGroupId;
    TimeRemap timeRemap;
    Transform2D transform;
    AnimatableProperty<float> opacity{1.0f};
    BlendMode blendMode = BlendMode::Normal;
    ClipInputColorSettings inputColor{};
    ColorGrade colorGrade;
    std::vector<Mask> masks;
    std::vector<EffectInstance> effects;
    AudioClipSettings audioSettings;
    BackgroundRemovalSettings backgroundRemoval{};
    StabilizationSettings stabilization{};
    ReframeSettings reframe{};
    VideoCleanupSettings cleanup{};
    ObjectRemovalSettings objectRemoval{};
    VideoBeautySettings beauty{};
    VideoRelightSettings relight{};
    std::optional<ObjectFollow> follow;
    ClipAnimationSettings animation{};
    std::optional<MulticamClipRef> multicam;

    [[nodiscard]] TimeRange timelineRange() const noexcept {
        return TimeRange{timelineStart, duration};
    }

    [[nodiscard]] RationalTime mapToSourceTime(const RationalTime& clipLocalTime) const {
        return timeRemap.mapToSourceTime(clipLocalTime, sourceIn, duration);
    }

    [[nodiscard]] RationalTime mapToExactSourceTime(const RationalTime& clipLocalTime) const {
        return timeRemap.mapToExactSourceTime(clipLocalTime, sourceIn, duration);
    }

    [[nodiscard]] RationalTime mapSourceTimeToClipTime(
        const RationalTime& absoluteSourceTime) const {
        return timeRemap.mapSourceTimeToClipTime(absoluteSourceTime - sourceIn, duration);
    }

    [[nodiscard]] friend bool operator==(const Clip&, const Clip&) noexcept = default;
};

// Captures `(fileSize, lastWriteTimeTicks)` for `filePath` (returns `{0, 0}` if missing/virtual).
[[nodiscard]] std::pair<std::uint64_t, std::int64_t> captureMediaFileSignature(
    const std::filesystem::path& filePath) noexcept;

// Computes the required `[sourceStart, sourceStart + sourceDuration)` span in media coordinates
// needed to cover `clip` across its current `sourceIn`, `duration`, and `timeRemap`.
[[nodiscard]] TimeRange computeRequiredMatteSourceSpan(const Clip& clip);

// Pure invalidation helper: returns `true` iff `clip.backgroundRemoval` has a generated `.cpmt`
// matte on disk whose `[matteSourceIn, matteSourceIn + matteSourceDuration)` span covers `clip`'s
// current trimmed/remapped source window, matches `expectedModelId` (when non-empty), and matches
// `asset.filePath`'s current size & modification timestamp on disk.
[[nodiscard]] bool isMatteCacheValidForClip(const Clip& clip,
                                            const MediaAsset& asset,
                                            std::string_view expectedModelId = {});

// Resolves a clip's effective input colour conversion (`MediaAsset` setting + metadata + clip override).
[[nodiscard]] inline EvaluatedInputColor resolveClipInputColor(
    const MediaAsset* asset,
    const ClipInputColorSettings& clipSettings) noexcept {
    const InputColorProfile assetSetting =
        (asset != nullptr) ? asset->inputColorProfile : InputColorProfile::Rec709;
    const InputColorProfile detected =
        (asset != nullptr && asset->video.has_value()) ? asset->video->detectedColorProfile
                                                       : InputColorProfile::Rec709;
    return resolveEffectiveInputColor(assetSetting, detected, clipSettings);
}

} // namespace cutpro::core
