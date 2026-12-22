#include <cutpro/core/model/transition_catalog.h>

#include <algorithm>
#include <variant>

namespace cutpro::core {

namespace {

[[nodiscard]] float readFloatParam(const ParameterMap& params,
                                   const char* key,
                                   float fallback) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return fallback;
    }
    if (const auto* animF = std::get_if<AnimatableProperty<float>>(&it->second)) {
        return animF->staticValue();
    }
    return fallback;
}

} // namespace

const std::vector<TransitionSpec>& TransitionCatalog::builtInTransitions() {
    static const std::vector<TransitionSpec> kCatalog = {
        TransitionSpec{
            "cross_dissolve",
            "cutpro.transition.cross_dissolve",
            "Cross Dissolve",
            TransitionCategory::Dissolve,
            0,
            RationalTime{15, kRate30},
            true,
            0.0f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "dip_to_black",
            "cutpro.transition.dip_to_black",
            "Dip to Black",
            TransitionCategory::Dissolve,
            1,
            RationalTime{18, kRate30},
            true,
            0.0f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "dip_to_white",
            "cutpro.transition.dip_to_white",
            "Dip to White",
            TransitionCategory::Dissolve,
            2,
            RationalTime{18, kRate30},
            true,
            0.0f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "wipe_left",
            "cutpro.transition.wipe_left",
            "Wipe Left",
            TransitionCategory::Wipe,
            3,
            RationalTime{15, kRate30},
            true,
            0.06f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "wipe_right",
            "cutpro.transition.wipe_right",
            "Wipe Right",
            TransitionCategory::Wipe,
            4,
            RationalTime{15, kRate30},
            true,
            0.06f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "wipe_up",
            "cutpro.transition.wipe_up",
            "Wipe Up",
            TransitionCategory::Wipe,
            5,
            RationalTime{15, kRate30},
            true,
            0.06f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "wipe_down",
            "cutpro.transition.wipe_down",
            "Wipe Down",
            TransitionCategory::Wipe,
            6,
            RationalTime{15, kRate30},
            true,
            0.06f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "slide_left",
            "cutpro.transition.slide_left",
            "Slide Left",
            TransitionCategory::Slide,
            7,
            RationalTime{15, kRate30},
            true,
            0.0f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "slide_right",
            "cutpro.transition.slide_right",
            "Slide Right",
            TransitionCategory::Slide,
            8,
            RationalTime{15, kRate30},
            true,
            0.0f,
            0.0f,
            1.0f,
        },
        TransitionSpec{
            "zoom_in",
            "cutpro.transition.zoom_in",
            "Zoom In",
            TransitionCategory::Motion,
            9,
            RationalTime{15, kRate30},
            true,
            0.0f,
            0.0f,
            1.65f,
        },
        TransitionSpec{
            "blur_dissolve",
            "cutpro.transition.blur_dissolve",
            "Blur Dissolve",
            TransitionCategory::Dissolve,
            10,
            RationalTime{18, kRate30},
            true,
            0.0f,
            0.035f,
            1.0f,
        },
    };
    return kCatalog;
}

const TransitionSpec* TransitionCatalog::findTransition(std::string_view idOrShaderId) noexcept {
    for (const TransitionSpec& spec : builtInTransitions()) {
        if (idOrShaderId == spec.id || idOrShaderId == spec.canonicalId) {
            return &spec;
        }
    }
    return nullptr;
}

std::string TransitionCatalog::categoryName(TransitionCategory cat) noexcept {
    switch (cat) {
        case TransitionCategory::Dissolve:
            return "Dissolve";
        case TransitionCategory::Wipe:
            return "Wipe";
        case TransitionCategory::Slide:
            return "Slide";
        case TransitionCategory::Motion:
        default:
            return "Motion";
    }
}

void TransitionCatalog::applyDefaultParameters(Transition& tr, const TransitionSpec& spec) {
    tr.shaderId = spec.canonicalId;
    tr.parameters["softness"] = AnimatableProperty<float>{spec.defaultSoftness};
    tr.parameters["blurRadius"] = AnimatableProperty<float>{spec.defaultBlurRadius};
    tr.parameters["zoomFactor"] = AnimatableProperty<float>{spec.defaultZoomFactor};
}

float TransitionCatalog::readSoftness(const Transition& tr, float fallback) {
    if (tr.parameters.contains("feather")) {
        return std::clamp(readFloatParam(tr.parameters, "feather", fallback), 0.0f, 0.5f);
    }
    return std::clamp(readFloatParam(tr.parameters, "softness", fallback), 0.0f, 0.5f);
}

float TransitionCatalog::readBlurRadius(const Transition& tr, float fallback) {
    return std::clamp(readFloatParam(tr.parameters, "blurRadius", fallback), 0.0f, 0.25f);
}

float TransitionCatalog::readZoomFactor(const Transition& tr, float fallback) {
    return std::clamp(readFloatParam(tr.parameters, "zoomFactor", fallback), 1.01f, 4.0f);
}

void TransitionCatalog::writeSoftness(Transition& tr, float softness) {
    tr.parameters["softness"] = AnimatableProperty<float>{std::clamp(softness, 0.0f, 0.5f)};
}

} // namespace cutpro::core
