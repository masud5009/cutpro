#include <cutpro/core/model/custom_transition_preset.h>

#include <algorithm>

namespace cutpro::core {

namespace {

[[nodiscard]] std::string_view trimAscii(std::string_view s) noexcept {
    constexpr std::string_view kSpace = " \t\r\n\v\f";
    const auto b = s.find_first_not_of(kSpace);
    if (b == std::string_view::npos) {
        return {};
    }
    return s.substr(b, s.find_last_not_of(kSpace) - b + 1);
}

} // namespace

std::string makeTransitionPresetId(std::string_view name) {
    constexpr std::size_t kMaxSlugLength = 64;
    std::string out;
    for (const char ch : name) {
        if (out.size() >= kMaxSlugLength) {
            break;
        }
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
        } else if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else if (!out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    return out.empty() ? std::string("custom_transition") : out;
}

Result<CustomTransitionPreset> makePresetFromTransition(const Transition& tr,
                                                        std::string_view name) {
    const std::string_view clean = trimAscii(name);
    if (clean.empty()) {
        return Err(ErrorCode::InvalidArgument, "Transition preset name cannot be empty");
    }
    const TransitionSpec* spec = TransitionCatalog::findTransition(tr.shaderId);
    if (spec == nullptr) {
        return Err(ErrorCode::NotFound, "Unknown base transition '" + tr.shaderId + "'");
    }

    CustomTransitionPreset p;
    p.id = makeTransitionPresetId(clean);
    p.name = std::string(clean);
    p.baseTransitionId = spec->id;
    p.duration = tr.duration;
    p.alignment = tr.alignment;
    p.softness = TransitionCatalog::readSoftness(tr, spec->defaultSoftness);
    p.blurRadius = TransitionCatalog::readBlurRadius(tr, spec->defaultBlurRadius);
    p.zoomFactor = TransitionCatalog::readZoomFactor(tr, spec->defaultZoomFactor);
    p.directionAngle = TransitionCatalog::readDirectionAngle(tr, spec->defaultDirectionAngle);
    p.easing = TransitionCatalog::readEasing(tr);
    p.colorTint = TransitionCatalog::readColorTint(tr);
    p.invert = TransitionCatalog::readInvert(tr);
    if (spec->usesLumaMatte) {
        p.lumaMattePath = TransitionCatalog::readLumaMattePath(tr);
    }
    return p;
}

Result<void> applyPresetToTransition(const CustomTransitionPreset& preset,
                                     Transition& tr,
                                     Rational sequenceFrameRate) {
    const TransitionSpec* spec = TransitionCatalog::findTransition(preset.baseTransitionId);
    if (spec == nullptr) {
        return Err(ErrorCode::NotFound,
                   "Unknown base transition '" + preset.baseTransitionId + "'");
    }
    if (!preset.duration.isValid() || preset.duration.value() <= 0) {
        return Err(ErrorCode::InvalidArgument, "Transition preset duration must be positive");
    }

    TransitionCatalog::applyDefaultParameters(tr, *spec);
    TransitionCatalog::writeSoftness(tr, preset.softness);
    TransitionCatalog::writeBlurRadius(tr, preset.blurRadius);
    TransitionCatalog::writeZoomFactor(tr, preset.zoomFactor);
    if (spec->usesDirection) {
        TransitionCatalog::writeDirectionAngle(tr, preset.directionAngle);
    }
    TransitionCatalog::writeEasing(tr, preset.easing);
    if (preset.colorTint.a > 0.0f) {
        TransitionCatalog::writeColorTint(tr, preset.colorTint);
    }
    TransitionCatalog::writeInvert(tr, preset.invert && !spec->invertLabel.empty());
    if (spec->usesLumaMatte) {
        TransitionCatalog::writeLumaMattePath(tr, preset.lumaMattePath);
    }
    TransitionCatalog::writePresetName(tr, preset.name);

    tr.alignment = preset.alignment;
    tr.duration = std::max(RationalTime{1, sequenceFrameRate},
                           preset.duration.rescaledTo(sequenceFrameRate, RoundingMode::Nearest));
    return Result<void>::ok();
}

} // namespace cutpro::core
