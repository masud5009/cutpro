#pragma once

#include <cutpro/core/math/vec.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace cutpro::core {

// Per-file and per-clip camera input colour profile.
// - `Auto` uses `VideoStreamInfo::detectedColorProfile` when reliable file metadata names a known
//   camera log profile, and stays on `Rec709` (no conversion) otherwise.
// - `Rec709` performs no input conversion (bit-identical pass-through).
// - Every log profile below uses the exact transfer equation and camera gamut primaries/matrix from
//   the camera maker's official published specification document (named in `log_color_space.cpp`).
enum class InputColorProfile : std::uint8_t {
    Auto = 0,
    Rec709 = 1,
    SonySLog3SGamut3 = 2,
    SonySLog3SGamut3Cine = 3,
    PanasonicVLog = 4,
    CanonLog2 = 5,
    CanonLog3 = 6,
    ArriLogC3 = 7,
    ArriLogC4 = 8,
    FujifilmFLog = 9,
    FujifilmFLog2 = 10,
    NikonNLog = 11,
    DjiDLog = 12,
};

// Shader curve selector passed to `nv12_layer.frag` (`0` = bypass / Rec.709).
enum class LogTransferCurveId : int {
    None = 0,
    SonySLog3 = 1,
    PanasonicVLog = 2,
    CanonLog2 = 3,
    CanonLog3 = 4,
    ArriLogC3 = 5,
    ArriLogC4 = 6,
    FujifilmFLog = 7,
    FujifilmFLog2 = 8,
    NikonNLog = 9,
    DjiDLog = 10,
};

struct Mat3 {
    // Row-major 3x3 matrix: row `r`, column `c` is `m[r * 3 + c]`.
    std::array<float, 9> m{
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 1.0f,
    };

    [[nodiscard]] constexpr Vec3 multiply(const Vec3& v) const noexcept {
        return Vec3{
            m[0] * v.x + m[1] * v.y + m[2] * v.z,
            m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z,
        };
    }

    [[nodiscard]] constexpr friend bool operator==(const Mat3&, const Mat3&) noexcept = default;
};

struct InputColorProfileInfo {
    InputColorProfile profile = InputColorProfile::Rec709;
    std::string_view id;
    std::string_view displayName;
    std::string_view shortBadge;
    LogTransferCurveId curveId = LogTransferCurveId::None;
};

// Per-clip input colour override, pre-conversion exposure (in stops / EV), and A/B compare switch.
struct ClipInputColorSettings {
    bool enabled = true;
    std::optional<InputColorProfile> profileOverride; // `std::nullopt` = follow MediaAsset setting
    float exposureEv = 0.0f;                          // [-6.0 .. +6.0] stops in scene-linear light

    [[nodiscard]] constexpr bool isDefault() const noexcept {
        return enabled && !profileOverride.has_value() && exposureEv == 0.0f;
    }

    [[nodiscard]] constexpr friend bool operator==(const ClipInputColorSettings&,
                                                   const ClipInputColorSettings&) noexcept = default;
};

// Resolved input colour conversion parameters for rendering, thumbnails, scopes, and analysis.
struct EvaluatedInputColor {
    InputColorProfile profile = InputColorProfile::Rec709;
    float exposureEv = 0.0f;

    [[nodiscard]] constexpr bool active() const noexcept {
        return static_cast<std::uint8_t>(profile) >=
               static_cast<std::uint8_t>(InputColorProfile::SonySLog3SGamut3);
    }

    [[nodiscard]] constexpr friend bool operator==(const EvaluatedInputColor&,
                                                   const EvaluatedInputColor&) noexcept = default;
};

[[nodiscard]] std::span<const InputColorProfileInfo> allInputColorProfiles() noexcept;
[[nodiscard]] const InputColorProfileInfo& inputColorProfileInfo(InputColorProfile profile) noexcept;

[[nodiscard]] constexpr bool isLogColorProfile(InputColorProfile profile) noexcept {
    return static_cast<std::uint8_t>(profile) >=
           static_cast<std::uint8_t>(InputColorProfile::SonySLog3SGamut3);
}

