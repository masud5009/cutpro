#include <cutpro/core/model/filter_preset_catalog.h>

#include <algorithm>
#include <variant>

namespace cutpro::core {

const std::vector<FilterPresetSpec>& FilterPresetCatalog::builtInPresets() {
    static const std::vector<FilterPresetSpec> kPresets = {
        FilterPresetSpec{
            "teal_orange",
            "Teal & Orange",
            FilterCategory::Cinematic,
            FilterLookParams{
                0.02f, 1.14f, 1.08f, 0.16f, 0.10f, 0.0f, 0.02f, 0.18f,
                Vec3{-0.06f, 0.03f, 0.08f},
                Vec3{0.08f, 0.02f, -0.05f},
            },
        },
        FilterPresetSpec{
            "moody_film",
            "Moody Film",
            FilterCategory::Cinematic,
            FilterLookParams{
                -0.12f, 1.18f, 0.80f, 0.05f, -0.06f, 0.0f, 0.06f, 0.28f,
                Vec3{-0.02f, 0.01f, 0.04f},
                Vec3{0.03f, 0.02f, -0.02f},
            },
        },
        FilterPresetSpec{
            "noir_bw",
            "Noir B&W",
            FilterCategory::Cinematic,
            FilterLookParams{
                -0.03f, 1.26f, 0.0f, 0.0f, 0.0f, 0.0f, 0.02f, 0.24f,
                Vec3{0.0f, 0.0f, 0.0f},
                Vec3{0.0f, 0.0f, 0.0f},
            },
        },
        FilterPresetSpec{
            "vivid_pop",
            "Vivid Pop",
            FilterCategory::Vibrant,
            FilterLookParams{
                0.04f, 1.12f, 1.32f, 0.30f, 0.04f, 0.0f, 0.0f, 0.0f,
                Vec3{0.0f, 0.0f, 0.0f},
                Vec3{0.02f, 0.01f, 0.0f},
            },
        },
        FilterPresetSpec{
            "golden_hour",
            "Golden Hour",
            FilterCategory::Vibrant,
            FilterLookParams{
                0.06f, 1.06f, 1.14f, 0.18f, 0.42f, 0.03f, 0.02f, 0.10f,
                Vec3{0.03f, 0.0f, -0.03f},
                Vec3{0.10f, 0.05f, -0.06f},
            },
        },
        FilterPresetSpec{
            "summer_warm",
            "Summer Warm",
            FilterCategory::Vibrant,
            FilterLookParams{
                0.08f, 1.05f, 1.20f, 0.20f, 0.28f, -0.02f, 0.01f, 0.0f,
                Vec3{0.02f, 0.01f, -0.02f},
                Vec3{0.06f, 0.04f, -0.03f},
            },
        },
        FilterPresetSpec{
            "nordic_cool",
            "Nordic Cool",
            FilterCategory::CoolAndRetro,
            FilterLookParams{
                -0.02f, 1.10f, 0.88f, 0.08f, -0.42f, -0.03f, 0.02f, 0.12f,
                Vec3{-0.05f, 0.01f, 0.08f},
                Vec3{-0.04f, 0.02f, 0.06f},
            },
        },
        FilterPresetSpec{
            "vintage_fade",
            "Vintage Fade",
            FilterCategory::CoolAndRetro,
            FilterLookParams{
                0.02f, 0.92f, 0.78f, -0.05f, 0.22f, 0.04f, 0.10f, 0.22f,
                Vec3{0.03f, 0.01f, -0.02f},
                Vec3{0.07f, 0.05f, -0.04f},
            },
        },
        FilterPresetSpec{
            "pastel_soft",
            "Pastel Soft",
            FilterCategory::CoolAndRetro,
            FilterLookParams{
                0.10f, 0.86f, 0.92f, 0.14f, 0.08f, 0.05f, 0.07f, 0.0f,
                Vec3{0.02f, 0.02f, 0.03f},
                Vec3{0.04f, 0.02f, 0.02f},
            },
        },
        FilterPresetSpec{
            "high_contrast",
            "High Contrast",
            FilterCategory::Utility,
            FilterLookParams{
                0.0f, 1.36f, 1.08f, 0.10f, 0.0f, 0.0f, 0.0f, 0.14f,
                Vec3{0.0f, 0.0f, 0.0f},
                Vec3{0.0f, 0.0f, 0.0f},
            },
        },
        FilterPresetSpec{
            "soft_matte",
            "Soft Matte",
            FilterCategory::Utility,
            FilterLookParams{
                0.02f, 0.90f, 0.94f, 0.0f, 0.0f, 0.0f, 0.12f, 0.08f,
                Vec3{0.01f, 0.01f, 0.02f},
                Vec3{0.0f, 0.0f, 0.0f},
            },
        },
        FilterPresetSpec{
            "clarity_punch",
            "Clarity Punch",
            FilterCategory::Utility,
            FilterLookParams{
                0.02f, 1.22f, 1.06f, 0.22f, 0.0f, 0.0f, 0.0f, 0.06f,
                Vec3{0.0f, 0.0f, 0.0f},
                Vec3{0.01f, 0.01f, 0.01f},
            },
        },
        FilterPresetSpec{
            "blockbuster",
            "Blockbuster",
            FilterCategory::Cinematic,
            FilterLookParams{
                0.00f, 1.22f, 1.02f, 0.10f, 0.04f, 0.00f, 0.03f, 0.24f,
                Vec3{-0.08f, 0.02f, 0.10f},
                Vec3{0.09f, 0.03f, -0.07f},
            },
        },
        FilterPresetSpec{
            "day_for_night",
            "Day for Night",
            FilterCategory::Cinematic,
            FilterLookParams{
                -0.55f, 1.12f, 0.62f, 0.00f, -0.50f, -0.02f, 0.02f, 0.34f,
                Vec3{-0.05f, 0.00f, 0.10f},
                Vec3{-0.05f, 0.00f, 0.07f},
            },
        },
        FilterPresetSpec{
            "desert_dust",
            "Desert Dust",
            FilterCategory::Cinematic,
            FilterLookParams{
                0.05f, 1.08f, 0.84f, 0.05f, 0.38f, 0.02f, 0.05f, 0.18f,
                Vec3{0.05f, 0.02f, -0.04f},
                Vec3{0.09f, 0.05f, -0.08f},
            },
        },
        FilterPresetSpec{
            "neon_night",
            "Neon Night",
            FilterCategory::Cinematic,
            FilterLookParams{
                0.02f, 1.18f, 1.30f, 0.20f, -0.18f, 0.16f, 0.02f, 0.22f,
                Vec3{0.05f, -0.03f, 0.13f},
                Vec3{0.04f, -0.03f, 0.07f},
            },
        },
        FilterPresetSpec{
            "tropical_pop",
            "Tropical Pop",
            FilterCategory::Vibrant,
            FilterLookParams{
                0.06f, 1.10f, 1.28f, 0.32f, 0.06f, -0.06f, 0.00f, 0.00f,
                Vec3{-0.03f, 0.02f, 0.04f},
                Vec3{0.04f, 0.03f, -0.02f},
            },
        },
        FilterPresetSpec{
            "candy_bright",
            "Candy Bright",
            FilterCategory::Vibrant,
            FilterLookParams{
                0.14f, 1.04f, 1.26f, 0.28f, 0.02f, 0.10f, 0.02f, 0.00f,
                Vec3{0.03f, 0.00f, 0.05f},
                Vec3{0.05f, 0.00f, 0.03f},
            },
        },
        FilterPresetSpec{
            "instant_photo",
            "Instant Photo",
            FilterCategory::CoolAndRetro,
            FilterLookParams{
                0.08f, 0.95f, 0.86f, 0.04f, 0.14f, -0.03f, 0.09f, 0.20f,
                Vec3{0.00f, 0.03f, 0.05f},
                Vec3{0.08f, 0.06f, -0.05f},
            },
        },
        FilterPresetSpec{
            "super_8",
            "Super 8",
            FilterCategory::CoolAndRetro,
            FilterLookParams{
                0.02f, 1.06f, 0.90f, 0.00f, 0.34f, 0.02f, 0.08f, 0.36f,
                Vec3{0.05f, 0.01f, -0.04f},
                Vec3{0.10f, 0.05f, -0.08f},
            },
        },
        FilterPresetSpec{
            "frosty_blue",
            "Frosty Blue",
            FilterCategory::CoolAndRetro,
            FilterLookParams{
                0.10f, 1.02f, 0.74f, 0.04f, -0.55f, 0.00f, 0.04f, 0.06f,
                Vec3{-0.04f, 0.02f, 0.09f},
                Vec3{-0.05f, 0.02f, 0.09f},
            },
        },
        FilterPresetSpec{
            "soft_skin",
            "Soft Skin",
            FilterCategory::Portrait,
            FilterLookParams{
                0.10f, 0.96f, 0.98f, 0.10f, 0.10f, 0.03f, 0.02f, 0.00f,
                Vec3{0.02f, 0.00f, 0.00f},
                Vec3{0.04f, 0.01f, 0.00f},
            },
        },
        FilterPresetSpec{
            "rosy_glow",
            "Rosy Glow",
            FilterCategory::Portrait,
            FilterLookParams{
                0.10f, 1.00f, 1.04f, 0.14f, 0.12f, 0.12f, 0.03f, 0.05f,
                Vec3{0.03f, -0.01f, 0.02f},
                Vec3{0.07f, 0.00f, 0.03f},
            },
        },
        FilterPresetSpec{
            "clean_studio",
            "Clean Studio",
            FilterCategory::Portrait,
            FilterLookParams{
                0.12f, 1.08f, 1.00f, 0.08f, -0.05f, 0.00f, 0.00f, 0.00f,
                Vec3{0.00f, 0.00f, 0.01f},
                Vec3{0.01f, 0.01f, 0.02f},
            },
        },
        FilterPresetSpec{
            "bridal_white",
            "Bridal White",
            FilterCategory::Portrait,
            FilterLookParams{
                0.20f, 0.94f, 0.86f, 0.06f, 0.06f, 0.02f, 0.04f, 0.00f,
                Vec3{0.02f, 0.01f, 0.01f},
                Vec3{0.03f, 0.02f, 0.01f},
            },
        },
        FilterPresetSpec{
            "classic_mono",
            "Classic Mono",
            FilterCategory::Mono,
            FilterLookParams{
                0.02f, 1.08f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.06f,
                Vec3{0.00f, 0.00f, 0.00f},
                Vec3{0.00f, 0.00f, 0.00f},
            },
        },
        FilterPresetSpec{
            "faded_mono",
            "Faded Mono",
            FilterCategory::Mono,
            FilterLookParams{
                0.06f, 0.86f, 0.00f, 0.00f, 0.00f, 0.00f, 0.12f, 0.10f,
                Vec3{0.00f, 0.00f, 0.00f},
                Vec3{0.00f, 0.00f, 0.00f},
            },
        },
        FilterPresetSpec{
            "sepia",
            "Sepia",
            FilterCategory::Mono,
            FilterLookParams{
                0.03f, 1.02f, 0.00f, 0.00f, 0.00f, 0.00f, 0.05f, 0.18f,
                Vec3{0.07f, 0.02f, -0.05f},
                Vec3{0.12f, 0.06f, -0.08f},
            },
        },
        FilterPresetSpec{
            "silver_blue",
            "Silver Blue",
            FilterCategory::Mono,
            FilterLookParams{
                0.00f, 1.14f, 0.00f, 0.00f, 0.00f, 0.00f, 0.03f, 0.16f,
                Vec3{-0.04f, 0.00f, 0.07f},
                Vec3{-0.03f, 0.01f, 0.05f},
            },
        },
        FilterPresetSpec{
            "tasty_warm",
            "Tasty Warm",
            FilterCategory::FoodAndTravel,
            FilterLookParams{
                0.08f, 1.10f, 1.22f, 0.24f, 0.20f, 0.02f, 0.00f, 0.05f,
                Vec3{0.02f, 0.00f, -0.02f},
                Vec3{0.05f, 0.03f, -0.03f},
            },
        },
        FilterPresetSpec{
            "fresh_green",
            "Fresh Green",
            FilterCategory::FoodAndTravel,
            FilterLookParams{
                0.08f, 1.08f, 1.16f, 0.24f, -0.06f, -0.14f, 0.00f, 0.00f,
                Vec3{-0.01f, 0.03f, 0.00f},
                Vec3{0.01f, 0.03f, -0.01f},
            },
        },
        FilterPresetSpec{
            "ocean_breeze",
            "Ocean Breeze",
            FilterCategory::FoodAndTravel,
            FilterLookParams{
                0.08f, 1.10f, 1.14f, 0.24f, -0.22f, -0.06f, 0.01f, 0.04f,
                Vec3{-0.05f, 0.02f, 0.07f},
                Vec3{0.02f, 0.03f, 0.02f},
            },
        },
        FilterPresetSpec{
            "city_break",
            "City Break",
            FilterCategory::FoodAndTravel,
            FilterLookParams{
                0.02f, 1.18f, 0.96f, 0.12f, -0.10f, 0.02f, 0.02f, 0.16f,
                Vec3{-0.03f, 0.01f, 0.05f},
                Vec3{0.05f, 0.02f, -0.02f},
            },
        },
    };
    return kPresets;
}

const FilterPresetSpec* FilterPresetCatalog::findPreset(std::string_view presetId) noexcept {
    for (const FilterPresetSpec& spec : builtInPresets()) {
        if (spec.id == presetId) {
            return &spec;
        }
    }
    return nullptr;
}

std::string FilterPresetCatalog::categoryName(FilterCategory cat) noexcept {
    switch (cat) {
        case FilterCategory::Cinematic:
            return "Cinematic";
        case FilterCategory::Vibrant:
            return "Vibrant";
        case FilterCategory::CoolAndRetro:
            return "Cool & Retro";
        case FilterCategory::Portrait:
            return "Portrait";
        case FilterCategory::Mono:
            return "Black & White";
        case FilterCategory::FoodAndTravel:
            return "Food & Travel";
        case FilterCategory::Utility:
        default:
            return "Utility";
    }
}

std::optional<EvaluatedClipFilter> FilterPresetCatalog::evaluateClipFilter(
    const Clip& clip,
    const RationalTime& clipLocalTime) {
    for (const EffectInstance& fx : clip.effects) {
        if (fx.definitionId != kFilterDefinitionId) {
            continue;
        }
        const auto pidIt = fx.parameters.find("presetId");
        if (pidIt == fx.parameters.end()) {
            continue;
        }
        const auto* pidStr = std::get_if<std::string>(&pidIt->second);
        if (pidStr == nullptr) {
            continue;
        }
        const FilterPresetSpec* spec = findPreset(*pidStr);
        if (spec == nullptr) {
            continue;
        }

        float intensity = 1.0f;
        if (const auto intIt = fx.parameters.find("intensity"); intIt != fx.parameters.end()) {
            if (const auto* animInt = std::get_if<AnimatableProperty<float>>(&intIt->second)) {
                intensity = std::clamp(animInt->evaluate(clipLocalTime), 0.0f, 1.0f);
            }
        }

        return EvaluatedClipFilter{
            spec->id,
            fx.enabled,
            intensity,
            spec->look,
        };
    }
    return std::nullopt;
}

bool FilterPresetCatalog::setOrUpdateClipFilter(Clip& clip,
                                                std::string_view presetId,
                                                float intensity,
                                                bool enabled) {
    const FilterPresetSpec* spec = findPreset(presetId);
    if (spec == nullptr) {
        return false;
    }

    const float clampedInt = std::clamp(intensity, 0.0f, 1.0f);

    for (EffectInstance& fx : clip.effects) {
        if (fx.definitionId == kFilterDefinitionId) {
            fx.displayName = "Filter: " + spec->displayName;
            fx.enabled = enabled;
            fx.parameters["presetId"] = spec->id;
            fx.parameters["intensity"] = AnimatableProperty<float>{clampedInt};
            return true;
        }
    }

    EffectInstance newFx;
    newFx.id = EffectId{"fx_filter_" + clip.id.value()};
    newFx.definitionId = std::string(kFilterDefinitionId);
    newFx.displayName = "Filter: " + spec->displayName;
    newFx.enabled = enabled;
    newFx.parameters["presetId"] = spec->id;
    newFx.parameters["intensity"] = AnimatableProperty<float>{clampedInt};
    clip.effects.push_back(std::move(newFx));
    return true;
}

bool FilterPresetCatalog::removeClipFilter(Clip& clip) {
    const auto oldSize = clip.effects.size();
    std::erase_if(clip.effects, [](const EffectInstance& fx) {
        return fx.definitionId == kFilterDefinitionId;
    });
    return clip.effects.size() != oldSize;
}

} // namespace cutpro::core
