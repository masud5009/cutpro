#include <cutpro/core/model/video_fx_catalog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <variant>

namespace cutpro::core {

namespace {

[[nodiscard]] std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

[[nodiscard]] std::string trimAscii(std::string_view s) {
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])) != 0) {
        ++b;
    }
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])) != 0) {
        --e;
    }
    return std::string(s.substr(b, e - b));
}

[[nodiscard]] float readFloatParam(const ParameterMap& params,
                                   const std::string& key,
                                   const RationalTime& evalTime,
                                   float fallback,
                                   float minVal,
                                   float maxVal) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return std::clamp(fallback, minVal, maxVal);
    }
    if (const auto* prop = std::get_if<AnimatableProperty<float>>(&it->second)) {
        const float v = prop->evaluate(evalTime);
        if (std::isfinite(v)) {
            return std::clamp(v, minVal, maxVal);
        }
    }
    return std::clamp(fallback, minVal, maxVal);
}

[[nodiscard]] ColorRGBA readColorParam(const ParameterMap& params,
                                       const std::string& key,
                                       const RationalTime& evalTime,
                                       const ColorRGBA& fallback) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return fallback;
    }
    if (const auto* prop = std::get_if<AnimatableProperty<ColorRGBA>>(&it->second)) {
        ColorRGBA c = prop->evaluate(evalTime);
        c.r = std::isfinite(c.r) ? std::clamp(c.r, 0.0f, 1.0f) : fallback.r;
        c.g = std::isfinite(c.g) ? std::clamp(c.g, 0.0f, 1.0f) : fallback.g;
        c.b = std::isfinite(c.b) ? std::clamp(c.b, 0.0f, 1.0f) : fallback.b;
        c.a = std::isfinite(c.a) ? std::clamp(c.a, 0.0f, 1.0f) : fallback.a;
        return c;
    }
    return fallback;
}

[[nodiscard]] EffectId generateUniqueVideoFxId(const Clip& clip, std::string_view fxId) {
    const std::string base =
        "vfx_" + (clip.id.empty() ? std::string("clip") : clip.id.value()) + "_" + std::string(fxId);
    for (std::size_t idx = 1;; ++idx) {
        EffectId candidate{base + "_" + std::to_string(idx)};
        const bool exists = std::any_of(
            clip.effects.begin(), clip.effects.end(), [&candidate](const EffectInstance& e) {
                return e.id == candidate;
            });
        if (!exists) {
            return candidate;
        }
    }
}

} // namespace