[[nodiscard]] std::string_view toString(InputColorProfile profile) noexcept;
[[nodiscard]] std::optional<InputColorProfile> parseInputColorProfile(std::string_view id) noexcept;

// Resolves `Auto` against `detectedFromMetadata` (falling back to `Rec709` unless reliable metadata
// detected a concrete log profile).
[[nodiscard]] constexpr InputColorProfile resolveAssetInputColorProfile(
    InputColorProfile assetSetting,
    InputColorProfile detectedFromMetadata) noexcept {
    if (assetSetting == InputColorProfile::Auto) {
        return isLogColorProfile(detectedFromMetadata) ? detectedFromMetadata
                                                       : InputColorProfile::Rec709;
    }
    return assetSetting;
}

[[nodiscard]] EvaluatedInputColor resolveEffectiveInputColor(
    InputColorProfile assetSetting,
    InputColorProfile detectedFromMetadata,
    const ClipInputColorSettings& clipSettings) noexcept;

// ---- Camera Log Transfer Curves, Gamut Matrices, Highlight Roll-Off & Rec.709 OETF ----

// Decodes a normalized `[0..1]` camera log signal value into scene-linear reflectance (`0.18` = 18% grey).
[[nodiscard]] float decodeLogCurveToLinear(InputColorProfile profile, float encoded) noexcept;
[[nodiscard]] Vec3 decodeLogCurveToLinear(InputColorProfile profile, const Vec3& encoded) noexcept;

// Encodes scene-linear reflectance (`0.18` = 18% grey) into normalized `[0..1]` camera log value.
[[nodiscard]] float encodeLinearToLogCurve(InputColorProfile profile, float sceneLinear) noexcept;
[[nodiscard]] Vec3 encodeLinearToLogCurve(InputColorProfile profile, const Vec3& sceneLinear) noexcept;

// Returns the 3x3 linear matrix mapping the profile's camera wide gamut to ITU-R BT.709 (D65).
[[nodiscard]] Mat3 gamutToRec709Matrix(InputColorProfile profile) noexcept;

// Constant-luminance out-of-gamut compression for negative excursions produced when wide camera
// gamuts are transformed into Rec.709; exact identity whenever `r, g, b >= 0`.
[[nodiscard]] Vec3 compressOutOfGamutRec709(const Vec3& linear709) noexcept;

// Smooth C1-continuous rational highlight roll-off (`[0, inf) -> [0, 1)`): exact linear below
// `0.50` (preserving `0%` black and `18%` middle grey verbatim) with hue-preserving shoulder above.
[[nodiscard]] float applyHighlightRollOffScalar(float linearVal) noexcept;
[[nodiscard]] Vec3 applyHighlightRollOff(const Vec3& linear709) noexcept;

// ITU-R BT.709-6 opto-electronic transfer function (`linear [0..1] -> Rec.709 [0..1]`).
[[nodiscard]] float encodeRec709Oetf(float linearVal) noexcept;
[[nodiscard]] Vec3 encodeRec709Oetf(const Vec3& linear709) noexcept;

// Evaluates the complete input conversion (`log -> linear -> exposureEv -> camera gamut to Rec.709
// -> smooth highlight roll-off -> Rec.709 curve`). Exact identity when `!isLogColorProfile(profile)`.
[[nodiscard]] Vec3 evaluateInputColorTransform(const Vec3& encodedRgb,
                                               InputColorProfile profile,
                                               float exposureEv = 0.0f) noexcept;

// Conservative metadata detector: inspects container/stream metadata key-value pairs and optional
// embedded camera XML (`NonRealTimeMeta` / Panasonic XML). Returns a log profile ONLY when explicit
// camera colour/gamma metadata identifies it unambiguously; otherwise returns `Rec709`.
[[nodiscard]] InputColorProfile detectLogProfileFromMetadata(
    std::span<const std::pair<std::string, std::string>> metadataTags,
    std::string_view embeddedXml = {}) noexcept;

} // namespace cutpro::core
