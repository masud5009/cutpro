#include <cutpro/core/model/transition_catalog.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace cutpro::core {

namespace {

constexpr const char* kSoftnessKey = "softness";
constexpr const char* kLegacyFeatherKey = "feather";
constexpr const char* kBlurRadiusKey = "blurRadius";
constexpr const char* kZoomFactorKey = "zoomFactor";
constexpr const char* kDirectionAngleKey = "directionAngle";
constexpr const char* kEasingKey = "easing";
constexpr const char* kColorTintKey = "colorTint";
constexpr const char* kInvertKey = "invert";
constexpr const char* kLumaMattePathKey = "lumaMattePath";
constexpr const char* kPresetNameKey = "presetName";

[[nodiscard]] float finiteClamp(float v, float fallback, float lo, float hi) noexcept {
    return std::clamp(std::isfinite(v) ? v : fallback, lo, hi);
}

[[nodiscard]] float readFloatParam(const ParameterMap& params,
                                   const char* key,
                                   float fallback) {
    const auto it = params.find(key);
    if (it == params.end()) {
        return fallback;
    }
    if (const auto* animF = std::get_if<AnimatableProperty<float>>(&it->second)) {
        const float v = animF->staticValue();
        return std::isfinite(v) ? v : fallback;
    }
    return fallback;
}

[[nodiscard]] std::string readStringParam(const ParameterMap& params, const char* key) {
    const auto it = params.find(key);
    if (it != params.end()) {
        if (const auto* s = std::get_if<std::string>(&it->second)) {
            return *s;
        }
    }
    return {};
}

void writeStringParam(ParameterMap& params, const char* key, std::string value) {
    if (value.empty()) {
        params.erase(key);
    } else {
        params[key] = std::move(value);
    }
}

[[nodiscard]] constexpr bool isAsciiSpace(char c) noexcept {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

[[nodiscard]] std::string toLowerTrimmed(std::string_view s) {
    while (!s.empty() && isAsciiSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isAsciiSpace(s.back())) s.remove_suffix(1);
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

[[nodiscard]] TransitionSpec makeSpec(const char* id,
                                      const char* displayName,
                                      TransitionCategory category,
                                      int shaderMode,
                                      std::int64_t durationFrames30,
                                      float softness,
                                      float blurRadius,
                                      float zoomFactor) {
    TransitionSpec s;
    s.id = id;
    s.canonicalId = std::string("cutpro.transition.") + id;
    s.displayName = displayName;
    s.category = category;
    s.shaderMode = shaderMode;
    s.defaultDuration = RationalTime{durationFrames30, kRate30};
    s.supportsSingleClip = true;
    s.defaultSoftness = softness;
    s.defaultBlurRadius = blurRadius;
    s.defaultZoomFactor = zoomFactor;
    s.usesSoftness = softness > 0.0f;
    return s;
}

[[nodiscard]] std::vector<TransitionSpec> buildCatalog() {
    using Cat = TransitionCategory;
    std::vector<TransitionSpec> v;
    v.reserve(33);

    const auto add = [&v](TransitionSpec s, const char* keywords) -> TransitionSpec& {
        s.keywords = keywords;
        return v.emplace_back(std::move(s));
    };

    // ---- Modes 0..10: the original eleven. Ids, modes and defaults are load-bearing for
    //      existing projects and templates.
    add(makeSpec("cross_dissolve", "Cross Dissolve", Cat::Basic, 0, 15, 0.0f, 0.0f, 1.0f),
        "fade mix blend");
    add(makeSpec("dip_to_black", "Dip to Black", Cat::Basic, 1, 18, 0.0f, 0.0f, 1.0f),
        "fade out dark");
    add(makeSpec("dip_to_white", "Dip to White", Cat::Basic, 2, 18, 0.0f, 0.0f, 1.0f),
        "fade bright");
    add(makeSpec("wipe_left", "Wipe Left", Cat::Basic, 3, 15, 0.06f, 0.0f, 1.0f), "linear edge");
    add(makeSpec("wipe_right", "Wipe Right", Cat::Basic, 4, 15, 0.06f, 0.0f, 1.0f), "linear edge");
    add(makeSpec("wipe_up", "Wipe Up", Cat::Basic, 5, 15, 0.06f, 0.0f, 1.0f), "linear edge");
    add(makeSpec("wipe_down", "Wipe Down", Cat::Basic, 6, 15, 0.06f, 0.0f, 1.0f), "linear edge");
    add(makeSpec("slide_left", "Slide Left", Cat::Slide, 7, 15, 0.0f, 0.0f, 1.0f), "push move");
    add(makeSpec("slide_right", "Slide Right", Cat::Slide, 8, 15, 0.0f, 0.0f, 1.0f), "push move");
    add(makeSpec("zoom_in", "Zoom In", Cat::Zoom, 9, 15, 0.0f, 0.0f, 1.65f), "scale punch")
        .zoomLabel = "Zoom Amount";
    add(makeSpec("blur_dissolve", "Blur Dissolve", Cat::Blur, 10, 18, 0.0f, 0.035f, 1.0f),
        "soft defocus fade")
        .blurLabel = "Blur Radius";

    // ---- Modes 11..21: `transition.frag`
    add(makeSpec("zoom_out", "Zoom Out", Cat::Zoom, 11, 15, 0.0f, 0.0f, 1.65f),
        "scale pull back")
        .zoomLabel = "Zoom Amount";
    add(makeSpec("slide_up", "Slide Up", Cat::Slide, 12, 15, 0.0f, 0.0f, 1.0f), "push move");
    add(makeSpec("slide_down", "Slide Down", Cat::Slide, 13, 15, 0.0f, 0.0f, 1.0f), "push move");
    for (const bool cw : {true, false}) {
        TransitionSpec& s = add(makeSpec(cw ? "spin_cw" : "spin_ccw",
                                         cw ? "Spin Clockwise" : "Spin Counter-Clockwise",
                                         Cat::Spin,
                                         cw ? 14 : 15,
                                         18,
                                         0.0f,
                                         0.06f,
                                         1.4f),
                                "rotate roll turn whirl");
        s.blurLabel = "Spin Blur";
        s.zoomLabel = "Zoom Amount";
    }
    add(makeSpec("iris_circle", "Iris Circle", Cat::Mask, 16, 18, 0.05f, 0.0f, 1.0f),
        "round shape wipe reveal")
        .invertLabel = "Close Inward";
    add(makeSpec("wipe_diamond", "Diamond Wipe", Cat::Mask, 17, 18, 0.05f, 0.0f, 1.0f),
        "rhombus shape reveal")
        .invertLabel = "Close Inward";
    {
        TransitionSpec& s =
            add(makeSpec("wipe_diagonal", "Diagonal Wipe", Cat::Mask, 18, 15, 0.06f, 0.0f, 1.0f),
                "corner angle linear");
        s.usesDirection = true;
        s.defaultDirectionAngle = 45.0f;
    }
    add(makeSpec("camera_flash", "Camera Flash", Cat::Flash, 19, 12, 0.0f, 0.05f, 1.0f),
        "exposure bloom white strobe photo")
        .blurLabel = "Bloom Radius";
    add(makeSpec("split_horizontal", "Split Horizontal", Cat::Split, 20, 18, 0.02f, 0.0f, 1.0f),
        "barn door open close halves left right")
        .invertLabel = "Close Doors";
    add(makeSpec("split_vertical", "Split Vertical", Cat::Split, 21, 18, 0.02f, 0.0f, 1.0f),
        "barn door open close halves top bottom")
        .invertLabel = "Close Doors";

    // ---- Modes 22..32: `transition_advanced.frag`
    {
        TransitionSpec& s = add(makeSpec("zoom_blur_through",
                                         "Zoom Blur Through",
                                         Cat::Zoom,
                                         22,
                                         18,
                                         0.0f,
                                         0.12f,
                                         2.0f),
                                "radial warp speed punch");
        s.blurLabel = "Blur Strength";
        s.zoomLabel = "Zoom Amount";
    }
    {
        TransitionSpec& s =
            add(makeSpec("glitch_rgb", "RGB Glitch", Cat::Glitch, 23, 12, 0.0f, 0.06f, 1.0f),
                "chromatic digital split channel");
        s.blurLabel = "Glitch Intensity";
        s.usesDirection = true;
    }
    add(makeSpec("glitch_scanline", "Scanline Glitch", Cat::Glitch, 24, 12, 0.0f, 0.08f, 1.0f),
        "vhs crt tear tv digital")
        .blurLabel = "Glitch Intensity";
    add(makeSpec("whip_pan_left", "Whip Pan Left", Cat::Camera, 25, 12, 0.0f, 0.16f, 1.0f),
        "swish fast motion blur")
        .blurLabel = "Motion Blur";
    add(makeSpec("whip_pan_right", "Whip Pan Right", Cat::Camera, 26, 12, 0.0f, 0.16f, 1.0f),
        "swish fast motion blur")
        .blurLabel = "Motion Blur";
    add(makeSpec("camera_shake_cut", "Camera Shake Cut", Cat::Camera, 27, 12, 0.0f, 0.05f, 1.0f),
        "handheld impact hit jolt")
        .blurLabel = "Shake Intensity";
    add(makeSpec("flip_3d_y", "3D Flip", Cat::ThreeD, 28, 21, 0.0f, 0.0f, 1.6f),
        "card turn perspective rotate")
        .zoomLabel = "Perspective";
    add(makeSpec("cube_rotate_3d", "3D Cube Rotate", Cat::ThreeD, 29, 21, 0.0f, 0.0f, 1.6f),
        "box perspective turn")
        .zoomLabel = "Perspective";
    {
        TransitionSpec& s =
            add(makeSpec("motion_pull_in", "Motion Pull In", Cat::Motion, 30, 15, 0.0f, 0.08f, 1.3f),
                "directional velocity blur over");
        s.blurLabel = "Motion Blur";
        s.zoomLabel = "Zoom Amount";
        s.usesDirection = true;
        s.defaultDirectionAngle = 180.0f;
    }
    {
        TransitionSpec& s = add(
            makeSpec("motion_push_blur", "Motion Push Blur", Cat::Motion, 31, 15, 0.0f, 0.1f, 1.0f),
            "directional velocity shove");
        s.blurLabel = "Motion Blur";
        s.usesDirection = true;
        s.defaultDirectionAngle = 270.0f;
    }
    {
        TransitionSpec& s =
            add(makeSpec("custom_luma_wipe", "Luma Matte Wipe", Cat::Custom, 32, 24, 0.1f, 0.0f, 1.0f),
                "gradient image mask grayscale brightness");
        s.usesLumaMatte = true;
        s.invertLabel = "Invert Matte";
    }
    return v;
}

} // namespace

const std::vector<TransitionSpec>& TransitionCatalog::builtInTransitions() {
    static const std::vector<TransitionSpec> kCatalog = buildCatalog();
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

std::string TransitionCatalog::categoryName(TransitionCategory cat) {
    switch (cat) {
        case TransitionCategory::Basic: return "Basic";
        case TransitionCategory::Zoom: return "Zoom";
        case TransitionCategory::Slide: return "Slide";
        case TransitionCategory::Spin: return "Spin";
        case TransitionCategory::Blur: return "Blur";
        case TransitionCategory::Glitch: return "Glitch";
        case TransitionCategory::Mask: return "Mask";
        case TransitionCategory::Flash: return "Flash";
        case TransitionCategory::Split: return "Split";
        case TransitionCategory::Camera: return "Camera";
        case TransitionCategory::ThreeD: return "3D";
        case TransitionCategory::Motion: return "Motion";
        case TransitionCategory::Custom: return "Custom";
    }
    return "Basic";
}

const std::vector<TransitionCategory>& TransitionCatalog::allCategories() {
    static const std::vector<TransitionCategory> kAll = {
        TransitionCategory::Basic,  TransitionCategory::Zoom,   TransitionCategory::Slide,
        TransitionCategory::Spin,   TransitionCategory::Blur,   TransitionCategory::Glitch,
        TransitionCategory::Mask,   TransitionCategory::Flash,  TransitionCategory::Split,
        TransitionCategory::Camera, TransitionCategory::ThreeD, TransitionCategory::Motion,
        TransitionCategory::Custom,
    };
    return kAll;
}

bool TransitionCatalog::matchesFilter(std::string_view categoryNameText,
                                      std::string_view haystack,
                                      std::string_view categoryFilter,
                                      std::string_view searchQuery) {
    const std::string cat = toLowerTrimmed(categoryFilter);
    if (!cat.empty() && cat != "all" && cat != toLowerTrimmed(categoryNameText)) {
        return false;
    }
    const std::string hay = toLowerTrimmed(haystack);
    const std::string query = toLowerTrimmed(searchQuery);
    std::size_t pos = 0;
    while (pos < query.size()) {
        std::size_t end = pos;
        while (end < query.size() && !isAsciiSpace(query[end])) ++end;
        if (end > pos && hay.find(query.substr(pos, end - pos)) == std::string::npos) {
            return false;
        }
        pos = end + 1;
    }
    return true;
}

std::vector<const TransitionSpec*> TransitionCatalog::filterTransitions(
    std::string_view categoryFilter,
    std::string_view searchQuery) {
    std::vector<const TransitionSpec*> out;
    for (const TransitionSpec& spec : builtInTransitions()) {
        const std::string cat = categoryName(spec.category);
        const std::string haystack =
            spec.displayName + " " + spec.id + " " + cat + " " + spec.keywords;
        if (matchesFilter(cat, haystack, categoryFilter, searchQuery)) {
            out.push_back(&spec);
        }
    }
    return out;
}

void TransitionCatalog::applyDefaultParameters(Transition& tr, const TransitionSpec& spec) {
    tr.shaderId = spec.canonicalId;
    tr.parameters[kSoftnessKey] = AnimatableProperty<float>{spec.defaultSoftness};
    tr.parameters[kBlurRadiusKey] = AnimatableProperty<float>{spec.defaultBlurRadius};
    tr.parameters[kZoomFactorKey] = AnimatableProperty<float>{spec.defaultZoomFactor};
    if (spec.usesDirection) {
        tr.parameters[kDirectionAngleKey] = AnimatableProperty<float>{spec.defaultDirectionAngle};
    } else {
        tr.parameters.erase(kDirectionAngleKey);
    }
    for (const char* key :
         {kLegacyFeatherKey, kEasingKey, kColorTintKey, kInvertKey, kPresetNameKey}) {
        tr.parameters.erase(key);
    }
    if (!spec.usesLumaMatte) {
        tr.parameters.erase(kLumaMattePathKey);
    }
}

float TransitionCatalog::readSoftness(const Transition& tr, float fallback) {
    const char* key = tr.parameters.contains(kLegacyFeatherKey) ? kLegacyFeatherKey : kSoftnessKey;
    return std::clamp(readFloatParam(tr.parameters, key, fallback), 0.0f, kMaxSoftness);
}

float TransitionCatalog::readBlurRadius(const Transition& tr, float fallback) {
    return std::clamp(
        readFloatParam(tr.parameters, kBlurRadiusKey, fallback), 0.0f, kMaxBlurRadius);
}

float TransitionCatalog::readZoomFactor(const Transition& tr, float fallback) {
    return std::clamp(
        readFloatParam(tr.parameters, kZoomFactorKey, fallback), kMinZoomFactor, kMaxZoomFactor);
}

float TransitionCatalog::readDirectionAngle(const Transition& tr, float fallback) {
    return std::clamp(readFloatParam(tr.parameters, kDirectionAngleKey, fallback), -360.0f, 360.0f);
}

TransitionEasing TransitionCatalog::readEasing(const Transition& tr) {
    return parseEasing(readStringParam(tr.parameters, kEasingKey))
        .value_or(TransitionEasing::Linear);
}

ColorRGBA TransitionCatalog::readColorTint(const Transition& tr) {
    const ColorRGBA none{1.0f, 1.0f, 1.0f, 0.0f};
    const auto it = tr.parameters.find(kColorTintKey);
    if (it == tr.parameters.end()) {
        return none;
    }
    const auto* prop = std::get_if<AnimatableProperty<ColorRGBA>>(&it->second);
    if (prop == nullptr) {
        return none;
    }
    const ColorRGBA c = prop->staticValue();
    return ColorRGBA{finiteClamp(c.r, 1.0f, 0.0f, 1.0f),
                     finiteClamp(c.g, 1.0f, 0.0f, 1.0f),
                     finiteClamp(c.b, 1.0f, 0.0f, 1.0f),
                     finiteClamp(c.a, 0.0f, 0.0f, 1.0f)};
}

bool TransitionCatalog::readInvert(const Transition& tr) {
    const auto it = tr.parameters.find(kInvertKey);
    if (it == tr.parameters.end()) {
        return false;
    }
    const auto* b = std::get_if<bool>(&it->second);
    return b != nullptr && *b;
}

std::string TransitionCatalog::readLumaMattePath(const Transition& tr) {
    return readStringParam(tr.parameters, kLumaMattePathKey);
}

std::string TransitionCatalog::readPresetName(const Transition& tr) {
    return readStringParam(tr.parameters, kPresetNameKey);
}

void TransitionCatalog::writeSoftness(Transition& tr, float softness) {
    // `feather` wins on read, so a legacy value has to go or this edit would have no effect.
    tr.parameters.erase(kLegacyFeatherKey);
    tr.parameters[kSoftnessKey] =
        AnimatableProperty<float>{finiteClamp(softness, 0.0f, 0.0f, kMaxSoftness)};
}

void TransitionCatalog::writeBlurRadius(Transition& tr, float radius) {
    tr.parameters[kBlurRadiusKey] =
        AnimatableProperty<float>{finiteClamp(radius, 0.0f, 0.0f, kMaxBlurRadius)};
}

void TransitionCatalog::writeZoomFactor(Transition& tr, float zoom) {
    tr.parameters[kZoomFactorKey] =
        AnimatableProperty<float>{finiteClamp(zoom, kMinZoomFactor, kMinZoomFactor, kMaxZoomFactor)};
}

void TransitionCatalog::writeDirectionAngle(Transition& tr, float degrees) {
    tr.parameters[kDirectionAngleKey] =
        AnimatableProperty<float>{finiteClamp(degrees, 0.0f, -360.0f, 360.0f)};
}

void TransitionCatalog::writeEasing(Transition& tr, TransitionEasing easing) {
    if (easing == TransitionEasing::Linear) {
        tr.parameters.erase(kEasingKey);
    } else {
        tr.parameters[kEasingKey] = std::string(easingName(easing));
    }
}

void TransitionCatalog::writeColorTint(Transition& tr, const ColorRGBA& tint) {
    tr.parameters[kColorTintKey] =
        AnimatableProperty<ColorRGBA>{ColorRGBA{finiteClamp(tint.r, 1.0f, 0.0f, 1.0f),
                                                finiteClamp(tint.g, 1.0f, 0.0f, 1.0f),
                                                finiteClamp(tint.b, 1.0f, 0.0f, 1.0f),
                                                finiteClamp(tint.a, 0.0f, 0.0f, 1.0f)}};
}

void TransitionCatalog::writeInvert(Transition& tr, bool invert) {
    if (invert) {
        tr.parameters[kInvertKey] = true;
    } else {
        tr.parameters.erase(kInvertKey);
    }
}

void TransitionCatalog::writeLumaMattePath(Transition& tr, std::string utf8Path) {
    writeStringParam(tr.parameters, kLumaMattePathKey, std::move(utf8Path));
}

void TransitionCatalog::writePresetName(Transition& tr, std::string name) {
    writeStringParam(tr.parameters, kPresetNameKey, std::move(name));
}

std::string TransitionCatalog::displayNameFor(const Transition& tr) {
    if (std::string preset = readPresetName(tr); !preset.empty()) {
        return preset;
    }
    const TransitionSpec* spec = findTransition(tr.shaderId);
    return (spec != nullptr) ? spec->displayName : tr.shaderId;
}

float TransitionCatalog::applyEasing(TransitionEasing easing, float u) noexcept {
    if (!(u > 0.0f)) { // Also catches NaN
        return 0.0f;
    }
    if (u >= 1.0f) {
        return 1.0f;
    }
    float r = u;
    switch (easing) {
        case TransitionEasing::Linear:
            break;
        case TransitionEasing::EaseIn:
            r = u * u * u;
            break;
        case TransitionEasing::EaseOut: {
            const float v = 1.0f - u;
            r = 1.0f - v * v * v;
            break;
        }
        case TransitionEasing::EaseInOut: {
            const float v = 1.0f - u;
            r = (u < 0.5f) ? 4.0f * u * u * u : 1.0f - 4.0f * v * v * v;
            break;
        }
        case TransitionEasing::Bounce: {
            constexpr float n = 7.5625f;
            constexpr float d = 2.75f;
            if (u < 1.0f / d) {
                r = n * u * u;
            } else if (u < 2.0f / d) {
                const float v = u - 1.5f / d;
                r = n * v * v + 0.75f;
            } else if (u < 2.5f / d) {
                const float v = u - 2.25f / d;
                r = n * v * v + 0.9375f;
            } else {
                const float v = u - 2.625f / d;
                r = n * v * v + 0.984375f;
            }
            break;
        }
    }
    return std::clamp(r, 0.0f, 1.0f);
}

const char* TransitionCatalog::easingName(TransitionEasing easing) noexcept {
    switch (easing) {
        case TransitionEasing::Linear: return "Linear";
        case TransitionEasing::EaseIn: return "EaseIn";
        case TransitionEasing::EaseOut: return "EaseOut";
        case TransitionEasing::EaseInOut: return "EaseInOut";
        case TransitionEasing::Bounce: return "Bounce";
    }
    return "Linear";
}

std::optional<TransitionEasing> TransitionCatalog::parseEasing(std::string_view name) noexcept {
    for (const TransitionEasing e : {TransitionEasing::Linear,
                                     TransitionEasing::EaseIn,
                                     TransitionEasing::EaseOut,
                                     TransitionEasing::EaseInOut,
                                     TransitionEasing::Bounce}) {
        if (name == easingName(e)) {
            return e;
        }
    }
    return std::nullopt;
}

} // namespace cutpro::core