const std::vector<VideoFxSpec>& VideoFxCatalog::builtInEffects() {
    static const std::vector<VideoFxSpec> kSpecs = {
        // ---- Glitch & RGB (`video_fx_stylize.frag` modes 0..3) ----
        VideoFxSpec{
            "rgb_split",
            "RGB Split",
            VideoFxCategory::Glitch,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/0,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/1.0f,
            "Angle",
            0.12f,
            "Spread",
            0.55f,
            ColorRGBA{0.96f, 0.25f, 0.37f, 1.0f},
            "#7F1D1D",
            "#0EA5E9",
        },
        VideoFxSpec{
            "chromatic_aberration",
            "Chromatic Fringe",
            VideoFxCategory::Glitch,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/1,
            /*defaultIntensity=*/0.60f,
            /*defaultSpeed=*/0.35f,
            "Edge Falloff",
            0.55f,
            "Dispersion",
            0.55f,
            ColorRGBA{0.56f, 0.36f, 0.96f, 1.0f},
            "#312E81",
            "#EC4899",
        },
        VideoFxSpec{
            "digital_glitch",
            "Digital Glitch",
            VideoFxCategory::Glitch,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/2,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/1.0f,
            "Block Density",
            0.55f,
            "Color Shift",
            0.60f,
            ColorRGBA{0.08f, 0.72f, 0.65f, 1.0f},
            "#0F172A",
            "#14B8A6",
        },
        VideoFxSpec{
            "vhs_tape",
            "VHS Tape",
            VideoFxCategory::Glitch,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/3,
            /*defaultIntensity=*/0.75f,
            /*defaultSpeed=*/1.0f,
            "Tracking Warp",
            0.50f,
            "Scanlines",
            0.55f,
            ColorRGBA{0.85f, 0.46f, 0.96f, 1.0f},
            "#3B0764",
            "#0284C7",
            "retro cassette scanline static",
        },
        VideoFxSpec{
            "rgb_barrel_distortion",
            "RGB Barrel Distortion",
            VideoFxCategory::Glitch,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/17,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/0.50f,
            "Barrel Curve",
            0.62f,
            "RGB Split",
            0.60f,
            ColorRGBA{0.93f, 0.28f, 0.60f, 1.0f},
            "#4C0519",
            "#2563EB",
            "lens distort chromatic warp prism split",
        },

        // ---- Blur & Focus (`video_fx_stylize.frag` modes 4..6) ----
        VideoFxSpec{
            "gaussian_blur",
            "Gaussian Blur",
            VideoFxCategory::Blur,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/4,
            /*defaultIntensity=*/0.60f,
            /*defaultSpeed=*/0.0f,
            "Radius",
            0.55f,
            "Softness",
            0.50f,
            ColorRGBA{0.38f, 0.65f, 0.98f, 1.0f},
            "#1E293B",
            "#3B82F6",
        },
        VideoFxSpec{
            "radial_zoom_blur",
            "Radial Zoom Blur",
            VideoFxCategory::Blur,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/5,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.0f,
            "Center X",
            0.50f,
            "Center Y",
            0.50f,
            ColorRGBA{0.23f, 0.51f, 0.96f, 1.0f},
            "#172554",
            "#60A5FA",
        },
        VideoFxSpec{
            "tilt_shift_blur",
            "Tilt-Shift Focus",
            VideoFxCategory::Blur,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/6,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/0.0f,
            "Focus Y",
            0.50f,
            "Band Width",
            0.35f,
            ColorRGBA{0.31f, 0.78f, 0.72f, 1.0f},
            "#134E4A",
            "#38BDF8",
        },

        // ---- Glow & Light (`video_fx_stylize.frag` modes 7..9 + `video_fx_overlays.frag` modes 0..1) ----
        VideoFxSpec{
            "soft_glow",
            "Soft Dream Glow",
            VideoFxCategory::Glow,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/7,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.25f,
            "Threshold",
            0.42f,
            "Spread",
            0.60f,
            ColorRGBA{0.98f, 0.80f, 0.45f, 1.0f},
            "#422006",
            "#F59E0B",
        },
        VideoFxSpec{
            "neon_edge",
            "Neon Edge",
            VideoFxCategory::Glow,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/8,
            /*defaultIntensity=*/0.80f,
            /*defaultSpeed=*/0.80f,
            "Hue",
            0.52f,
            "Edge Gain",
            0.65f,
            ColorRGBA{0.13f, 0.83f, 0.93f, 1.0f},
            "#083344",
            "#A855F7",
        },
        VideoFxSpec{
            "light_leak",
            "Warm Light Leak",
            VideoFxCategory::Glow,
            /*isTrending=*/true,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/0,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.80f,
            "Warmth",
            0.65f,
            "Scale",
            0.50f,
            ColorRGBA{0.98f, 0.57f, 0.24f, 1.0f},
            "#7C2D12",
            "#FBBF24",
        },
        VideoFxSpec{
            "lens_flare",
            "Optical Lens Flare",
            VideoFxCategory::Glow,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/1,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/0.50f,
            "Source X",
            0.62f,
            "Source Y",
            0.36f,
            ColorRGBA{0.38f, 0.72f, 1.0f, 1.0f},
            "#0C4A6E",
            "#93C5FD",
            "optical iris sunbeam light flare",
        },
        VideoFxSpec{
            "anamorphic_flare",
            "Anamorphic Flare",
            VideoFxCategory::Glow,
            /*isTrending=*/true,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/10,
            /*defaultIntensity=*/0.72f,
            /*defaultSpeed=*/0.60f,
            "Streak Width",
            0.65f,
            "Tint Warmth",
            0.25f,
            ColorRGBA{0.22f, 0.74f, 0.97f, 1.0f},
            "#082F49",
            "#38BDF8",
            "horizontal streak lens cinema flare sci-fi",
        },
        VideoFxSpec{
            "drop_shadow",
            "Drop Shadow",
            VideoFxCategory::Glow,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/9,
            /*defaultIntensity=*/0.75f,
            /*defaultSpeed=*/0.0f,
            "Distance",
            0.45f,
            "Softness",
            0.55f,
            ColorRGBA{0.02f, 0.03f, 0.06f, 1.0f},
            "#090D16",
            "#334155",
        },

        // ---- Motion & Flash (`video_fx_stylize.frag` modes 10..12) ----
        VideoFxSpec{
            "camera_shake",
            "Camera Shake",
            VideoFxCategory::Motion,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/10,
            /*defaultIntensity=*/0.60f,
            /*defaultSpeed=*/1.0f,
            "Roughness",
            0.50f,
            "Roll Sway",
            0.40f,
            ColorRGBA{0.96f, 0.62f, 0.04f, 1.0f},
            "#451A03",
            "#D97706",
        },
        VideoFxSpec{
            "bass_shake",
            "Bass Impact Shake",
            VideoFxCategory::Motion,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/11,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/1.0f,
            "Zoom Punch",
            0.60f,
            "Decay",
            0.50f,
            ColorRGBA{0.94f, 0.27f, 0.27f, 1.0f},
            "#450A0A",
            "#EF4444",
        },
        VideoFxSpec{
            "strobe_flash",
            "Strobe Flash",
            VideoFxCategory::Motion,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/12,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/1.0f,
            "Duty Cycle",
            0.42f,
            "Warmth",
            0.20f,
            ColorRGBA{0.96f, 0.97f, 0.99f, 1.0f},
            "#1E293B",
            "#CBD5E1",
        },

        // ---- Distortion (`video_fx_stylize.frag` modes 13..15) ----
        VideoFxSpec{
            "wave_ripple",
            "Wave Ripple",
            VideoFxCategory::Distort,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/13,
            /*defaultIntensity=*/0.55f,
            /*defaultSpeed=*/1.0f,
            "Frequency",
            0.50f,
            "Direction",
            0.35f,
            ColorRGBA{0.06f, 0.65f, 0.91f, 1.0f},
            "#082F49",
            "#0EA5E9",
        },
        VideoFxSpec{
            "fisheye",
            "Fisheye Lens",
            VideoFxCategory::Distort,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/14,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.0f,
            "Curvature",
            0.60f,
            "Vignette",
            0.35f,
            ColorRGBA{0.39f, 0.40f, 0.95f, 1.0f},
            "#1E1B4B",
            "#6366F1",
        },
        VideoFxSpec{
            "swirl",
            "Vortex Swirl",
            VideoFxCategory::Distort,
            /*isTrending=*/false,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/15,
            /*defaultIntensity=*/0.60f,
            /*defaultSpeed=*/0.40f,
            "Radius",
            0.55f,
            "Twist",
            0.60f,
            ColorRGBA{0.66f, 0.33f, 0.97f, 1.0f},
            "#2E1065",
            "#8B5CF6",
        },

        // ---- Retro & Cinematic (`video_fx_overlays.frag` modes 2..3) ----
        VideoFxSpec{
            "film_grain_scratches",
            "35mm Film & Scratches",
            VideoFxCategory::Retro,
            /*isTrending=*/true,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/2,
            /*defaultIntensity=*/0.60f,
            /*defaultSpeed=*/1.0f,
            "Grain Size",
            0.45f,
            "Scratches",
            0.50f,
            ColorRGBA{0.82f, 0.68f, 0.47f, 1.0f},
            "#292524",
            "#A8A29E",
        },
        VideoFxSpec{
            "cinematic_halation",
            "Cinematic Halation",
            VideoFxCategory::Cinematic,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/3,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.0f,
            "Threshold",
            0.52f,
            "Red Spread",
            0.65f,
            ColorRGBA{0.94f, 0.35f, 0.24f, 1.0f},
            "#431407",
            "#EA580C",
            "film emulsion kodak red bloom",
        },
        VideoFxSpec{
            "analog_vhs_glitch",
            "Analog VHS Glitch",
            VideoFxCategory::Retro,
            /*isTrending=*/true,
            VideoFxShaderPass::Stylize,
            /*shaderMode=*/16,
            /*defaultIntensity=*/0.75f,
            /*defaultSpeed=*/1.0f,
            "Tracking Error",
            0.60f,
            "Chroma Tear",
            0.65f,
            ColorRGBA{0.91f, 0.36f, 0.72f, 1.0f},
            "#3B0764",
            "#DB2777",
            "tape jitter tracking error chroma tearing analog glitch retro",
        },
        VideoFxSpec{
            "dreamy_halation",
            "Dreamy Halation",
            VideoFxCategory::Cinematic,
            /*isTrending=*/true,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/11,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/0.35f,
            "Glow Spread",
            0.60f,
            "Warm Bleed",
            0.68f,
            ColorRGBA{0.98f, 0.42f, 0.22f, 1.0f},
            "#451A03",
            "#FB923C",
            "cinematic film bloom pro-mist red orange highlight bleed",
        },

        // ---- Particles & Energy (`video_fx_overlays.frag` modes 4..7) ----
        VideoFxSpec{
            "snow_dust_bokeh",
            "Floating Dust & Bokeh",
            VideoFxCategory::Particles,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/4,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.80f,
            "Density",
            0.55f,
            "Bokeh Size",
            0.50f,
            ColorRGBA{0.85f, 0.92f, 1.0f, 1.0f},
            "#1E293B",
            "#94A3B8",
        },
        VideoFxSpec{
            "sparks",
            "Fire Sparks",
            VideoFxCategory::Particles,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/5,
            /*defaultIntensity=*/0.70f,
            /*defaultSpeed=*/1.0f,
            "Density",
            0.55f,
            "Turbulence",
            0.50f,
            ColorRGBA{0.98f, 0.45f, 0.09f, 1.0f},
            "#431407",
            "#F97316",
        },
        VideoFxSpec{
            "lightning_bolt",
            "Electric Lightning",
            VideoFxCategory::Particles,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/6,
            /*defaultIntensity=*/0.75f,
            /*defaultSpeed=*/1.0f,
            "Branching",
            0.55f,
            "Hue",
            0.58f,
            ColorRGBA{0.38f, 0.78f, 1.0f, 1.0f},
            "#0F172A",
            "#38BDF8",
        },
        VideoFxSpec{
            "ember_glow",
            "Ember & Smoke Wisps",
            VideoFxCategory::Particles,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/7,
            /*defaultIntensity=*/0.65f,
            /*defaultSpeed=*/0.70f,
            "Smoke Mist",
            0.55f,
            "Ember Heat",
            0.60f,
            ColorRGBA{0.95f, 0.38f, 0.16f, 1.0f},
            "#27130C",
            "#DC2626",
            "ash cinder heat",
        },
        VideoFxSpec{
            "fire_flames",
            "Fire Flames",
            VideoFxCategory::Particles,
            /*isTrending=*/true,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/8,
            /*defaultIntensity=*/0.75f,
            /*defaultSpeed=*/1.0f,
            "Density",
            0.62f,
            "Warmth",
            0.65f,
            ColorRGBA{1.0f, 0.42f, 0.06f, 1.0f},
            "#450A0A",
            "#F97316",
            "fire flame burn blaze inferno heat turbulence",
        },
        VideoFxSpec{
            "smoke_mist",
            "Volumetric Smoke Mist",
            VideoFxCategory::Particles,
            /*isTrending=*/false,
            VideoFxShaderPass::Overlays,
            /*shaderMode=*/9,
            /*defaultIntensity=*/0.68f,
            /*defaultSpeed=*/0.75f,
            "Density",
            0.58f,
            "Warmth",
            0.35f,
            ColorRGBA{0.64f, 0.72f, 0.84f, 1.0f},
            "#0F172A",
            "#64748B",
            "smoke mist fog haze vapor atmosphere drift",
        },
    };
    return kSpecs;
}

