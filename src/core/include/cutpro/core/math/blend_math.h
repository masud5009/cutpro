#pragma once

#include <cutpro/core/math/vec.h>
#include <cutpro/core/model/transform.h>

#include <cstddef>
#include <span>
#include <string_view>

namespace cutpro::core {

struct BlendModeSpec {
    BlendMode mode = BlendMode::Normal;
    std::string_view id;
    std::string_view displayName;
    std::string_view badgeLabel;
    std::string_view category;
};

inline constexpr std::size_t kTotalBlendModeCount = 26U;

// Ordered Premiere Pro blend mode catalog (Normal, Darken, Lighten, Contrast, Comparative, Component).
[[nodiscard]] std::span<const BlendModeSpec, kTotalBlendModeCount> allBlendModes() noexcept;

[[nodiscard]] const BlendModeSpec* findBlendModeSpec(BlendMode mode) noexcept;
[[nodiscard]] const BlendModeSpec* findBlendModeById(std::string_view id) noexcept;

// Evaluates exact W3C Compositing / ISO 32000-1 PDF / Adobe Premiere straight-alpha RGB blend
// `B(Cb = dstRgb, Cs = srcRgb)` for `srcRgb, dstRgb in [0..1]^3`.
// Guaranteed finite (`!NaN`, `!Inf`) and clamped to `[0.0, 1.0]^3` across all 26 modes.
[[nodiscard]] Vec3 evaluateBlendMode(BlendMode mode, Vec3 srcRgb, Vec3 dstRgb) noexcept;

// Evaluates full Porter-Duff + W3C premultiplied-alpha compositing of `srcPremul` (scaled by
// `extraOpacity`) over `dstPremul` using `mode`. Matches `blend_layer.frag` 1-to-1.
[[nodiscard]] ColorRGBA compositePremultipliedBlend(BlendMode mode,
                                                    ColorRGBA srcPremul,
                                                    ColorRGBA dstPremul,
                                                    float extraOpacity = 1.0f) noexcept;

} // namespace cutpro::core
