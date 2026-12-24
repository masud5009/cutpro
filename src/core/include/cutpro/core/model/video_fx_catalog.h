#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/clip.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

enum class VideoFxCategory : std::uint8_t {
    Glitch = 0,
    Blur = 1,
    Glow = 2,
    Motion = 3,
    Distort = 4,
    Retro = 5,
    Particles = 6,
    Cinematic = 7,
};

enum class VideoFxShaderPass : std::uint8_t {
    Stylize = 0,  // Compiled into `video_fx_stylize.frag` (modes 0..17)
    Overlays = 1, // Compiled into `video_fx_overlays.frag` (modes 0..11)
};

struct VideoFxSpec {
    std::string id;
    std::string displayName;
    VideoFxCategory category = VideoFxCategory::Glitch;
    bool isTrending = false;
    VideoFxShaderPass shaderPass = VideoFxShaderPass::Stylize;
    int shaderMode = 0;
    float defaultIntensity = 0.65f; // [0.0 .. 1.0]
    float defaultSpeed = 1.0f;      // [0.0 .. 3.0]
    std::string paramALabel = "Param A";
    float defaultParamA = 0.50f;    // [0.0 .. 1.0]
    std::string paramBLabel = "Param B";
    float defaultParamB = 0.50f;    // [0.0 .. 1.0]
    ColorRGBA accentColor{0.23f, 0.51f, 0.96f, 1.0f};
    std::string gradientStartHex = "#1E293B";
    std::string gradientEndHex = "#3B82F6";
    std::string keywords;           // Space-separated search keywords
};

struct VideoFxInstanceSettings {
    EffectId instanceId;
    std::string fxId;
    bool enabled = true;
    float intensity = 0.65f;
    float speed = 1.0f;
    float paramA = 0.50f;
    float paramB = 0.50f;
    ColorRGBA tintColor{0.23f, 0.51f, 0.96f, 1.0f};

    [[nodiscard]] friend bool operator==(const VideoFxInstanceSettings&,
                                         const VideoFxInstanceSettings&) noexcept = default;
};

struct EvaluatedVideoFx {
    EffectId instanceId;
    std::string fxId;
    VideoFxShaderPass shaderPass = VideoFxShaderPass::Stylize;
    int shaderMode = 0;
    float intensity = 0.0f;   // [0.0 .. 1.0]
    float speed = 1.0f;       // [0.0 .. 3.0]
    float paramA = 0.50f;     // [0.0 .. 1.0]
    float paramB = 0.50f;     // [0.0 .. 1.0]
    ColorRGBA tintColor{1.0f, 1.0f, 1.0f, 1.0f};
    float timeSeconds = 0.0f; // Deterministic `TimeRemap`-aware clip-local seconds
    const EffectInstance* sourceInstance = nullptr;
};

// Pure-C++20 catalog and stack manager for CutPro's 30 stackable procedural GPU Video Effects
// (`definitionId = "cutpro.video_fx"`, `schemaVersion = 1` backward-compatible).
class VideoFxCatalog {
public:
    static constexpr std::string_view kVideoFxDefinitionId = "cutpro.video_fx";

    [[nodiscard]] static const std::vector<VideoFxSpec>& builtInEffects();
    [[nodiscard]] static const VideoFxSpec* findEffect(std::string_view fxId) noexcept;
    [[nodiscard]] static std::string categoryName(VideoFxCategory category);

    // Filters `builtInEffects()` by UI category pill (`""` / `"All"`, `"Trending"`, `"Glitch"`,
    // `"Blur"`, `"Glow"`, `"Motion"`, `"Distort"`, `"Retro"`, `"Particles"`, `"Cinematic"`) and
    // case-insensitive `searchQuery` across `displayName`, `id`, category, and `keywords`.
    [[nodiscard]] static std::vector<const VideoFxSpec*> filterEffects(
        std::string_view categoryFilter,
        std::string_view searchQuery = {});

    // Computes deterministic `TimeRemap`-aware effect animation time in seconds at `clipLocalTime`.
    [[nodiscard]] static float computeEffectTimeSeconds(const Clip& clip,
                                                        const RationalTime& clipLocalTime);

    // Lists all `cutpro.video_fx` stack items on `clip` (both enabled and bypassed) in stack order.
    [[nodiscard]] static std::vector<VideoFxInstanceSettings> listClipVideoFx(
        const Clip& clip,
        const RationalTime& clipLocalTime = RationalTime{0, Rational{30, 1}});

    // Evaluates only active (`enabled && intensity > 0.0001f`) `cutpro.video_fx` instances in order.
    [[nodiscard]] static std::vector<EvaluatedVideoFx> evaluateClipVideoFxStack(
        const Clip& clip,
        const RationalTime& clipLocalTime);

    // Appends a new `cutpro.video_fx` instance initialized to the spec's defaults.
    [[nodiscard]] static std::optional<EffectId> addClipVideoFx(
        Clip& clip,
        std::string_view fxId,
        EffectId explicitInstanceId = {});

    // Updates an existing `cutpro.video_fx` instance in-place (preserving `EffectInstance::masks`).
    [[nodiscard]] static bool updateClipVideoFx(Clip& clip,
                                                const VideoFxInstanceSettings& settings);

    // Removes a `cutpro.video_fx` instance by `instanceId`.
    [[nodiscard]] static bool removeClipVideoFx(Clip& clip, const EffectId& instanceId);

    // Reorders `instanceId` to `targetStackIndex` among `cutpro.video_fx` entries on `clip`,
    // leaving non-`video_fx` effects (`cutpro.filter`, `cutpro.chroma_key`, etc.) undisturbed.
    [[nodiscard]] static bool reorderClipVideoFx(Clip& clip,
                                                 const EffectId& instanceId,
                                                 std::size_t targetStackIndex);
};

} // namespace cutpro::core