const VideoFxSpec* VideoFxCatalog::findEffect(std::string_view fxId) noexcept {
    for (const VideoFxSpec& spec : builtInEffects()) {
        if (spec.id == fxId) {
            return &spec;
        }
    }
    return nullptr;
}

std::string VideoFxCatalog::categoryName(VideoFxCategory category) {
    switch (category) {
        case VideoFxCategory::Glitch:
            return "Glitch";
        case VideoFxCategory::Blur:
            return "Blur";
        case VideoFxCategory::Glow:
            return "Glow";
        case VideoFxCategory::Motion:
            return "Motion";
        case VideoFxCategory::Distort:
            return "Distort";
        case VideoFxCategory::Retro:
            return "Retro";
        case VideoFxCategory::Cinematic:
            return "Cinematic";
        case VideoFxCategory::Particles:
        default:
            return "Particles";
    }
}

std::vector<const VideoFxSpec*> VideoFxCatalog::filterEffects(std::string_view categoryFilter,
                                                              std::string_view searchQuery) {
    const std::string catNorm = toLowerAscii(trimAscii(categoryFilter));
    const std::string qNorm = toLowerAscii(trimAscii(searchQuery));
    const bool allCats = catNorm.empty() || catNorm == "all";
    const bool trendingOnly = (catNorm == "trending");

    std::vector<std::string> queryTokens;
    if (!qNorm.empty()) {
        std::size_t pos = 0;
        while (pos < qNorm.size()) {
            while (pos < qNorm.size() &&
                   std::isspace(static_cast<unsigned char>(qNorm[pos])) != 0) {
                ++pos;
            }
            const std::size_t start = pos;
            while (pos < qNorm.size() &&
                   std::isspace(static_cast<unsigned char>(qNorm[pos])) == 0) {
                ++pos;
            }
            if (pos > start) {
                queryTokens.push_back(qNorm.substr(start, pos - start));
            }
        }
    }

    std::vector<const VideoFxSpec*> out;
    out.reserve(builtInEffects().size());

    for (const VideoFxSpec& spec : builtInEffects()) {
        if (!allCats) {
            if (trendingOnly) {
                if (!spec.isTrending) {
                    continue;
                }
            } else {
                const std::string specCat = toLowerAscii(categoryName(spec.category));
                if (specCat != catNorm) {
                    continue;
                }
            }
        }

        if (!queryTokens.empty()) {
            const std::string haystack =
                toLowerAscii(spec.displayName) + " " + toLowerAscii(spec.id) + " " +
                toLowerAscii(categoryName(spec.category)) + " " + toLowerAscii(spec.keywords) +
                " " + toLowerAscii(spec.paramALabel) + " " + toLowerAscii(spec.paramBLabel);
            bool allMatched = true;
            for (const std::string& tok : queryTokens) {
                if (haystack.find(tok) == std::string::npos) {
                    allMatched = false;
                    break;
                }
            }
            if (!allMatched) {
                continue;
            }
        }

        out.push_back(&spec);
    }

    return out;
}

float VideoFxCatalog::computeEffectTimeSeconds(const Clip& clip,
                                               const RationalTime& clipLocalTime) {
    const RationalTime zeroLocal{0, clipLocalTime.rate()};
    const RationalTime safeLocal = (clipLocalTime < zeroLocal) ? zeroLocal : clipLocalTime;
    if (clip.timeRemap.isFreezeFrame()) {
        const double sec = safeLocal.toSecondsDouble();
        return std::isfinite(sec) ? static_cast<float>(std::max(0.0, sec)) : 0.0f;
    }

    const RationalTime zeroSourceIn{0, safeLocal.rate()};
    const RationalTime remapped =
        clip.timeRemap.mapToExactSourceTime(safeLocal, zeroSourceIn, clip.duration);
    const double sec = remapped.toSecondsDouble();
    return std::isfinite(sec) ? static_cast<float>(std::max(0.0, sec)) : 0.0f;
}

std::vector<VideoFxInstanceSettings> VideoFxCatalog::listClipVideoFx(
    const Clip& clip,
    const RationalTime& clipLocalTime) {
    std::vector<VideoFxInstanceSettings> out;
    for (const EffectInstance& inst : clip.effects) {
        if (inst.definitionId != kVideoFxDefinitionId) {
            continue;
        }
        const auto fxIt = inst.parameters.find("fxId");
        if (fxIt == inst.parameters.end()) {
            continue;
        }
        const auto* fxIdPtr = std::get_if<std::string>(&fxIt->second);
        if (fxIdPtr == nullptr) {
            continue;
        }
        const VideoFxSpec* spec = findEffect(*fxIdPtr);
        if (spec == nullptr) {
            continue;
        }

        VideoFxInstanceSettings item;
        item.instanceId = inst.id;
        item.fxId = spec->id;
        item.enabled = inst.enabled;
        item.intensity = readFloatParam(
            inst.parameters, "intensity", clipLocalTime, spec->defaultIntensity, 0.0f, 1.0f);
        item.speed = readFloatParam(
            inst.parameters, "speed", clipLocalTime, spec->defaultSpeed, 0.0f, 3.0f);
        item.paramA = readFloatParam(
            inst.parameters, "paramA", clipLocalTime, spec->defaultParamA, 0.0f, 1.0f);
        item.paramB = readFloatParam(
            inst.parameters, "paramB", clipLocalTime, spec->defaultParamB, 0.0f, 1.0f);
        item.tintColor = readColorParam(
            inst.parameters, "tintColor", clipLocalTime, spec->accentColor);
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<EvaluatedVideoFx> VideoFxCatalog::evaluateClipVideoFxStack(
    const Clip& clip,
    const RationalTime& clipLocalTime) {
    std::vector<EvaluatedVideoFx> active;
    const float fxTimeSec = computeEffectTimeSeconds(clip, clipLocalTime);

    for (const EffectInstance& inst : clip.effects) {
        if (!inst.enabled || inst.definitionId != kVideoFxDefinitionId) {
            continue;
        }
        const auto fxIt = inst.parameters.find("fxId");
        if (fxIt == inst.parameters.end()) {
            continue;
        }
        const auto* fxIdPtr = std::get_if<std::string>(&fxIt->second);
        if (fxIdPtr == nullptr) {
            continue;
        }
        const VideoFxSpec* spec = findEffect(*fxIdPtr);
        if (spec == nullptr) {
            continue;
        }

        const float intensity = readFloatParam(
            inst.parameters, "intensity", clipLocalTime, spec->defaultIntensity, 0.0f, 1.0f);
        if (intensity <= 0.0001f) {
            continue;
        }

        EvaluatedVideoFx ev;
        ev.instanceId = inst.id;
        ev.fxId = spec->id;
        ev.shaderPass = spec->shaderPass;
        ev.shaderMode = spec->shaderMode;
        ev.intensity = intensity;
        ev.speed = readFloatParam(
            inst.parameters, "speed", clipLocalTime, spec->defaultSpeed, 0.0f, 3.0f);
        ev.paramA = readFloatParam(
            inst.parameters, "paramA", clipLocalTime, spec->defaultParamA, 0.0f, 1.0f);
        ev.paramB = readFloatParam(
            inst.parameters, "paramB", clipLocalTime, spec->defaultParamB, 0.0f, 1.0f);
        ev.tintColor = readColorParam(
            inst.parameters, "tintColor", clipLocalTime, spec->accentColor);
        ev.timeSeconds = fxTimeSec;
        ev.sourceInstance = &inst;
        active.push_back(std::move(ev));
    }

    return active;
}

std::optional<EffectId> VideoFxCatalog::addClipVideoFx(Clip& clip,
                                                       std::string_view fxId,
                                                       EffectId explicitInstanceId) {
    const VideoFxSpec* spec = findEffect(fxId);
    if (spec == nullptr) {
        return std::nullopt;
    }

    EffectId assignedId = explicitInstanceId.empty() ? generateUniqueVideoFxId(clip, spec->id)
                                                     : std::move(explicitInstanceId);
    const bool duplicate = std::any_of(
        clip.effects.begin(), clip.effects.end(), [&assignedId](const EffectInstance& e) {
            return e.id == assignedId;
        });
    if (duplicate) {
        assignedId = generateUniqueVideoFxId(clip, spec->id);
    }

    EffectInstance inst;
    inst.id = assignedId;
    inst.definitionId = std::string(kVideoFxDefinitionId);
    inst.displayName = spec->displayName;
    inst.enabled = true;
    inst.parameters["fxId"] = spec->id;
    inst.parameters["intensity"] = AnimatableProperty<float>{spec->defaultIntensity};
    inst.parameters["speed"] = AnimatableProperty<float>{spec->defaultSpeed};
    inst.parameters["paramA"] = AnimatableProperty<float>{spec->defaultParamA};
    inst.parameters["paramB"] = AnimatableProperty<float>{spec->defaultParamB};
    inst.parameters["tintColor"] = AnimatableProperty<ColorRGBA>{spec->accentColor};
    clip.effects.push_back(std::move(inst));
    return assignedId;
}

bool VideoFxCatalog::updateClipVideoFx(Clip& clip, const VideoFxInstanceSettings& settings) {
    if (settings.instanceId.empty()) {
        return false;
    }
    const VideoFxSpec* spec = findEffect(settings.fxId);
    for (EffectInstance& inst : clip.effects) {
        if (inst.definitionId == kVideoFxDefinitionId && inst.id == settings.instanceId) {
            if (spec != nullptr) {
                inst.displayName = spec->displayName;
                inst.parameters["fxId"] = spec->id;
            }
            inst.enabled = settings.enabled;
            inst.parameters["intensity"] =
                AnimatableProperty<float>{std::clamp(settings.intensity, 0.0f, 1.0f)};
            inst.parameters["speed"] =
                AnimatableProperty<float>{std::clamp(settings.speed, 0.0f, 3.0f)};
            inst.parameters["paramA"] =
                AnimatableProperty<float>{std::clamp(settings.paramA, 0.0f, 1.0f)};
            inst.parameters["paramB"] =
                AnimatableProperty<float>{std::clamp(settings.paramB, 0.0f, 1.0f)};
            ColorRGBA safeTint = settings.tintColor;
            safeTint.r = std::clamp(safeTint.r, 0.0f, 1.0f);
            safeTint.g = std::clamp(safeTint.g, 0.0f, 1.0f);
            safeTint.b = std::clamp(safeTint.b, 0.0f, 1.0f);
            safeTint.a = std::clamp(safeTint.a, 0.0f, 1.0f);
            inst.parameters["tintColor"] = AnimatableProperty<ColorRGBA>{safeTint};
            return true;
        }
    }
    return false;
}

bool VideoFxCatalog::removeClipVideoFx(Clip& clip, const EffectId& instanceId) {
    if (instanceId.empty()) {
        return false;
    }
    const auto oldSize = clip.effects.size();
    std::erase_if(clip.effects, [&instanceId](const EffectInstance& inst) {
        return inst.definitionId == kVideoFxDefinitionId && inst.id == instanceId;
    });
    return clip.effects.size() != oldSize;
}

bool VideoFxCatalog::reorderClipVideoFx(Clip& clip,
                                        const EffectId& instanceId,
                                        std::size_t targetStackIndex) {
    std::vector<std::size_t> vfxSlotIndices;
    std::optional<std::size_t> currentStackPos;
    for (std::size_t i = 0; i < clip.effects.size(); ++i) {
        if (clip.effects[i].definitionId == kVideoFxDefinitionId) {
            if (clip.effects[i].id == instanceId) {
                currentStackPos = vfxSlotIndices.size();
            }
            vfxSlotIndices.push_back(i);
        }
    }

    if (!currentStackPos.has_value() || vfxSlotIndices.size() <= 1U) {
        return false;
    }

    const std::size_t clampedTarget =
        std::min<std::size_t>(targetStackIndex, vfxSlotIndices.size() - 1U);
    if (clampedTarget == *currentStackPos) {
        return false;
    }

    std::vector<EffectInstance> extracted;
    extracted.reserve(vfxSlotIndices.size());
    for (std::size_t idx : vfxSlotIndices) {
        extracted.push_back(std::move(clip.effects[idx]));
    }

    EffectInstance moving = std::move(extracted[*currentStackPos]);
    extracted.erase(extracted.begin() + static_cast<std::ptrdiff_t>(*currentStackPos));
    extracted.insert(extracted.begin() + static_cast<std::ptrdiff_t>(clampedTarget),
                     std::move(moving));

    for (std::size_t k = 0; k < vfxSlotIndices.size(); ++k) {
        clip.effects[vfxSlotIndices[k]] = std::move(extracted[k]);
    }
    return true;
}

} // namespace cutpro::core
