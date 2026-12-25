#include <cutpro/core/serialization/project_serializer.h>

#include <cutpro/core/model/color_grade_ops.h>

#include <cutpro/core/math/clip_animation_evaluator.h>
#include <cutpro/core/model/media_library.h>
#include <cutpro/core/model/canvas_presets.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutpro::core {

namespace {

using Json = nlohmann::json;

[[nodiscard]] std::string pathToUtf8String(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    std::string out;
    out.reserve(u8.size());
    for (const char8_t ch : u8) {
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

[[nodiscard]] std::filesystem::path utf8StringToPath(std::string_view utf8) {
    std::u8string u8;
    u8.reserve(utf8.size());
    for (const char ch : utf8) {
        u8.push_back(static_cast<char8_t>(static_cast<unsigned char>(ch)));
    }
    return std::filesystem::path(u8);
}

// ---- Enum string tables ----

[[nodiscard]] const char* toString(ColorPrimaries v) noexcept {
    switch (v) {
        case ColorPrimaries::BT601: return "bt601";
        case ColorPrimaries::BT709: return "bt709";
        case ColorPrimaries::BT2020: return "bt2020";
    }
    return "bt709";
}

[[nodiscard]] Result<ColorPrimaries> parseColorPrimaries(std::string_view s) {
    if (s == "bt601") return ColorPrimaries::BT601;
    if (s == "bt709") return ColorPrimaries::BT709;
    if (s == "bt2020") return ColorPrimaries::BT2020;
    return Err(ErrorCode::ParseError, "Unknown ColorPrimaries: " + std::string(s));
}

[[nodiscard]] const char* toString(TransferCharacteristics v) noexcept {
    switch (v) {
        case TransferCharacteristics::BT709: return "bt709";
        case TransferCharacteristics::SRGB: return "srgb";
        case TransferCharacteristics::PQ: return "pq";
        case TransferCharacteristics::HLG: return "hlg";
        case TransferCharacteristics::Linear: return "linear";
    }
    return "bt709";
}

[[nodiscard]] Result<TransferCharacteristics> parseTransfer(std::string_view s) {
    if (s == "bt709") return TransferCharacteristics::BT709;
    if (s == "srgb") return TransferCharacteristics::SRGB;
    if (s == "pq") return TransferCharacteristics::PQ;
    if (s == "hlg") return TransferCharacteristics::HLG;
    if (s == "linear") return TransferCharacteristics::Linear;
    return Err(ErrorCode::ParseError, "Unknown TransferCharacteristics: " + std::string(s));
}

[[nodiscard]] const char* toString(MatrixCoefficients v) noexcept {
    switch (v) {
        case MatrixCoefficients::IdentityRGB: return "identity_rgb";
        case MatrixCoefficients::BT601: return "bt601";
        case MatrixCoefficients::BT709: return "bt709";
        case MatrixCoefficients::BT2020NCL: return "bt2020_ncl";
    }
    return "bt709";
}

[[nodiscard]] Result<MatrixCoefficients> parseMatrix(std::string_view s) {
    if (s == "identity_rgb") return MatrixCoefficients::IdentityRGB;
    if (s == "bt601") return MatrixCoefficients::BT601;
    if (s == "bt709") return MatrixCoefficients::BT709;
    if (s == "bt2020_ncl") return MatrixCoefficients::BT2020NCL;
    return Err(ErrorCode::ParseError, "Unknown MatrixCoefficients: " + std::string(s));
}

[[nodiscard]] const char* toString(ColorRange v) noexcept {
    switch (v) {
        case ColorRange::Limited: return "limited";
        case ColorRange::Full: return "full";
    }
    return "limited";
}

[[nodiscard]] Result<ColorRange> parseColorRange(std::string_view s) {
    if (s == "limited") return ColorRange::Limited;
    if (s == "full") return ColorRange::Full;
    return Err(ErrorCode::ParseError, "Unknown ColorRange: " + std::string(s));
}

[[nodiscard]] const char* toString(InterpolationMode v) noexcept {
    switch (v) {
        case InterpolationMode::Hold: return "hold";
        case InterpolationMode::Linear: return "linear";
        case InterpolationMode::Bezier: return "bezier";
    }
    return "linear";
}

[[nodiscard]] Result<InterpolationMode> parseInterpolation(std::string_view s) {
    if (s == "hold") return InterpolationMode::Hold;
    if (s == "linear") return InterpolationMode::Linear;
    if (s == "bezier") return InterpolationMode::Bezier;
    return Err(ErrorCode::ParseError, "Unknown InterpolationMode: " + std::string(s));
}

[[nodiscard]] const char* toString(TangentMode v) noexcept {
    switch (v) {
        case TangentMode::Smooth: return "smooth";
        case TangentMode::Aligned: return "aligned";
        case TangentMode::Broken: return "broken";
    }
    return "smooth";
}

[[nodiscard]] Result<TangentMode> parseTangentMode(std::string_view s) {
    if (s == "smooth") return TangentMode::Smooth;
    if (s == "aligned") return TangentMode::Aligned;
    if (s == "broken") return TangentMode::Broken;
    return Err(ErrorCode::ParseError, "Unknown TangentMode: " + std::string(s));
}

[[nodiscard]] const char* toString(BlendMode v) noexcept {
    switch (v) {
        case BlendMode::Normal: return "normal";
        case BlendMode::Multiply: return "multiply";
        case BlendMode::Screen: return "screen";
        case BlendMode::Overlay: return "overlay";
        case BlendMode::SoftLight: return "soft_light";
        case BlendMode::HardLight: return "hard_light";
        case BlendMode::ColorDodge: return "color_dodge";
        case BlendMode::ColorBurn: return "color_burn";
        case BlendMode::Add: return "add";
        case BlendMode::Darken: return "darken";
        case BlendMode::Lighten: return "lighten";
        case BlendMode::Difference: return "difference";
        case BlendMode::Exclusion: return "exclusion";
        case BlendMode::Luminosity: return "luminosity";
        case BlendMode::LinearBurn: return "linear_burn";
        case BlendMode::DarkerColor: return "darker_color";
        case BlendMode::LighterColor: return "lighter_color";
        case BlendMode::VividLight: return "vivid_light";
        case BlendMode::LinearLight: return "linear_light";
        case BlendMode::PinLight: return "pin_light";
        case BlendMode::HardMix: return "hard_mix";
        case BlendMode::Subtract: return "subtract";
        case BlendMode::Divide: return "divide";
        case BlendMode::Hue: return "hue";
        case BlendMode::Saturation: return "saturation";
        case BlendMode::Color: return "color";
    }
    return "normal";
}

[[nodiscard]] Result<BlendMode> parseBlendMode(std::string_view s) {
    if (s == "normal") return BlendMode::Normal;
    if (s == "multiply") return BlendMode::Multiply;
    if (s == "screen") return BlendMode::Screen;
    if (s == "overlay") return BlendMode::Overlay;
    if (s == "soft_light") return BlendMode::SoftLight;
    if (s == "hard_light") return BlendMode::HardLight;
    if (s == "color_dodge") return BlendMode::ColorDodge;
    if (s == "color_burn") return BlendMode::ColorBurn;
    if (s == "add" || s == "linear_dodge") return BlendMode::Add;
    if (s == "darken") return BlendMode::Darken;
    if (s == "lighten") return BlendMode::Lighten;
    if (s == "difference") return BlendMode::Difference;
    if (s == "exclusion") return BlendMode::Exclusion;
    if (s == "luminosity") return BlendMode::Luminosity;
    if (s == "linear_burn") return BlendMode::LinearBurn;
    if (s == "darker_color") return BlendMode::DarkerColor;
    if (s == "lighter_color") return BlendMode::LighterColor;
    if (s == "vivid_light") return BlendMode::VividLight;
    if (s == "linear_light") return BlendMode::LinearLight;
    if (s == "pin_light") return BlendMode::PinLight;
    if (s == "hard_mix") return BlendMode::HardMix;
    if (s == "subtract") return BlendMode::Subtract;
    if (s == "divide") return BlendMode::Divide;
    if (s == "hue") return BlendMode::Hue;
    if (s == "saturation") return BlendMode::Saturation;
    if (s == "color") return BlendMode::Color;
    return Err(ErrorCode::ParseError, "Unknown BlendMode: " + std::string(s));
}

[[nodiscard]] const char* toString(MediaKind v) noexcept {
    switch (v) {
        case MediaKind::Video: return "video";
        case MediaKind::Audio: return "audio";
        case MediaKind::VideoAudio: return "video_audio";
        case MediaKind::Image: return "image";
        case MediaKind::Lut: return "lut";
        case MediaKind::Sticker: return "sticker";
        case MediaKind::Font: return "font";
    }
    return "video_audio";
}

[[nodiscard]] Result<MediaKind> parseMediaKind(std::string_view s) {
    if (s == "video") return MediaKind::Video;
    if (s == "audio") return MediaKind::Audio;
    if (s == "video_audio") return MediaKind::VideoAudio;
    if (s == "image") return MediaKind::Image;
    if (s == "lut") return MediaKind::Lut;
    if (s == "sticker") return MediaKind::Sticker;
    if (s == "font") return MediaKind::Font;
    return Err(ErrorCode::ParseError, "Unknown MediaKind: " + std::string(s));
}

[[nodiscard]] const char* toString(ProxyStatus v) noexcept {
    switch (v) {
        case ProxyStatus::None: return "none";
        case ProxyStatus::Queued: return "queued";
        case ProxyStatus::Generating: return "generating";
        case ProxyStatus::Ready: return "ready";
        case ProxyStatus::Failed: return "failed";
    }
    return "none";
}

[[nodiscard]] Result<ProxyStatus> parseProxyStatus(std::string_view s) {
    if (s == "none") return ProxyStatus::None;
    if (s == "queued") return ProxyStatus::Queued;
    if (s == "generating") return ProxyStatus::Generating;
    if (s == "ready") return ProxyStatus::Ready;
    if (s == "failed") return ProxyStatus::Failed;
    return Err(ErrorCode::ParseError, "Unknown ProxyStatus: " + std::string(s));
}

[[nodiscard]] const char* toString(TimeRemapMode v) noexcept {
    switch (v) {
        case TimeRemapMode::Constant: return "constant";
        case TimeRemapMode::SpeedRampCurve: return "speed_ramp_curve";
        case TimeRemapMode::FreezeFrame: return "freeze_frame";
    }
    return "constant";
}

[[nodiscard]] Result<TimeRemapMode> parseTimeRemapMode(std::string_view s) {
    if (s == "constant") return TimeRemapMode::Constant;
    if (s == "speed_ramp_curve") return TimeRemapMode::SpeedRampCurve;
    if (s == "freeze_frame") return TimeRemapMode::FreezeFrame;
    return Err(ErrorCode::ParseError, "Unknown TimeRemapMode: " + std::string(s));
}

[[nodiscard]] const char* toString(FrameBlendMode v) noexcept {
    switch (v) {
        case FrameBlendMode::Nearest: return "nearest";
        case FrameBlendMode::FrameBlend: return "frame_blend";
        case FrameBlendMode::OpticalFlow: return "optical_flow";
    }
    return "nearest";
}

[[nodiscard]] Result<FrameBlendMode> parseFrameBlendMode(std::string_view s) {
    if (s == "nearest") return FrameBlendMode::Nearest;
    if (s == "frame_blend") return FrameBlendMode::FrameBlend;
    if (s == "optical_flow") return FrameBlendMode::OpticalFlow;
    return Err(ErrorCode::ParseError, "Unknown FrameBlendMode: " + std::string(s));
}

[[nodiscard]] const char* toString(MaskShapeType v) noexcept {
    switch (v) {
        case MaskShapeType::Rectangle: return "rectangle";
        case MaskShapeType::Ellipse: return "ellipse";
        case MaskShapeType::BezierPath: return "bezier_path";
    }
    return "rectangle";
}

[[nodiscard]] Result<MaskShapeType> parseMaskShapeType(std::string_view s) {
    if (s == "rectangle") return MaskShapeType::Rectangle;
    if (s == "ellipse") return MaskShapeType::Ellipse;
    if (s == "bezier_path") return MaskShapeType::BezierPath;
    return Err(ErrorCode::ParseError, "Unknown MaskShapeType: " + std::string(s));
}

[[nodiscard]] const char* toString(MaskCombineMode v) noexcept {
    switch (v) {
        case MaskCombineMode::Add: return "add";
        case MaskCombineMode::Subtract: return "subtract";
        case MaskCombineMode::Intersect: return "intersect";
    }
    return "add";
}

[[nodiscard]] Result<MaskCombineMode> parseMaskCombineMode(std::string_view s) {
    if (s == "add") return MaskCombineMode::Add;
    if (s == "subtract") return MaskCombineMode::Subtract;
    if (s == "intersect") return MaskCombineMode::Intersect;
    return Err(ErrorCode::ParseError, "Unknown MaskCombineMode: " + std::string(s));
}

[[nodiscard]] const char* toString(TrackerBindingMode v) noexcept {
    switch (v) {
        case TrackerBindingMode::Position: return "position";
        case TrackerBindingMode::PositionScale: return "position_scale";
        case TrackerBindingMode::PositionScaleRotation: return "position_scale_rotation";
    }
    return "position_scale_rotation";
}

[[nodiscard]] Result<TrackerBindingMode> parseTrackerBindingMode(std::string_view s) {
    if (s == "position") return TrackerBindingMode::Position;
    if (s == "position_scale") return TrackerBindingMode::PositionScale;
    if (s == "position_scale_rotation") return TrackerBindingMode::PositionScaleRotation;
    return Err(ErrorCode::ParseError, "Unknown TrackerBindingMode: " + std::string(s));
}

[[nodiscard]] const char* toString(CutAlignment v) noexcept {
    switch (v) {
        case CutAlignment::In: return "in";
        case CutAlignment::Center: return "center";
        case CutAlignment::Out: return "out";
    }
    return "center";
}

[[nodiscard]] Result<CutAlignment> parseCutAlignment(std::string_view s) {
    if (s == "in") return CutAlignment::In;
    if (s == "center") return CutAlignment::Center;
    if (s == "out") return CutAlignment::Out;
    return Err(ErrorCode::ParseError, "Unknown CutAlignment: " + std::string(s));
}

[[nodiscard]] const char* toString(EqFilterType v) noexcept {
    switch (v) {
        case EqFilterType::HighPass: return "high_pass";
        case EqFilterType::LowShelf: return "low_shelf";
        case EqFilterType::Peaking: return "peaking";
        case EqFilterType::HighShelf: return "high_shelf";
        case EqFilterType::LowPass: return "low_pass";
    }
    return "peaking";
}

[[nodiscard]] Result<EqFilterType> parseEqFilterType(std::string_view s) {
    if (s == "high_pass") return EqFilterType::HighPass;
    if (s == "low_shelf") return EqFilterType::LowShelf;
    if (s == "peaking") return EqFilterType::Peaking;
    if (s == "high_shelf") return EqFilterType::HighShelf;
    if (s == "low_pass") return EqFilterType::LowPass;
    return Err(ErrorCode::ParseError, "Unknown EqFilterType: " + std::string(s));
}

[[nodiscard]] const char* toString(NoiseReductionMode v) noexcept {
    switch (v) {
        case NoiseReductionMode::Off: return "off";
        case NoiseReductionMode::Spectral: return "spectral";
        case NoiseReductionMode::AiOnnx: return "ai_onnx";
    }
    return "off";
}

[[nodiscard]] Result<NoiseReductionMode> parseNoiseReductionMode(std::string_view s) {
    if (s == "off") return NoiseReductionMode::Off;
    if (s == "spectral") return NoiseReductionMode::Spectral;
    if (s == "ai_onnx" || s == "ai_rnnoise") return NoiseReductionMode::AiOnnx;
    return Err(ErrorCode::ParseError, "Unknown NoiseReductionMode: " + std::string(s));
}

[[nodiscard]] const char* toString(TrackType v) noexcept {
    switch (v) {
        case TrackType::Video: return "video";
        case TrackType::Caption: return "caption";
        case TrackType::Audio: return "audio";
    }
    return "video";
}

[[nodiscard]] Result<TrackType> parseTrackType(std::string_view s) {
    if (s == "video") return TrackType::Video;
    if (s == "caption") return TrackType::Caption;
    if (s == "audio") return TrackType::Audio;
    return Err(ErrorCode::ParseError, "Unknown TrackType: " + std::string(s));
}

[[nodiscard]] const char* toString(TextAlignment v) noexcept {
    switch (v) {
        case TextAlignment::Left: return "left";
        case TextAlignment::Center: return "center";
        case TextAlignment::Right: return "right";
    }
    return "center";
}

[[nodiscard]] Result<TextAlignment> parseTextAlignment(std::string_view s) {
    if (s == "left") return TextAlignment::Left;
    if (s == "center") return TextAlignment::Center;
    if (s == "right") return TextAlignment::Right;
    return Err(ErrorCode::ParseError, "Unknown TextAlignment: " + std::string(s));
}

[[nodiscard]] const char* toString(TextInOutAnimationType v) noexcept {
    switch (v) {
        case TextInOutAnimationType::None: return "none";
        case TextInOutAnimationType::Fade: return "fade";
        case TextInOutAnimationType::SlideLeft: return "slide_left";
        case TextInOutAnimationType::SlideRight: return "slide_right";
        case TextInOutAnimationType::SlideUp: return "slide_up";
        case TextInOutAnimationType::SlideDown: return "slide_down";
        case TextInOutAnimationType::PopZoom: return "pop_zoom";
        case TextInOutAnimationType::Typewriter: return "typewriter";
    }
    return "none";
}

[[nodiscard]] Result<TextInOutAnimationType> parseTextInOutAnimationType(std::string_view s) {
    if (s == "none") return TextInOutAnimationType::None;
    if (s == "fade") return TextInOutAnimationType::Fade;
    if (s == "slide_left") return TextInOutAnimationType::SlideLeft;
    if (s == "slide_right") return TextInOutAnimationType::SlideRight;
    if (s == "slide_up") return TextInOutAnimationType::SlideUp;
    if (s == "slide_down") return TextInOutAnimationType::SlideDown;
    if (s == "pop_zoom") return TextInOutAnimationType::PopZoom;
    if (s == "typewriter") return TextInOutAnimationType::Typewriter;
    return Err(ErrorCode::ParseError, "Unknown TextInOutAnimationType: " + std::string(s));
}

[[nodiscard]] const char* toString(TextLoopAnimationType v) noexcept {
    switch (v) {
        case TextLoopAnimationType::None: return "none";
        case TextLoopAnimationType::Pulse: return "pulse";
        case TextLoopAnimationType::Float: return "float";
        case TextLoopAnimationType::GentleShake: return "gentle_shake";
    }
    return "none";
}

[[nodiscard]] Result<TextLoopAnimationType> parseTextLoopAnimationType(std::string_view s) {
    if (s == "none") return TextLoopAnimationType::None;
    if (s == "pulse") return TextLoopAnimationType::Pulse;
    if (s == "float") return TextLoopAnimationType::Float;
    if (s == "gentle_shake") return TextLoopAnimationType::GentleShake;
    return Err(ErrorCode::ParseError, "Unknown TextLoopAnimationType: " + std::string(s));
}

// ---- Field lookup helpers ----

[[nodiscard]] Result<const Json*> requireField(const Json& obj,
                                               const char* key,
                                               std::string_view context) {
    if (!obj.is_object()) {
        return Err(ErrorCode::ParseError, std::string(context) + " must be a JSON object");
    }
    const auto it = obj.find(key);
    if (it == obj.end()) {
        return Err(ErrorCode::SchemaMissingField,
                   "Missing required field '" + std::string(key) + "' in " + std::string(context));
    }
    return &(*it);
}

[[nodiscard]] Result<std::string> requireString(const Json& obj,
                                                const char* key,
                                                std::string_view context) {
    const auto field = requireField(obj, key, context);
    if (!field) {
        return Err(field.error().code, field.error().message);
    }
    if (!(*field)->is_string()) {
        return Err(ErrorCode::ParseError,
                   "Field '" + std::string(key) + "' in " + std::string(context) +
                       " must be a string");
    }
    return (*field)->get<std::string>();
}

[[nodiscard]] Result<std::int64_t> requireInt64(const Json& obj,
                                                const char* key,
                                                std::string_view context) {
    const auto field = requireField(obj, key, context);
    if (!field) {
        return Err(field.error().code, field.error().message);
    }
    if (!(*field)->is_number_integer()) {
        return Err(ErrorCode::ParseError,
                   "Field '" + std::string(key) + "' in " + std::string(context) +
                       " must be an integer");
    }
    return (*field)->get<std::int64_t>();
}

[[nodiscard]] Result<bool> requireBool(const Json& obj,
                                       const char* key,
                                       std::string_view context) {
    const auto field = requireField(obj, key, context);
    if (!field) {
        return Err(field.error().code, field.error().message);
    }
    if (!(*field)->is_boolean()) {
        return Err(ErrorCode::ParseError,
                   "Field '" + std::string(key) + "' in " + std::string(context) +
                       " must be a boolean");
    }
    return (*field)->get<bool>();
}

[[nodiscard]] Result<double> requireNumber(const Json& obj,
                                           const char* key,
                                           std::string_view context) {
    const auto field = requireField(obj, key, context);
    if (!field) {
        return Err(field.error().code, field.error().message);
    }
    if (!(*field)->is_number()) {
        return Err(ErrorCode::ParseError,
                   "Field '" + std::string(key) + "' in " + std::string(context) +
                       " must be a number");
    }
    return (*field)->get<double>();
}

// ---- Primitive value serializers/deserializers ----

[[nodiscard]] Json toJson(const Rational& r) {
    return Json{{"num", r.num}, {"den", r.den}};
}

[[nodiscard]] Result<Rational> rationalFromJson(const Json& j) {
    const auto num = requireInt64(j, "num", "Rational");
    if (!num) return Err(num.error().code, num.error().message);
    const auto den = requireInt64(j, "den", "Rational");
    if (!den) return Err(den.error().code, den.error().message);
    return Rational::make(num.value(), den.value());
}

[[nodiscard]] Json toJson(const RationalTime& rt) {
    return Json{{"value", rt.value()}, {"rate", toJson(rt.rate())}};
}

[[nodiscard]] Result<RationalTime> rationalTimeFromJson(const Json& j) {
    const auto val = requireInt64(j, "value", "RationalTime");
    if (!val) return Err(val.error().code, val.error().message);
    const auto rateField = requireField(j, "rate", "RationalTime");
    if (!rateField) return Err(rateField.error().code, rateField.error().message);
    const auto rate = rationalFromJson(**rateField);
    if (!rate) return Err(rate.error().code, rate.error().message);
    return RationalTime::make(val.value(), rate.value());
}

[[nodiscard]] Json toJson(const Vec2& v) { return Json{{"x", v.x}, {"y", v.y}}; }
[[nodiscard]] Json toJson(const Vec4& v) {
    return Json{{"x", v.x}, {"y", v.y}, {"z", v.z}, {"w", v.w}};
}
[[nodiscard]] Json toJson(const ColorRGBA& c) {
    return Json{{"r", c.r}, {"g", c.g}, {"b", c.b}, {"a", c.a}};
}
[[nodiscard]] Json toJson(const RectF& r) {
    return Json{{"x", r.x}, {"y", r.y}, {"width", r.width}, {"height", r.height}};
}

[[nodiscard]] Result<Vec2> vec2FromJson(const Json& j) {
    const auto x = requireNumber(j, "x", "Vec2");
    if (!x) return Err(x.error().code, x.error().message);
    const auto y = requireNumber(j, "y", "Vec2");
    if (!y) return Err(y.error().code, y.error().message);
    return Vec2{static_cast<float>(x.value()), static_cast<float>(y.value())};
}

[[nodiscard]] Result<Vec4> vec4FromJson(const Json& j) {
    const auto x = requireNumber(j, "x", "Vec4");
    if (!x) return Err(x.error().code, x.error().message);
    const auto y = requireNumber(j, "y", "Vec4");
    if (!y) return Err(y.error().code, y.error().message);
    const auto z = requireNumber(j, "z", "Vec4");
    if (!z) return Err(z.error().code, z.error().message);
    const auto w = requireNumber(j, "w", "Vec4");
    if (!w) return Err(w.error().code, w.error().message);
    return Vec4{
        static_cast<float>(x.value()),
        static_cast<float>(y.value()),
        static_cast<float>(z.value()),
        static_cast<float>(w.value()),
    };
}

[[nodiscard]] Result<ColorRGBA> colorFromJson(const Json& j) {
    const auto r = requireNumber(j, "r", "ColorRGBA");
    if (!r) return Err(r.error().code, r.error().message);
    const auto g = requireNumber(j, "g", "ColorRGBA");
    if (!g) return Err(g.error().code, g.error().message);
    const auto b = requireNumber(j, "b", "ColorRGBA");
    if (!b) return Err(b.error().code, b.error().message);
    const auto a = requireNumber(j, "a", "ColorRGBA");
    if (!a) return Err(a.error().code, a.error().message);
    return ColorRGBA{
        static_cast<float>(r.value()),
        static_cast<float>(g.value()),
        static_cast<float>(b.value()),
        static_cast<float>(a.value()),
    };
}

[[nodiscard]] Result<RectF> rectFromJson(const Json& j) {
    const auto x = requireNumber(j, "x", "RectF");
    if (!x) return Err(x.error().code, x.error().message);
    const auto y = requireNumber(j, "y", "RectF");
    if (!y) return Err(y.error().code, y.error().message);
    const auto w = requireNumber(j, "width", "RectF");
    if (!w) return Err(w.error().code, w.error().message);
    const auto h = requireNumber(j, "height", "RectF");
    if (!h) return Err(h.error().code, h.error().message);
    return RectF{
        static_cast<float>(x.value()),
        static_cast<float>(y.value()),
        static_cast<float>(w.value()),
        static_cast<float>(h.value()),
    };
}

[[nodiscard]] Json toJson(const BezierPath& path) {
    Json verts = Json::array();
    for (const BezierVertex& v : path.vertices) {
        verts.push_back(Json{
            {"position", toJson(v.position)},
            {"inTangent", toJson(v.inTangent)},
            {"outTangent", toJson(v.outTangent)},
        });
    }
    return Json{{"closed", path.closed}, {"vertices", std::move(verts)}};
}

[[nodiscard]] Result<BezierPath> bezierPathFromJson(const Json& j) {
    const auto closed = requireBool(j, "closed", "BezierPath");
    if (!closed) return Err(closed.error().code, closed.error().message);
    const auto vertsField = requireField(j, "vertices", "BezierPath");
    if (!vertsField) return Err(vertsField.error().code, vertsField.error().message);
    if (!(*vertsField)->is_array()) {
        return Err(ErrorCode::ParseError, "BezierPath.vertices must be an array");
    }

    BezierPath out;
    out.closed = closed.value();
    out.vertices.reserve((*vertsField)->size());
    for (const Json& vj : **vertsField) {
        const auto posF = requireField(vj, "position", "BezierVertex");
        if (!posF) return Err(posF.error().code, posF.error().message);
        const auto inF = requireField(vj, "inTangent", "BezierVertex");
        if (!inF) return Err(inF.error().code, inF.error().message);
        const auto outF = requireField(vj, "outTangent", "BezierVertex");
        if (!outF) return Err(outF.error().code, outF.error().message);

        const auto pos = vec2FromJson(**posF);
        if (!pos) return Err(pos.error().code, pos.error().message);
        const auto inT = vec2FromJson(**inF);
        if (!inT) return Err(inT.error().code, inT.error().message);
        const auto outT = vec2FromJson(**outF);
        if (!outT) return Err(outT.error().code, outT.error().message);

        out.vertices.push_back(BezierVertex{pos.value(), inT.value(), outT.value()});
    }
    return out;
}

[[nodiscard]] Json valueToJson(float v) { return Json(v); }
[[nodiscard]] Json valueToJson(double v) { return Json(v); }
[[nodiscard]] Json valueToJson(const Vec2& v) { return toJson(v); }
[[nodiscard]] Json valueToJson(const ColorRGBA& v) { return toJson(v); }
[[nodiscard]] Json valueToJson(const RectF& v) { return toJson(v); }
[[nodiscard]] Json valueToJson(const BezierPath& v) { return toJson(v); }

template <typename T>
[[nodiscard]] Result<T> valueFromJson(const Json& j);

template <>
Result<float> valueFromJson<float>(const Json& j) {
    if (!j.is_number()) return Err(ErrorCode::ParseError, "Expected float number");
    return j.get<float>();
}

template <>
Result<double> valueFromJson<double>(const Json& j) {
    if (!j.is_number()) return Err(ErrorCode::ParseError, "Expected double number");
    return j.get<double>();
}

template <>
Result<Vec2> valueFromJson<Vec2>(const Json& j) {
    return vec2FromJson(j);
}

template <>
Result<ColorRGBA> valueFromJson<ColorRGBA>(const Json& j) {
    return colorFromJson(j);
}

template <>
Result<RectF> valueFromJson<RectF>(const Json& j) {
    return rectFromJson(j);
}

template <>
Result<BezierPath> valueFromJson<BezierPath>(const Json& j) {
    return bezierPathFromJson(j);
}

template <typename T>
[[nodiscard]] Json animatableToJson(const AnimatableProperty<T>& prop) {
    Json kfs = Json::array();
    for (const Keyframe<T>& kf : prop.keyframes()) {
        kfs.push_back(Json{
            {"time", toJson(kf.time)},
            {"value", valueToJson(kf.value)},
            {"interpolation", toString(kf.interpolation)},
            {"tangentMode", toString(kf.tangentMode)},
            {"inTangent", toJson(kf.inTangent)},
            {"outTangent", toJson(kf.outTangent)},
        });
    }
    return Json{
        {"staticValue", valueToJson(prop.staticValue())},
        {"keyframes", std::move(kfs)},
    };
}

template <typename T>
[[nodiscard]] Result<AnimatableProperty<T>> animatableFromJson(const Json& j) {
    const auto svField = requireField(j, "staticValue", "AnimatableProperty");
    if (!svField) return Err(svField.error().code, svField.error().message);
    const auto sv = valueFromJson<T>(**svField);
    if (!sv) return Err(sv.error().code, sv.error().message);

    AnimatableProperty<T> prop(sv.value());
    const auto kfField = requireField(j, "keyframes", "AnimatableProperty");
    if (!kfField) return Err(kfField.error().code, kfField.error().message);
    if (!(*kfField)->is_array()) {
        return Err(ErrorCode::ParseError, "AnimatableProperty.keyframes must be an array");
    }

    std::vector<Keyframe<T>> frames;
    frames.reserve((*kfField)->size());
    for (const Json& kj : **kfField) {
        const auto timeF = requireField(kj, "time", "Keyframe");
        if (!timeF) return Err(timeF.error().code, timeF.error().message);
        const auto valF = requireField(kj, "value", "Keyframe");
        if (!valF) return Err(valF.error().code, valF.error().message);
        const auto interpStr = requireString(kj, "interpolation", "Keyframe");
        if (!interpStr) return Err(interpStr.error().code, interpStr.error().message);
        const auto tanModeStr = requireString(kj, "tangentMode", "Keyframe");
        if (!tanModeStr) return Err(tanModeStr.error().code, tanModeStr.error().message);
        const auto inTanF = requireField(kj, "inTangent", "Keyframe");
        if (!inTanF) return Err(inTanF.error().code, inTanF.error().message);
        const auto outTanF = requireField(kj, "outTangent", "Keyframe");
        if (!outTanF) return Err(outTanF.error().code, outTanF.error().message);

        const auto tm = rationalTimeFromJson(**timeF);
        if (!tm) return Err(tm.error().code, tm.error().message);
        const auto val = valueFromJson<T>(**valF);
        if (!val) return Err(val.error().code, val.error().message);
        const auto interp = parseInterpolation(interpStr.value());
        if (!interp) return Err(interp.error().code, interp.error().message);
        const auto tanMode = parseTangentMode(tanModeStr.value());
        if (!tanMode) return Err(tanMode.error().code, tanMode.error().message);
        const auto inTan = vec2FromJson(**inTanF);
        if (!inTan) return Err(inTan.error().code, inTan.error().message);
        const auto outTan = vec2FromJson(**outTanF);
        if (!outTan) return Err(outTan.error().code, outTan.error().message);

        frames.push_back(Keyframe<T>{
            tm.value(),
            val.value(),
            interp.value(),
            tanMode.value(),
            inTan.value(),
            outTan.value(),
        });
    }
    prop.setKeyframes(std::move(frames));
    return prop;
}

// ---- ColorSpace & Spline ----

[[nodiscard]] Json toJson(const ColorSpace& cs) {
    return Json{
        {"primaries", toString(cs.primaries)},
        {"transfer", toString(cs.transfer)},
        {"matrix", toString(cs.matrix)},
        {"range", toString(cs.range)},
    };
}

[[nodiscard]] Result<ColorSpace> colorSpaceFromJson(const Json& j) {
    const auto pStr = requireString(j, "primaries", "ColorSpace");
    if (!pStr) return Err(pStr.error().code, pStr.error().message);
    const auto tStr = requireString(j, "transfer", "ColorSpace");
    if (!tStr) return Err(tStr.error().code, tStr.error().message);
    const auto mStr = requireString(j, "matrix", "ColorSpace");
    if (!mStr) return Err(mStr.error().code, mStr.error().message);
    const auto rStr = requireString(j, "range", "ColorSpace");
    if (!rStr) return Err(rStr.error().code, rStr.error().message);

    const auto p = parseColorPrimaries(pStr.value());
    if (!p) return Err(p.error().code, p.error().message);
    const auto t = parseTransfer(tStr.value());
    if (!t) return Err(t.error().code, t.error().message);
    const auto m = parseMatrix(mStr.value());
    if (!m) return Err(m.error().code, m.error().message);
    const auto r = parseColorRange(rStr.value());
    if (!r) return Err(r.error().code, r.error().message);

    return ColorSpace{p.value(), t.value(), m.value(), r.value()};
}

[[nodiscard]] Json toJson(const CurveSpline& spline) {
    Json arr = Json::array();
    for (const Vec2& pt : spline.points()) {
        arr.push_back(toJson(pt));
    }
    return arr;
}

[[nodiscard]] Result<CurveSpline> splineFromJson(const Json& j) {
    if (!j.is_array()) {
        return Err(ErrorCode::ParseError, "CurveSpline must be an array of Vec2 points");
    }
    std::vector<Vec2> pts;
    pts.reserve(j.size());
    for (const Json& pj : j) {
        const auto pt = vec2FromJson(pj);
        if (!pt) return Err(pt.error().code, pt.error().message);
        pts.push_back(pt.value());
    }
    return CurveSpline(std::move(pts));
}

// ---- Transform2D, Mask, ColorGrade, Effects, Audio, Captions, Templates ----

[[nodiscard]] Json toJson(const Transform2D& tr) {
    Json out{
        {"position", animatableToJson(tr.position)},
        {"scale", animatableToJson(tr.scale)},
        {"rotationDegrees", animatableToJson(tr.rotationDegrees)},
        {"anchor", animatableToJson(tr.anchor)},
        {"flipHorizontal", tr.flipHorizontal},
        {"flipVertical", tr.flipVertical},
        {"crop",
         Json{
             {"left", animatableToJson(tr.crop.left)},
             {"top", animatableToJson(tr.crop.top)},
             {"right", animatableToJson(tr.crop.right)},
             {"bottom", animatableToJson(tr.crop.bottom)},
         }},
    };
    const AnimatableProperty<float> defaultZero{0.0f};
    const AnimatableProperty<float> defaultOne{1.0f};
    if (tr.positionX != defaultZero) {
        out["positionX"] = animatableToJson(tr.positionX);
    }
    if (tr.positionY != defaultZero) {
        out["positionY"] = animatableToJson(tr.positionY);
    }
    if (tr.scaleX != defaultOne) {
        out["scaleX"] = animatableToJson(tr.scaleX);
    }
    if (tr.scaleY != defaultOne) {
        out["scaleY"] = animatableToJson(tr.scaleY);
    }
    if (tr.rotateXDegrees != defaultZero) {
        out["rotateXDegrees"] = animatableToJson(tr.rotateXDegrees);
    }
    if (tr.rotateYDegrees != defaultZero) {
        out["rotateYDegrees"] = animatableToJson(tr.rotateYDegrees);
    }
    if (std::abs(tr.perspectiveStrength - 1.0f) > 1e-6f) {
        out["perspectiveStrength"] = tr.perspectiveStrength;
    }
    if (tr.zDepthOffset != defaultZero) {
        out["zDepthOffset"] = animatableToJson(tr.zDepthOffset);
    }
    return out;
}

[[nodiscard]] Result<Transform2D> transformFromJson(const Json& j) {
    Transform2D tr;
    const auto posF = requireField(j, "position", "Transform2D");
    if (!posF) return Err(posF.error().code, posF.error().message);
    const auto scaleF = requireField(j, "scale", "Transform2D");
    if (!scaleF) return Err(scaleF.error().code, scaleF.error().message);
    const auto rotF = requireField(j, "rotationDegrees", "Transform2D");
    if (!rotF) return Err(rotF.error().code, rotF.error().message);
    const auto anchorF = requireField(j, "anchor", "Transform2D");
    if (!anchorF) return Err(anchorF.error().code, anchorF.error().message);
    const auto flipH = requireBool(j, "flipHorizontal", "Transform2D");
    if (!flipH) return Err(flipH.error().code, flipH.error().message);
    const auto flipV = requireBool(j, "flipVertical", "Transform2D");
    if (!flipV) return Err(flipV.error().code, flipV.error().message);
    const auto cropF = requireField(j, "crop", "Transform2D");
    if (!cropF) return Err(cropF.error().code, cropF.error().message);

    const auto pos = animatableFromJson<Vec2>(**posF);
    if (!pos) return Err(pos.error().code, pos.error().message);
    const auto sc = animatableFromJson<Vec2>(**scaleF);
    if (!sc) return Err(sc.error().code, sc.error().message);
    const auto rot = animatableFromJson<float>(**rotF);
    if (!rot) return Err(rot.error().code, rot.error().message);
    const auto anc = animatableFromJson<Vec2>(**anchorF);
    if (!anc) return Err(anc.error().code, anc.error().message);

    const auto cLeftF = requireField(**cropF, "left", "CropSettings");
    if (!cLeftF) return Err(cLeftF.error().code, cLeftF.error().message);
    const auto cTopF = requireField(**cropF, "top", "CropSettings");
    if (!cTopF) return Err(cTopF.error().code, cTopF.error().message);
    const auto cRightF = requireField(**cropF, "right", "CropSettings");
    if (!cRightF) return Err(cRightF.error().code, cRightF.error().message);
    const auto cBottomF = requireField(**cropF, "bottom", "CropSettings");
    if (!cBottomF) return Err(cBottomF.error().code, cBottomF.error().message);

    const auto cLeft = animatableFromJson<float>(**cLeftF);
    if (!cLeft) return Err(cLeft.error().code, cLeft.error().message);
    const auto cTop = animatableFromJson<float>(**cTopF);
    if (!cTop) return Err(cTop.error().code, cTop.error().message);
    const auto cRight = animatableFromJson<float>(**cRightF);
    if (!cRight) return Err(cRight.error().code, cRight.error().message);
    const auto cBottom = animatableFromJson<float>(**cBottomF);
    if (!cBottom) return Err(cBottom.error().code, cBottom.error().message);

    if (const auto pxIt = j.find("positionX"); pxIt != j.end() && !pxIt->is_null()) {
        const auto px = animatableFromJson<float>(*pxIt);
        if (!px) return Err(px.error().code, px.error().message);
        tr.positionX = px.value();
    }
    if (const auto pyIt = j.find("positionY"); pyIt != j.end() && !pyIt->is_null()) {
        const auto py = animatableFromJson<float>(*pyIt);
        if (!py) return Err(py.error().code, py.error().message);
        tr.positionY = py.value();
    }
    if (const auto sxIt = j.find("scaleX"); sxIt != j.end() && !sxIt->is_null()) {
        const auto sx = animatableFromJson<float>(*sxIt);
        if (!sx) return Err(sx.error().code, sx.error().message);
        tr.scaleX = sx.value();
    }
    if (const auto syIt = j.find("scaleY"); syIt != j.end() && !syIt->is_null()) {
        const auto sy = animatableFromJson<float>(*syIt);
        if (!sy) return Err(sy.error().code, sy.error().message);
        tr.scaleY = sy.value();
    }
    if (const auto rxIt = j.find("rotateXDegrees"); rxIt != j.end() && !rxIt->is_null()) {
        const auto rx = animatableFromJson<float>(*rxIt);
        if (!rx) return Err(rx.error().code, rx.error().message);
        tr.rotateXDegrees = rx.value();
    }
    if (const auto ryIt = j.find("rotateYDegrees"); ryIt != j.end() && !ryIt->is_null()) {
        const auto ry = animatableFromJson<float>(*ryIt);
        if (!ry) return Err(ry.error().code, ry.error().message);
        tr.rotateYDegrees = ry.value();
    }
    if (const auto psIt = j.find("perspectiveStrength"); psIt != j.end() && !psIt->is_null()) {
        if (!psIt->is_number()) {
            return Err(ErrorCode::ParseError, "Transform2D.perspectiveStrength must be number");
        }
        tr.perspectiveStrength = std::clamp(psIt->get<float>(), 0.1f, 2.5f);
    }
    if (const auto zdIt = j.find("zDepthOffset"); zdIt != j.end() && !zdIt->is_null()) {
        const auto zd = animatableFromJson<float>(*zdIt);
        if (!zd) return Err(zd.error().code, zd.error().message);
        tr.zDepthOffset = zd.value();
    }

    tr.position = pos.value();
    tr.scale = sc.value();
    tr.rotationDegrees = rot.value();
    tr.anchor = anc.value();
    tr.flipHorizontal = flipH.value();
    tr.flipVertical = flipV.value();
    tr.crop = CropSettings{cLeft.value(), cTop.value(), cRight.value(), cBottom.value()};
    return tr;
}

[[nodiscard]] Json toJson(const Mask& m) {
    Json out{
        {"id", m.id.value()},
        {"name", m.name},
        {"enabled", m.enabled},
        {"shapeType", toString(m.shapeType)},
        {"combineMode", toString(m.combineMode)},
        {"inverted", m.inverted},
        {"rect", animatableToJson(m.rect)},
        {"path", animatableToJson(m.path)},
        {"feather", animatableToJson(m.feather)},
        {"opacity", animatableToJson(m.opacity)},
        {"expansion", animatableToJson(m.expansion)},
        {"trackerBinding", nullptr},
    };
    if (m.trackerBinding.has_value()) {
        Json tbJson{
            {"trackerId", m.trackerBinding->trackerId},
            {"mode", toString(m.trackerBinding->mode)},
            {"trackPosition", m.trackerBinding->trackPosition},
            {"trackScale", m.trackerBinding->trackScale},
            {"trackRotation", m.trackerBinding->trackRotation},
            {"referenceOffset", toJson(m.trackerBinding->referenceOffset)},
            {"roiRect", toJson(m.trackerBinding->roiRect)},
            {"trackedTransform", toJson(m.trackerBinding->trackedTransform)},
            {"keyframeRange", nullptr},
        };
        if (m.trackerBinding->keyframeRange.has_value()) {
            tbJson["keyframeRange"] = Json{
                {"start", toJson(m.trackerBinding->keyframeRange->start())},
                {"duration", toJson(m.trackerBinding->keyframeRange->duration())},
            };
        }
        out["trackerBinding"] = std::move(tbJson);
    }
    return out;
}

[[nodiscard]] Result<Mask> maskFromJson(const Json& j) {
    Mask m;
    const auto id = requireString(j, "id", "Mask");
    if (!id) return Err(id.error().code, id.error().message);
    const auto name = requireString(j, "name", "Mask");
    if (!name) return Err(name.error().code, name.error().message);
    const auto enabled = requireBool(j, "enabled", "Mask");
    if (!enabled) return Err(enabled.error().code, enabled.error().message);
    const auto shapeStr = requireString(j, "shapeType", "Mask");
    if (!shapeStr) return Err(shapeStr.error().code, shapeStr.error().message);
    const auto combStr = requireString(j, "combineMode", "Mask");
    if (!combStr) return Err(combStr.error().code, combStr.error().message);
    const auto inv = requireBool(j, "inverted", "Mask");
    if (!inv) return Err(inv.error().code, inv.error().message);

    const auto shape = parseMaskShapeType(shapeStr.value());
    if (!shape) return Err(shape.error().code, shape.error().message);
    const auto comb = parseMaskCombineMode(combStr.value());
    if (!comb) return Err(comb.error().code, comb.error().message);

    const auto rectF = requireField(j, "rect", "Mask");
    if (!rectF) return Err(rectF.error().code, rectF.error().message);
    const auto pathF = requireField(j, "path", "Mask");
    if (!pathF) return Err(pathF.error().code, pathF.error().message);
    const auto feathF = requireField(j, "feather", "Mask");
    if (!feathF) return Err(feathF.error().code, feathF.error().message);
    const auto opacF = requireField(j, "opacity", "Mask");
    if (!opacF) return Err(opacF.error().code, opacF.error().message);
    const auto expF = requireField(j, "expansion", "Mask");
    if (!expF) return Err(expF.error().code, expF.error().message);

    const auto rect = animatableFromJson<RectF>(**rectF);
    if (!rect) return Err(rect.error().code, rect.error().message);
    const auto path = animatableFromJson<BezierPath>(**pathF);
    if (!path) return Err(path.error().code, path.error().message);
    const auto feath = animatableFromJson<float>(**feathF);
    if (!feath) return Err(feath.error().code, feath.error().message);
    const auto opac = animatableFromJson<float>(**opacF);
    if (!opac) return Err(opac.error().code, opac.error().message);
    const auto exp = animatableFromJson<float>(**expF);
    if (!exp) return Err(exp.error().code, exp.error().message);

    m.id = MaskId(id.value());
    m.name = name.value();
    m.enabled = enabled.value();
    m.shapeType = shape.value();
    m.combineMode = comb.value();
    m.inverted = inv.value();
    m.rect = rect.value();
    m.path = path.value();
    m.feather = feath.value();
    m.opacity = opac.value();
    m.expansion = exp.value();

    if (const auto tbIt = j.find("trackerBinding"); tbIt != j.end() && !tbIt->is_null()) {
        const auto tid = requireString(*tbIt, "trackerId", "TrackerBinding");
        if (!tid) return Err(tid.error().code, tid.error().message);
        const auto tp = requireBool(*tbIt, "trackPosition", "TrackerBinding");
        if (!tp) return Err(tp.error().code, tp.error().message);
        const auto ts = requireBool(*tbIt, "trackScale", "TrackerBinding");
        if (!ts) return Err(ts.error().code, ts.error().message);
        const auto tr = requireBool(*tbIt, "trackRotation", "TrackerBinding");
        if (!tr) return Err(tr.error().code, tr.error().message);
        const auto ttF = requireField(*tbIt, "trackedTransform", "TrackerBinding");
        if (!ttF) return Err(ttF.error().code, ttF.error().message);
        const auto tt = transformFromJson(**ttF);
        if (!tt) return Err(tt.error().code, tt.error().message);

        TrackerBinding tb;
        tb.trackerId = tid.value();
        tb.trackPosition = tp.value();
        tb.trackScale = ts.value();
        tb.trackRotation = tr.value();
        tb.mode = TrackerBinding::modeFromFlags(tb.trackScale, tb.trackRotation);
        tb.trackedTransform = tt.value();

        if (const auto mIt = tbIt->find("mode"); mIt != tbIt->end() && !mIt->is_null()) {
            if (!mIt->is_string()) {
                return Err(ErrorCode::ParseError, "TrackerBinding.mode must be string");
            }
            const auto pm = parseTrackerBindingMode(mIt->get<std::string>());
            if (!pm) return Err(pm.error().code, pm.error().message);
            tb.mode = pm.value();
        }
        if (const auto roIt = tbIt->find("referenceOffset");
            roIt != tbIt->end() && !roIt->is_null()) {
            const auto ro = vec2FromJson(*roIt);
            if (!ro) return Err(ro.error().code, ro.error().message);
            tb.referenceOffset = ro.value();
        }
        if (const auto roiIt = tbIt->find("roiRect");
            roiIt != tbIt->end() && !roiIt->is_null()) {
            const auto rr = rectFromJson(*roiIt);
            if (!rr) return Err(rr.error().code, rr.error().message);
            tb.roiRect = rr.value();
        }
        if (const auto krIt = tbIt->find("keyframeRange");
            krIt != tbIt->end() && !krIt->is_null()) {
            if (!krIt->is_object()) {
                return Err(ErrorCode::ParseError, "TrackerBinding.keyframeRange must be object");
            }
            const auto stF = requireField(*krIt, "start", "TrackerBinding.keyframeRange");
            if (!stF) return Err(stF.error().code, stF.error().message);
            const auto duF = requireField(*krIt, "duration", "TrackerBinding.keyframeRange");
            if (!duF) return Err(duF.error().code, duF.error().message);
            const auto st = rationalTimeFromJson(**stF);
            if (!st) return Err(st.error().code, st.error().message);
            const auto du = rationalTimeFromJson(**duF);
            if (!du) return Err(du.error().code, du.error().message);
            tb.keyframeRange = TimeRange{st.value(), du.value()};
        }
        m.trackerBinding = std::move(tb);
    }

    return m;
}

[[nodiscard]] Json paramMapToJson(const ParameterMap& params) {
    Json obj = Json::object();
    for (const auto& [name, val] : params) {
        std::visit(
            [&](const auto& typedVal) {
                using V = std::decay_t<decltype(typedVal)>;
                if constexpr (std::is_same_v<V, bool>) {
                    obj[name] = Json{{"type", "bool"}, {"value", typedVal}};
                } else if constexpr (std::is_same_v<V, std::int64_t>) {
                    obj[name] = Json{{"type", "int"}, {"value", typedVal}};
                } else if constexpr (std::is_same_v<V, std::string>) {
                    obj[name] = Json{{"type", "string"}, {"value", typedVal}};
                } else if constexpr (std::is_same_v<V, AnimatableProperty<float>>) {
                    obj[name] = Json{{"type", "anim_float"}, {"value", animatableToJson(typedVal)}};
                } else if constexpr (std::is_same_v<V, AnimatableProperty<Vec2>>) {
                    obj[name] = Json{{"type", "anim_vec2"}, {"value", animatableToJson(typedVal)}};
                } else if constexpr (std::is_same_v<V, AnimatableProperty<ColorRGBA>>) {
                    obj[name] = Json{{"type", "anim_color"}, {"value", animatableToJson(typedVal)}};
                }
            },
            val);
    }
    return obj;
}

[[nodiscard]] Result<ParameterMap> paramMapFromJson(const Json& j) {
    if (!j.is_object()) {
        return Err(ErrorCode::ParseError, "ParameterMap must be a JSON object");
    }
    ParameterMap out;
    for (auto it = j.begin(); it != j.end(); ++it) {
        const auto typeStr = requireString(it.value(), "type", "EffectParamValue");
        if (!typeStr) return Err(typeStr.error().code, typeStr.error().message);
        const auto valF = requireField(it.value(), "value", "EffectParamValue");
        if (!valF) return Err(valF.error().code, valF.error().message);

        const std::string& t = typeStr.value();
        if (t == "bool") {
            if (!(*valF)->is_boolean()) return Err(ErrorCode::ParseError, "Expected bool param");
            out.emplace(it.key(), (*valF)->get<bool>());
        } else if (t == "int") {
            if (!(*valF)->is_number_integer()) return Err(ErrorCode::ParseError, "Expected int param");
            out.emplace(it.key(), (*valF)->get<std::int64_t>());
        } else if (t == "string") {
            if (!(*valF)->is_string()) return Err(ErrorCode::ParseError, "Expected string param");
            out.emplace(it.key(), (*valF)->get<std::string>());
        } else if (t == "anim_float") {
            const auto v = animatableFromJson<float>(**valF);
            if (!v) return Err(v.error().code, v.error().message);
            out.emplace(it.key(), v.value());
        } else if (t == "anim_vec2") {
            const auto v = animatableFromJson<Vec2>(**valF);
            if (!v) return Err(v.error().code, v.error().message);
            out.emplace(it.key(), v.value());
        } else if (t == "anim_color") {
            const auto v = animatableFromJson<ColorRGBA>(**valF);
            if (!v) return Err(v.error().code, v.error().message);
            out.emplace(it.key(), v.value());
        } else {
            return Err(ErrorCode::ParseError, "Unknown EffectParamValue type: " + t);
        }
    }
    return out;
}

[[nodiscard]] Json toJson(const ColorGrade& cg) {
    Json obj{
        {"enabled", cg.enabled},
        {"basic",
         Json{
             {"exposure", cg.basic.exposure},
             {"contrast", cg.basic.contrast},
             {"highlights", cg.basic.highlights},
             {"shadows", cg.basic.shadows},
             {"whites", cg.basic.whites},
             {"blacks", cg.basic.blacks},
             {"temperature", cg.basic.temperature},
             {"tint", cg.basic.tint},
             {"vibrance", cg.basic.vibrance},
             {"saturation", cg.basic.saturation},
         }},
        {"wheels",
         Json{
             {"lift", toJson(cg.wheels.lift)},
             {"gamma", toJson(cg.wheels.gamma)},
             {"gain", toJson(cg.wheels.gain)},
             {"offset", toJson(cg.wheels.offset)},
             {"lumaMix", cg.wheels.lumaMix},
         }},
        {"curves",
         Json{
             {"masterRgb", toJson(cg.curves.masterRgb)},
             {"red", toJson(cg.curves.red)},
             {"green", toJson(cg.curves.green)},
             {"blue", toJson(cg.curves.blue)},
             {"hueVsSat", toJson(cg.curves.hueVsSat)},
             {"hueVsHue", toJson(cg.curves.hueVsHue)},
             {"hueVsLuma", toJson(cg.curves.hueVsLuma)},
             {"lumaVsSat", toJson(cg.curves.lumaVsSat)},
         }},
        {"lut",
         Json{
             {"enabled", cg.lut.enabled},
             {"lutPath", pathToUtf8String(cg.lut.lutPath)},
             {"intensity", animatableToJson(cg.lut.intensity)},
         }},
    };
    // Optional schema-v1 additions: written only when used, neutral when absent
    if (cg.sharpen != 0.0f) {
        obj["sharpen"] = cg.sharpen;
    }
    if (cg.hslSecondary != HslSecondary{}) {
        Json hsl = Json::object();
        for (std::size_t i = 0; i < kHslColorRangeCount; ++i) {
            const HslRangeAdjustment& a = cg.hslSecondary.ranges[i];
            if (a != HslRangeAdjustment{}) {
                hsl[std::string(hslColorRangeId(static_cast<HslColorRange>(i)))] = Json{
                    {"hueShift", a.hueShift},
                    {"saturationShift", a.saturationShift},
                    {"lightnessShift", a.lightnessShift},
                };
            }
        }
        obj["hslSecondary"] = std::move(hsl);
    }
    return obj;
}

[[nodiscard]] Result<ColorGrade> colorGradeFromJson(const Json& j) {
    ColorGrade cg;
    const auto en = requireBool(j, "enabled", "ColorGrade");
    if (!en) return Err(en.error().code, en.error().message);
    cg.enabled = en.value();

    const auto basicF = requireField(j, "basic", "ColorGrade");
    if (!basicF) return Err(basicF.error().code, basicF.error().message);
    const Json& bj = **basicF;
    auto readFloat = [&](const char* k, float& dst) -> Result<void> {
        const auto v = requireNumber(bj, k, "BasicColorControls");
        if (!v) return Err(v.error().code, v.error().message);
        dst = static_cast<float>(v.value());
        return Result<void>::ok();
    };
    if (auto r = readFloat("exposure", cg.basic.exposure); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("contrast", cg.basic.contrast); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("highlights", cg.basic.highlights); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("shadows", cg.basic.shadows); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("whites", cg.basic.whites); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("blacks", cg.basic.blacks); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("temperature", cg.basic.temperature); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("tint", cg.basic.tint); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("vibrance", cg.basic.vibrance); !r) return Err(r.error().code, r.error().message);
    if (auto r = readFloat("saturation", cg.basic.saturation); !r) return Err(r.error().code, r.error().message);

    const auto wheelsF = requireField(j, "wheels", "ColorGrade");
    if (!wheelsF) return Err(wheelsF.error().code, wheelsF.error().message);
    const Json& wj = **wheelsF;
    auto readWheel = [&](const char* k, Vec4& dst) -> Result<void> {
        const auto wf = requireField(wj, k, "ColorWheels");
        if (!wf) return Err(wf.error().code, wf.error().message);
        const auto wv = vec4FromJson(**wf);
        if (!wv) return Err(wv.error().code, wv.error().message);
        dst = wv.value();
        return Result<void>::ok();
    };
    if (auto r = readWheel("lift", cg.wheels.lift); !r) return Err(r.error().code, r.error().message);
    if (auto r = readWheel("gamma", cg.wheels.gamma); !r) return Err(r.error().code, r.error().message);
    if (auto r = readWheel("gain", cg.wheels.gain); !r) return Err(r.error().code, r.error().message);
    if (auto r = readWheel("offset", cg.wheels.offset); !r) return Err(r.error().code, r.error().message);
    const auto lumaMix = requireNumber(wj, "lumaMix", "ColorWheels");
    if (!lumaMix) return Err(lumaMix.error().code, lumaMix.error().message);
    cg.wheels.lumaMix = static_cast<float>(lumaMix.value());

    const auto curvesF = requireField(j, "curves", "ColorGrade");
    if (!curvesF) return Err(curvesF.error().code, curvesF.error().message);
    const Json& cj = **curvesF;
    auto readSpline = [&](const char* k, CurveSpline& dst) -> Result<void> {
        const auto sf = requireField(cj, k, "ColorCurves");
        if (!sf) return Err(sf.error().code, sf.error().message);
        const auto sv = splineFromJson(**sf);
        if (!sv) return Err(sv.error().code, sv.error().message);
        dst = sv.value();
        return Result<void>::ok();
    };
    if (auto r = readSpline("masterRgb", cg.curves.masterRgb); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("red", cg.curves.red); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("green", cg.curves.green); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("blue", cg.curves.blue); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("hueVsSat", cg.curves.hueVsSat); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("hueVsHue", cg.curves.hueVsHue); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("hueVsLuma", cg.curves.hueVsLuma); !r) return Err(r.error().code, r.error().message);
    if (auto r = readSpline("lumaVsSat", cg.curves.lumaVsSat); !r) return Err(r.error().code, r.error().message);

    const auto lutF = requireField(j, "lut", "ColorGrade");
    if (!lutF) return Err(lutF.error().code, lutF.error().message);
    const auto lutEn = requireBool(**lutF, "enabled", "LutReference");
    if (!lutEn) return Err(lutEn.error().code, lutEn.error().message);
    const auto lutPathStr = requireString(**lutF, "lutPath", "LutReference");
    if (!lutPathStr) return Err(lutPathStr.error().code, lutPathStr.error().message);
    const auto lutIntF = requireField(**lutF, "intensity", "LutReference");
    if (!lutIntF) return Err(lutIntF.error().code, lutIntF.error().message);
    const auto lutInt = animatableFromJson<float>(**lutIntF);
    if (!lutInt) return Err(lutInt.error().code, lutInt.error().message);

    cg.lut.enabled = lutEn.value();
    cg.lut.lutPath = utf8StringToPath(lutPathStr.value());
    cg.lut.intensity = lutInt.value();

    if (j.contains("sharpen")) {
        const auto v = requireNumber(j, "sharpen", "ColorGrade");
        if (!v) return Err(v.error().code, v.error().message);
        cg.sharpen = static_cast<float>(std::clamp(v.value(), 0.0, 1.0));
    }
    if (j.contains("hslSecondary")) {
        const Json& hj = j.at("hslSecondary");
        if (!hj.is_object()) {
            return Err(ErrorCode::ParseError, "Field 'hslSecondary' in ColorGrade must be an object");
        }
        for (std::size_t i = 0; i < kHslColorRangeCount; ++i) {
            const std::string id(hslColorRangeId(static_cast<HslColorRange>(i)));
            if (!hj.contains(id)) {
                continue;
            }
            const Json& rj = hj.at(id);
            HslRangeAdjustment& a = cg.hslSecondary.ranges[i];
            for (const auto& [key, dst] : {std::pair{"hueShift", &a.hueShift},
                                           std::pair{"saturationShift", &a.saturationShift},
                                           std::pair{"lightnessShift", &a.lightnessShift}}) {
                const auto v = requireNumber(rj, key, "HslSecondary");
                if (!v) return Err(v.error().code, v.error().message);
                *dst = static_cast<float>(std::clamp(v.value(), -1.0, 1.0));
            }
        }
    }
    return cg;
}

[[nodiscard]] Json toJson(const NoiseReductionSettings& nr) {
    Json obj{{"mode", toString(nr.mode)}, {"strength", nr.strength}};
    if (!nr.modelPath.empty()) {
        obj["modelPath"] = pathToUtf8String(nr.modelPath);
    }
    return obj;
}

[[nodiscard]] Result<NoiseReductionSettings> noiseReductionFromJson(const Json& j) {
    const auto mStr = requireString(j, "mode", "NoiseReductionSettings");
    if (!mStr) return Err(mStr.error().code, mStr.error().message);
    const auto mode = parseNoiseReductionMode(mStr.value());
    if (!mode) return Err(mode.error().code, mode.error().message);
    const auto str = requireNumber(j, "strength", "NoiseReductionSettings");
    if (!str) return Err(str.error().code, str.error().message);

    NoiseReductionSettings out{mode.value(), static_cast<float>(str.value()), {}};
    if (const auto mpIt = j.find("modelPath"); mpIt != j.end() && !mpIt->is_null()) {
        if (!mpIt->is_string()) {
            return Err(ErrorCode::ParseError, "NoiseReductionSettings.modelPath must be string");
        }
        out.modelPath = utf8StringToPath(mpIt->get<std::string>());
    }
    return out;
}

template <typename E, std::size_t N>
[[nodiscard]] std::string enumName(const std::pair<E, std::string_view> (&names)[N], E value) {
    for (const auto& [v, name] : names) {
        if (v == value) {
            return std::string(name);
        }
    }
    return std::string(names[0].second);
}

// Optional fields of one nested style object: absent keys keep the default, numbers are clamped,
// and wrong types or unknown names are errors. The first error sticks.
class OptionalFieldReader {
public:
    OptionalFieldReader(const Json& parent, const char* key, const char* owner = "CaptionStyle.")
        : owner_(owner), context_(key) {
        const auto it = parent.find(key);
        if (it == parent.end() || it->is_null()) {
            return;
        }
        if (!it->is_object()) {
            fail("must be an object");
            return;
        }
        obj_ = &*it;
    }

    OptionalFieldReader& number(const char* key, float lo, float hi, float& dst) {
        if (const Json* v = find(key)) {
            if (!v->is_number() || !std::isfinite(v->get<double>())) {
                fail(std::string(key) + " must be a number");
            } else {
                dst = static_cast<float>(std::clamp(
                    v->get<double>(), static_cast<double>(lo), static_cast<double>(hi)));
            }
        }
        return *this;
    }

    OptionalFieldReader& boolean(const char* key, bool& dst) {
        if (const Json* v = find(key)) {
            if (!v->is_boolean()) {
                fail(std::string(key) + " must be true or false");
            } else {
                dst = v->get<bool>();
            }
        }
        return *this;
    }

    OptionalFieldReader& text(const char* key, std::string& dst) {
        if (const Json* v = find(key)) {
            if (!v->is_string()) {
                fail(std::string(key) + " must be a string");
            } else {
                dst = v->get<std::string>();
            }
        }
        return *this;
    }

    OptionalFieldReader& color(const char* key, ColorRGBA& dst) {
        if (const Json* v = find(key)) {
            const auto c = colorFromJson(*v);
            if (!c) {
                fail(std::string(key) + ": " + c.error().message);
            } else {
                dst = c.value();
            }
        }
        return *this;
    }

    OptionalFieldReader& time(const char* key, RationalTime& dst) {
        if (const Json* v = find(key)) {
            const auto t = rationalTimeFromJson(*v);
            if (!t) {
                fail(std::string(key) + ": " + t.error().message);
            } else if (t->value() <= 0) {
                fail(std::string(key) + " must be positive");
            } else {
                dst = t.value();
            }
        }
        return *this;
    }

    template <typename E, std::size_t N>
    OptionalFieldReader& name(const char* key,
                              const std::pair<E, std::string_view> (&names)[N],
                              E& dst) {
        if (const Json* v = find(key)) {
            if (v->is_string()) {
                for (const auto& [value, text] : names) {
                    if (v->get_ref<const std::string&>() == text) {
                        dst = value;
                        return *this;
                    }
                }
            }
            fail(std::string(key) + " is not a known name");
        }
        return *this;
    }

    [[nodiscard]] Result<void> result() const {
        return error_.empty() ? Result<void>::ok()
                              : Result<void>(Err(ErrorCode::ParseError, error_));
    }

private:
    [[nodiscard]] const Json* find(const char* key) const {
        if (obj_ == nullptr || !error_.empty()) {
            return nullptr;
        }
        const auto it = obj_->find(key);
        return it != obj_->end() ? &*it : nullptr;
    }
    void fail(const std::string& what) {
        error_ = std::string(owner_) + context_ + " " + what;
    }

    const char* owner_;
    const char* context_;
    const Json* obj_ = nullptr;
    std::string error_;
};

constexpr std::pair<StemMode, std::string_view> kStemModeNames[] = {
    {StemMode::FullMix, "full_mix"},
    {StemMode::Vocals, "vocals"},
    {StemMode::Background, "background"},
};

constexpr std::pair<VoiceCharacter, std::string_view> kVoiceCharacterNames[] = {
    {VoiceCharacter::None, "none"},
    {VoiceCharacter::Deep, "deep"},
    {VoiceCharacter::High, "high"},
    {VoiceCharacter::Chipmunk, "chipmunk"},
    {VoiceCharacter::Monster, "monster"},
    {VoiceCharacter::Robot, "robot"},
    {VoiceCharacter::Alien, "alien"},
    {VoiceCharacter::Telephone, "telephone"},
    {VoiceCharacter::Radio, "radio"},
    {VoiceCharacter::Megaphone, "megaphone"},
    {VoiceCharacter::Echo, "echo"},
    {VoiceCharacter::Cave, "cave"},
    {VoiceCharacter::Underwater, "underwater"},
};

[[nodiscard]] Json channelStripToJson(const AudioChannelStrip& strip) {
    Json bands = Json::array();
    for (const ParametricEqBand& b : strip.eqBands) {
        bands.push_back(Json{
            {"enabled", b.enabled},
            {"type", toString(b.type)},
            {"frequencyHz", b.frequencyHz},
            {"gainDb", b.gainDb},
            {"q", b.q},
        });
    }
    return Json{
        {"muted", strip.muted},
        {"eqEnabled", strip.eqEnabled},
        {"gainDb", animatableToJson(strip.gainDb)},
        {"pan", animatableToJson(strip.pan)},
        {"eqBands", std::move(bands)},
        {"compressor",
         Json{
             {"enabled", strip.compressor.enabled},
             {"thresholdDb", strip.compressor.thresholdDb},
             {"ratio", strip.compressor.ratio},
             {"attackMs", strip.compressor.attackMs},
             {"releaseMs", strip.compressor.releaseMs},
             {"kneeDb", strip.compressor.kneeDb},
             {"makeupGainDb", strip.compressor.makeupGainDb},
         }},
        {"limiter",
         Json{
             {"enabled", strip.limiter.enabled},
             {"ceilingDb", strip.limiter.ceilingDb},
             {"releaseMs", strip.limiter.releaseMs},
         }},
        {"denoise", toJson(strip.denoise)},
    };
}

[[nodiscard]] Json toJson(const AudioChannelStrip& strip) {
    Json out = channelStripToJson(strip);
    if (const DuckingSettings& d = strip.ducking; d != DuckingSettings{}) {
        out["ducking"] = Json{{"enabled", d.enabled},
                              {"amountDb", d.amountDb},
                              {"thresholdDb", d.thresholdDb},
                              {"attackMs", d.attackMs},
                              {"releaseMs", d.releaseMs},
                              {"keyTrackId", d.keyTrackId.value()}};
    }
    return out;
}

[[nodiscard]] Result<AudioChannelStrip> channelStripFromJson(const Json& j) {
    AudioChannelStrip strip;
    if (const auto mIt = j.find("muted"); mIt != j.end() && !mIt->is_null()) {
        if (!mIt->is_boolean()) {
            return Err(ErrorCode::ParseError, "AudioChannelStrip.muted must be boolean");
        }
        strip.muted = mIt->get<bool>();
    }
    if (const auto eqEnIt = j.find("eqEnabled"); eqEnIt != j.end() && !eqEnIt->is_null()) {
        if (!eqEnIt->is_boolean()) {
            return Err(ErrorCode::ParseError, "AudioChannelStrip.eqEnabled must be boolean");
        }
        strip.eqEnabled = eqEnIt->get<bool>();
    }
    const auto gainF = requireField(j, "gainDb", "AudioChannelStrip");
    if (!gainF) return Err(gainF.error().code, gainF.error().message);
    const auto panF = requireField(j, "pan", "AudioChannelStrip");
    if (!panF) return Err(panF.error().code, panF.error().message);
    const auto bandsF = requireField(j, "eqBands", "AudioChannelStrip");
    if (!bandsF) return Err(bandsF.error().code, bandsF.error().message);
    const auto compF = requireField(j, "compressor", "AudioChannelStrip");
    if (!compF) return Err(compF.error().code, compF.error().message);
    const auto limF = requireField(j, "limiter", "AudioChannelStrip");
    if (!limF) return Err(limF.error().code, limF.error().message);
    const auto denF = requireField(j, "denoise", "AudioChannelStrip");
    if (!denF) return Err(denF.error().code, denF.error().message);

    const auto gain = animatableFromJson<float>(**gainF);
    if (!gain) return Err(gain.error().code, gain.error().message);
    const auto pan = animatableFromJson<float>(**panF);
    if (!pan) return Err(pan.error().code, pan.error().message);
    strip.gainDb = gain.value();
    strip.pan = pan.value();

    if (!(*bandsF)->is_array()) {
        return Err(ErrorCode::ParseError, "AudioChannelStrip.eqBands must be an array");
    }
    for (const Json& bj : **bandsF) {
        const auto en = requireBool(bj, "enabled", "ParametricEqBand");
        if (!en) return Err(en.error().code, en.error().message);
        const auto tStr = requireString(bj, "type", "ParametricEqBand");
        if (!tStr) return Err(tStr.error().code, tStr.error().message);
        const auto eqType = parseEqFilterType(tStr.value());
        if (!eqType) return Err(eqType.error().code, eqType.error().message);
        const auto freq = requireNumber(bj, "frequencyHz", "ParametricEqBand");
        if (!freq) return Err(freq.error().code, freq.error().message);
        const auto gDb = requireNumber(bj, "gainDb", "ParametricEqBand");
        if (!gDb) return Err(gDb.error().code, gDb.error().message);
        const auto qVal = requireNumber(bj, "q", "ParametricEqBand");
        if (!qVal) return Err(qVal.error().code, qVal.error().message);

        strip.eqBands.push_back(ParametricEqBand{
            en.value(),
            eqType.value(),
            static_cast<float>(freq.value()),
            static_cast<float>(gDb.value()),
            static_cast<float>(qVal.value()),
        });
    }

    const Json& cj = **compF;
    const auto cEn = requireBool(cj, "enabled", "CompressorSettings");
    if (!cEn) return Err(cEn.error().code, cEn.error().message);
    const auto cTh = requireNumber(cj, "thresholdDb", "CompressorSettings");
    if (!cTh) return Err(cTh.error().code, cTh.error().message);
    const auto cRa = requireNumber(cj, "ratio", "CompressorSettings");
    if (!cRa) return Err(cRa.error().code, cRa.error().message);
    const auto cAt = requireNumber(cj, "attackMs", "CompressorSettings");
    if (!cAt) return Err(cAt.error().code, cAt.error().message);
    const auto cRe = requireNumber(cj, "releaseMs", "CompressorSettings");
    if (!cRe) return Err(cRe.error().code, cRe.error().message);
    const auto cKn = requireNumber(cj, "kneeDb", "CompressorSettings");
    if (!cKn) return Err(cKn.error().code, cKn.error().message);
    const auto cMk = requireNumber(cj, "makeupGainDb", "CompressorSettings");
    if (!cMk) return Err(cMk.error().code, cMk.error().message);
    strip.compressor = CompressorSettings{
        cEn.value(),
        static_cast<float>(cTh.value()),
        static_cast<float>(cRa.value()),
        static_cast<float>(cAt.value()),
        static_cast<float>(cRe.value()),
        static_cast<float>(cKn.value()),
        static_cast<float>(cMk.value()),
    };

    const Json& lj = **limF;
    const auto lEn = requireBool(lj, "enabled", "LimiterSettings");
    if (!lEn) return Err(lEn.error().code, lEn.error().message);
    const auto lCe = requireNumber(lj, "ceilingDb", "LimiterSettings");
    if (!lCe) return Err(lCe.error().code, lCe.error().message);
    const auto lRe = requireNumber(lj, "releaseMs", "LimiterSettings");
    if (!lRe) return Err(lRe.error().code, lRe.error().message);
    strip.limiter = LimiterSettings{
        lEn.value(),
        static_cast<float>(lCe.value()),
        static_cast<float>(lRe.value()),
    };

    const auto den = noiseReductionFromJson(**denF);
    if (!den) return Err(den.error().code, den.error().message);
    strip.denoise = den.value();

    std::string keyTrack;
    if (const auto r = OptionalFieldReader(j, "ducking", "AudioChannelStrip.")
                           .boolean("enabled", strip.ducking.enabled)
                           .number("amountDb", 0.0f, 36.0f, strip.ducking.amountDb)
                           .number("thresholdDb", -60.0f, -6.0f, strip.ducking.thresholdDb)
                           .number("attackMs", 5.0f, 1000.0f, strip.ducking.attackMs)
                           .number("releaseMs", 20.0f, 4000.0f, strip.ducking.releaseMs)
                           .text("keyTrackId", keyTrack)
                           .result();
        !r) {
        return Err(r.error().code, r.error().message);
    }
    strip.ducking.keyTrackId = TrackId{keyTrack};
    return strip;
}

// Voice, stem, loudness and tone settings of a clip, written only when changed.
void writeClipVoiceSettings(const AudioClipSettings& a, Json& out) {
    if (a.stem != StemSettings{}) {
        out["stem"] = Json{{"mode", enumName(kStemModeNames, a.stem.mode)},
                           {"strength", a.stem.strength}};
    }
    if (a.enhance != VoiceEnhanceSettings{}) {
        out["enhance"] = Json{{"enabled", a.enhance.enabled}, {"amount", a.enhance.amount}};
    }
    if (a.voiceChanger != VoiceChangerSettings{}) {
        out["voiceChanger"] =
            Json{{"character", enumName(kVoiceCharacterNames, a.voiceChanger.character)},
                 {"pitchSemitones", a.voiceChanger.pitchSemitones},
                 {"mix", a.voiceChanger.mix}};
    }
    if (a.loudness != LoudnessSettings{}) {
        out["loudness"] = Json{{"enabled", a.loudness.enabled},
                               {"targetLufs", a.loudness.targetLufs},
                               {"measuredLufs", a.loudness.measuredLufs},
                               {"gainDb", a.loudness.gainDb}};
    }
    if (a.tone != ClipToneSettings{}) {
        out["tone"] = Json{{"bassDb", a.tone.bassDb},
                           {"midDb", a.tone.midDb},
                           {"trebleDb", a.tone.trebleDb}};
    }
}

[[nodiscard]] Result<void> readClipVoiceSettings(const Json& j, AudioClipSettings& a) {
    constexpr const char* kOwner = "AudioClipSettings.";
    if (auto r = OptionalFieldReader(j, "stem", kOwner)
                     .name("mode", kStemModeNames, a.stem.mode)
                     .number("strength", 0.0f, 1.0f, a.stem.strength)
                     .result();
        !r) {
        return r;
    }
    if (auto r = OptionalFieldReader(j, "enhance", kOwner)
                     .boolean("enabled", a.enhance.enabled)
                     .number("amount", 0.0f, 1.0f, a.enhance.amount)
                     .result();
        !r) {
        return r;
    }
    if (auto r = OptionalFieldReader(j, "voiceChanger", kOwner)
                     .name("character", kVoiceCharacterNames, a.voiceChanger.character)
                     .number("pitchSemitones", -12.0f, 12.0f, a.voiceChanger.pitchSemitones)
                     .number("mix", 0.0f, 1.0f, a.voiceChanger.mix)
                     .result();
        !r) {
        return r;
    }
    if (auto r = OptionalFieldReader(j, "loudness", kOwner)
                     .boolean("enabled", a.loudness.enabled)
                     .number("targetLufs", -40.0f, -5.0f, a.loudness.targetLufs)
                     .number("measuredLufs", -100.0f, 20.0f, a.loudness.measuredLufs)
                     .number("gainDb", -40.0f, 40.0f, a.loudness.gainDb)
                     .result();
        !r) {
        return r;
    }
    return OptionalFieldReader(j, "tone", kOwner)
        .number("bassDb", -12.0f, 12.0f, a.tone.bassDb)
        .number("midDb", -12.0f, 12.0f, a.tone.midDb)
        .number("trebleDb", -12.0f, 12.0f, a.tone.trebleDb)
        .result();
}

constexpr std::pair<TextAccentType, std::string_view> kTextAccentTypeNames[] = {
    {TextAccentType::None, "none"},
    {TextAccentType::LeftBar, "left_bar"},
    {TextAccentType::Underline, "underline"},
    {TextAccentType::Overline, "overline"},
    {TextAccentType::Frame, "frame"},
};

constexpr std::pair<TextUnitAnimationType, std::string_view> kTextUnitAnimationTypeNames[] = {
    {TextUnitAnimationType::None, "none"},
    {TextUnitAnimationType::Typewriter, "typewriter"},
    {TextUnitAnimationType::Fade, "fade"},
    {TextUnitAnimationType::Rise, "rise"},
    {TextUnitAnimationType::Drop, "drop"},
    {TextUnitAnimationType::Slide, "slide"},
    {TextUnitAnimationType::Pop, "pop"},
    {TextUnitAnimationType::Spin, "spin"},
    {TextUnitAnimationType::Wave, "wave"},
    {TextUnitAnimationType::Highlight, "highlight"},
};

constexpr std::pair<TextAnimationUnit, std::string_view> kTextAnimationUnitNames[] = {
    {TextAnimationUnit::Character, "character"},
    {TextAnimationUnit::Word, "word"},
    {TextAnimationUnit::Line, "line"},
};

// Title design fields are written only when changed, so older projects keep their exact JSON.
void writeTitleDesign(const CaptionStyle& s, Json& out) {
    if (s.outline != TextOutlineStyle{}) {
        out["outline"] = Json{{"enabled", s.outline.enabled},
                              {"color", toJson(s.outline.color)},
                              {"width", s.outline.width}};
    }
    if (s.gradient != TextGradientStyle{}) {
        out["gradient"] = Json{{"enabled", s.gradient.enabled},
                               {"endColor", toJson(s.gradient.endColor)},
                               {"angleDegrees", s.gradient.angleDegrees}};
    }
    if (s.extrusion != TextExtrusionStyle{}) {
        out["extrusion"] = Json{{"enabled", s.extrusion.enabled},
                                {"color", toJson(s.extrusion.color)},
                                {"depth", s.extrusion.depth},
                                {"angleDegrees", s.extrusion.angleDegrees},
                                {"bevel", s.extrusion.bevel}};
    }
    if (s.secondaryLine != TextSecondaryLineStyle{}) {
        out["secondaryLine"] = Json{{"enabled", s.secondaryLine.enabled},
                                    {"color", toJson(s.secondaryLine.color)},
                                    {"sizeScale", s.secondaryLine.sizeScale},
                                    {"bold", s.secondaryLine.bold},
                                    {"letterSpacing", s.secondaryLine.letterSpacing}};
    }
    if (s.accent != TextAccentStyle{}) {
        out["accent"] = Json{{"type", enumName(kTextAccentTypeNames, s.accent.type)},
                             {"color", toJson(s.accent.color)},
                             {"thickness", s.accent.thickness},
                             {"gap", s.accent.gap}};
    }
    if (s.unitAnimation != TextUnitAnimation{}) {
        out["unitAnimation"] =
            Json{{"type", enumName(kTextUnitAnimationTypeNames, s.unitAnimation.type)},
                 {"unit", enumName(kTextAnimationUnitNames, s.unitAnimation.unit)},
                 {"duration", toJson(s.unitAnimation.duration)},
                 {"intensity", s.unitAnimation.intensity},
                 {"animateOut", s.unitAnimation.animateOut},
                 {"showCursor", s.unitAnimation.showCursor}};
    }
    const CaptionStyle defaults;
    if (s.keyword != defaults.keyword) {
        out["keyword"] = Json{{"enabled", s.keyword.enabled},
                              {"color", toJson(s.keyword.color)},
                              {"sizeScale", s.keyword.sizeScale}};
    }
    if (s.translationLine != defaults.translationLine) {
        out["translationLine"] = Json{{"enabled", s.translationLine.enabled},
                                      {"color", toJson(s.translationLine.color)},
                                      {"sizeScale", s.translationLine.sizeScale},
                                      {"bold", s.translationLine.bold},
                                      {"letterSpacing", s.translationLine.letterSpacing}};
    }
}

[[nodiscard]] Result<void> readTitleDesign(const Json& j, CaptionStyle& s) {
    const Result<void> results[] = {
        OptionalFieldReader(j, "outline")
            .boolean("enabled", s.outline.enabled)
            .color("color", s.outline.color)
            .number("width", 0.0f, TextOutlineStyle::kMaxWidth, s.outline.width)
            .result(),
        OptionalFieldReader(j, "gradient")
            .boolean("enabled", s.gradient.enabled)
            .color("endColor", s.gradient.endColor)
            .number("angleDegrees", -360.0f, 360.0f, s.gradient.angleDegrees)
            .result(),
        OptionalFieldReader(j, "extrusion")
            .boolean("enabled", s.extrusion.enabled)
            .color("color", s.extrusion.color)
            .number("depth", 0.0f, TextExtrusionStyle::kMaxDepth, s.extrusion.depth)
            .number("angleDegrees", -360.0f, 360.0f, s.extrusion.angleDegrees)
            .number("bevel", 0.0f, 1.0f, s.extrusion.bevel)
            .result(),
        OptionalFieldReader(j, "secondaryLine")
            .boolean("enabled", s.secondaryLine.enabled)
            .color("color", s.secondaryLine.color)
            .number("sizeScale",
                    TextSecondaryLineStyle::kMinSizeScale,
                    TextSecondaryLineStyle::kMaxSizeScale,
                    s.secondaryLine.sizeScale)
            .boolean("bold", s.secondaryLine.bold)
            .number("letterSpacing", -20.0f, 100.0f, s.secondaryLine.letterSpacing)
            .result(),
        OptionalFieldReader(j, "accent")
            .name("type", kTextAccentTypeNames, s.accent.type)
            .color("color", s.accent.color)
            .number("thickness", 0.0f, TextAccentStyle::kMaxThickness, s.accent.thickness)
            .number("gap", 0.0f, TextAccentStyle::kMaxGap, s.accent.gap)
            .result(),
        OptionalFieldReader(j, "unitAnimation")
            .name("type", kTextUnitAnimationTypeNames, s.unitAnimation.type)
            .name("unit", kTextAnimationUnitNames, s.unitAnimation.unit)
            .time("duration", s.unitAnimation.duration)
            .number("intensity", 0.0f, 1.0f, s.unitAnimation.intensity)
            .boolean("animateOut", s.unitAnimation.animateOut)
            .boolean("showCursor", s.unitAnimation.showCursor)
            .result(),
        OptionalFieldReader(j, "keyword")
            .boolean("enabled", s.keyword.enabled)
            .color("color", s.keyword.color)
            .number("sizeScale",
                    TextKeywordStyle::kMinSizeScale,
                    TextKeywordStyle::kMaxSizeScale,
                    s.keyword.sizeScale)
            .result(),
        OptionalFieldReader(j, "translationLine")
            .boolean("enabled", s.translationLine.enabled)
            .color("color", s.translationLine.color)
            .number("sizeScale",
                    TextSecondaryLineStyle::kMinSizeScale,
                    TextSecondaryLineStyle::kMaxSizeScale,
                    s.translationLine.sizeScale)
            .boolean("bold", s.translationLine.bold)
            .number("letterSpacing", -20.0f, 100.0f, s.translationLine.letterSpacing)
            .result(),
    };
    for (const Result<void>& r : results) {
        if (!r) return r;
    }
    return Result<void>::ok();
}

[[nodiscard]] Json toJson(const CaptionStyle& s) {
    Json out{
        {"fontFamily", s.fontFamily},
        {"fontSize", s.fontSize},
        {"fillColor", toJson(s.fillColor)},
        {"highlightColor", toJson(s.highlightColor)},
        {"strokeColor", toJson(s.strokeColor)},
        {"strokeWidth", s.strokeWidth},
        {"backgroundColor", toJson(s.backgroundColor)},
        {"animationPresetId", s.animationPresetId},
        {"bold", s.bold},
        {"italic", s.italic},
        {"alignment", toString(s.alignment)},
        {"letterSpacing", s.letterSpacing},
        {"lineHeight", s.lineHeight},
        {"strokeEnabled", s.strokeEnabled},
        {"shadow",
         Json{
             {"enabled", s.shadow.enabled},
             {"color", toJson(s.shadow.color)},
             {"offsetX", s.shadow.offsetX},
             {"offsetY", s.shadow.offsetY},
             {"blurRadius", s.shadow.blurRadius},
         }},
        {"backgroundBox",
         Json{
             {"enabled", s.backgroundBox.enabled},
             {"color", toJson(s.backgroundBox.color)},
             {"paddingX", s.backgroundBox.paddingX},
             {"paddingY", s.backgroundBox.paddingY},
             {"cornerRadius", s.backgroundBox.cornerRadius},
         }},
        {"wordHighlightEnabled", s.wordHighlightEnabled},
        {"wordHighlightPillEnabled", s.wordHighlightPillEnabled},
        {"wordHighlightPillColor", toJson(s.wordHighlightPillColor)},
    };
    writeTitleDesign(s, out);
    return out;
}

[[nodiscard]] Result<CaptionStyle> captionStyleFromJson(const Json& j) {
    CaptionStyle s;
    const auto ff = requireString(j, "fontFamily", "CaptionStyle");
    if (!ff) return Err(ff.error().code, ff.error().message);
    const auto fs = requireNumber(j, "fontSize", "CaptionStyle");
    if (!fs) return Err(fs.error().code, fs.error().message);
    const auto fillF = requireField(j, "fillColor", "CaptionStyle");
    if (!fillF) return Err(fillF.error().code, fillF.error().message);
    const auto hiF = requireField(j, "highlightColor", "CaptionStyle");
    if (!hiF) return Err(hiF.error().code, hiF.error().message);
    const auto stF = requireField(j, "strokeColor", "CaptionStyle");
    if (!stF) return Err(stF.error().code, stF.error().message);
    const auto sw = requireNumber(j, "strokeWidth", "CaptionStyle");
    if (!sw) return Err(sw.error().code, sw.error().message);
    const auto bgF = requireField(j, "backgroundColor", "CaptionStyle");
    if (!bgF) return Err(bgF.error().code, bgF.error().message);
    const auto anim = requireString(j, "animationPresetId", "CaptionStyle");
    if (!anim) return Err(anim.error().code, anim.error().message);

    const auto fill = colorFromJson(**fillF);
    if (!fill) return Err(fill.error().code, fill.error().message);
    const auto hi = colorFromJson(**hiF);
    if (!hi) return Err(hi.error().code, hi.error().message);
    const auto st = colorFromJson(**stF);
    if (!st) return Err(st.error().code, st.error().message);
    const auto bg = colorFromJson(**bgF);
    if (!bg) return Err(bg.error().code, bg.error().message);

    s.fontFamily = ff.value();
    s.fontSize = static_cast<float>(fs.value());
    s.fillColor = fill.value();
    s.highlightColor = hi.value();
    s.strokeColor = st.value();
    s.strokeWidth = static_cast<float>(sw.value());
    s.backgroundColor = bg.value();
    s.animationPresetId = anim.value();

    if (const auto it = j.find("bold"); it != j.end() && !it->is_null()) {
        if (!it->is_boolean()) return Err(ErrorCode::ParseError, "CaptionStyle.bold must be bool");
        s.bold = it->get<bool>();
    }
    if (const auto it = j.find("italic"); it != j.end() && !it->is_null()) {
        if (!it->is_boolean()) return Err(ErrorCode::ParseError, "CaptionStyle.italic must be bool");
        s.italic = it->get<bool>();
    }
    if (const auto it = j.find("alignment"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.alignment must be string");
        }
        const auto al = parseTextAlignment(it->get<std::string>());
        if (!al) return Err(al.error().code, al.error().message);
        s.alignment = al.value();
    }
    if (const auto it = j.find("letterSpacing"); it != j.end() && !it->is_null()) {
        if (!it->is_number()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.letterSpacing must be number");
        }
        s.letterSpacing = it->get<float>();
    }
    if (const auto it = j.find("lineHeight"); it != j.end() && !it->is_null()) {
        if (!it->is_number()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.lineHeight must be number");
        }
        s.lineHeight = it->get<float>();
    }
    if (const auto it = j.find("strokeEnabled"); it != j.end() && !it->is_null()) {
        if (!it->is_boolean()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.strokeEnabled must be bool");
        }
        s.strokeEnabled = it->get<bool>();
    }
    if (const auto shIt = j.find("shadow"); shIt != j.end() && !shIt->is_null()) {
        if (!shIt->is_object()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.shadow must be object");
        }
        if (const auto en = shIt->find("enabled"); en != shIt->end() && en->is_boolean()) {
            s.shadow.enabled = en->get<bool>();
        }
        if (const auto colF = shIt->find("color"); colF != shIt->end()) {
            const auto col = colorFromJson(*colF);
            if (!col) return Err(col.error().code, col.error().message);
            s.shadow.color = col.value();
        }
        if (const auto ox = shIt->find("offsetX"); ox != shIt->end() && ox->is_number()) {
            s.shadow.offsetX = ox->get<float>();
        }
        if (const auto oy = shIt->find("offsetY"); oy != shIt->end() && oy->is_number()) {
            s.shadow.offsetY = oy->get<float>();
        }
        if (const auto br = shIt->find("blurRadius"); br != shIt->end() && br->is_number()) {
            s.shadow.blurRadius = br->get<float>();
        }
    }
    if (const auto bxIt = j.find("backgroundBox"); bxIt != j.end() && !bxIt->is_null()) {
        if (!bxIt->is_object()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.backgroundBox must be object");
        }
        if (const auto en = bxIt->find("enabled"); en != bxIt->end() && en->is_boolean()) {
            s.backgroundBox.enabled = en->get<bool>();
        }
        if (const auto colF = bxIt->find("color"); colF != bxIt->end()) {
            const auto col = colorFromJson(*colF);
            if (!col) return Err(col.error().code, col.error().message);
            s.backgroundBox.color = col.value();
        }
        if (const auto px = bxIt->find("paddingX"); px != bxIt->end() && px->is_number()) {
            s.backgroundBox.paddingX = px->get<float>();
        }
        if (const auto py = bxIt->find("paddingY"); py != bxIt->end() && py->is_number()) {
            s.backgroundBox.paddingY = py->get<float>();
        }
        if (const auto cr = bxIt->find("cornerRadius"); cr != bxIt->end() && cr->is_number()) {
            s.backgroundBox.cornerRadius = cr->get<float>();
        }
    }
    if (const auto whIt = j.find("wordHighlightEnabled");
        whIt != j.end() && !whIt->is_null()) {
        if (!whIt->is_boolean()) {
            return Err(ErrorCode::ParseError, "CaptionStyle.wordHighlightEnabled must be bool");
        }
        s.wordHighlightEnabled = whIt->get<bool>();
    }
    if (const auto wpIt = j.find("wordHighlightPillEnabled");
        wpIt != j.end() && !wpIt->is_null()) {
        if (!wpIt->is_boolean()) {
            return Err(ErrorCode::ParseError,
                       "CaptionStyle.wordHighlightPillEnabled must be bool");
        }
        s.wordHighlightPillEnabled = wpIt->get<bool>();
    }
    if (const auto wcIt = j.find("wordHighlightPillColor");
        wcIt != j.end() && !wcIt->is_null()) {
        const auto col = colorFromJson(*wcIt);
        if (!col) return Err(col.error().code, col.error().message);
        s.wordHighlightPillColor = col.value();
    }
    if (const auto r = readTitleDesign(j, s); !r) {
        return Err(r.error().code, r.error().message);
    }
    return s;
}

constexpr std::pair<CaptionLanguages, std::string_view> kCaptionLanguagesNames[] = {
    {CaptionLanguages::Both, "both"},
    {CaptionLanguages::Original, "original"},
    {CaptionLanguages::Translation, "translation"},
};

[[nodiscard]] Json toJson(const CaptionSegment& seg) {
    Json words = Json::array();
    for (const TimedWord& w : seg.words) {
        Json word{
            {"text", w.text},
            {"startOffset", toJson(w.startOffset)},
            {"duration", toJson(w.duration)},
            {"confidence", w.confidence},
        };
        if (w.emphasized) {
            word["emphasized"] = true;
        }
        words.push_back(std::move(word));
    }
    Json out{
        {"fullText", seg.fullText},
        {"words", std::move(words)},
        {"style", toJson(seg.style)},
    };
    if (!seg.translation.empty() || seg.languages != CaptionLanguages::Both) {
        out["translation"] = Json{{"text", seg.translation},
                                  {"show", enumName(kCaptionLanguagesNames, seg.languages)}};
    }
    return out;
}

[[nodiscard]] Result<CaptionSegment> captionSegmentFromJson(const Json& j) {
    CaptionSegment seg;
    const auto ft = requireString(j, "fullText", "CaptionSegment");
    if (!ft) return Err(ft.error().code, ft.error().message);
    const auto wordsF = requireField(j, "words", "CaptionSegment");
    if (!wordsF) return Err(wordsF.error().code, wordsF.error().message);
    const auto styleF = requireField(j, "style", "CaptionSegment");
    if (!styleF) return Err(styleF.error().code, styleF.error().message);

    if (!(*wordsF)->is_array()) {
        return Err(ErrorCode::ParseError, "CaptionSegment.words must be an array");
    }
    seg.fullText = ft.value();
    for (const Json& wj : **wordsF) {
        const auto txt = requireString(wj, "text", "TimedWord");
        if (!txt) return Err(txt.error().code, txt.error().message);
        const auto stF = requireField(wj, "startOffset", "TimedWord");
        if (!stF) return Err(stF.error().code, stF.error().message);
        const auto duF = requireField(wj, "duration", "TimedWord");
        if (!duF) return Err(duF.error().code, duF.error().message);
        const auto conf = requireNumber(wj, "confidence", "TimedWord");
        if (!conf) return Err(conf.error().code, conf.error().message);

        const auto st = rationalTimeFromJson(**stF);
        if (!st) return Err(st.error().code, st.error().message);
        const auto du = rationalTimeFromJson(**duF);
        if (!du) return Err(du.error().code, du.error().message);
        TimedWord word{txt.value(), st.value(), du.value(), static_cast<float>(conf.value())};
        if (const auto em = wj.find("emphasized"); em != wj.end()) {
            if (!em->is_boolean()) {
                return Err(ErrorCode::ParseError, "TimedWord.emphasized must be true or false");
            }
            word.emphasized = em->get<bool>();
        }
        seg.words.push_back(std::move(word));
    }
    if (const auto translation = OptionalFieldReader(j, "translation", "CaptionSegment.")
                                     .text("text", seg.translation)
                                     .name("show", kCaptionLanguagesNames, seg.languages)
                                     .result();
        !translation) {
        return Err(translation.error().code, translation.error().message);
    }

    const auto style = captionStyleFromJson(**styleF);
    if (!style) return Err(style.error().code, style.error().message);
    seg.style = style.value();
    return seg;
}

[[nodiscard]] Json toJson(const TimeRemap& tr) {
    Json out{
        {"mode", toString(tr.mode)},
        {"rate", tr.rate},
        {"reverse", tr.reverse},
        {"preservePitch", tr.preservePitch},
        {"freezeFrame", tr.freezeFrame},
        {"frameBlend", toString(tr.frameBlend)},
        {"frozenSourceTime",
         tr.frozenSourceTime.has_value() ? toJson(*tr.frozenSourceTime) : Json(nullptr)},
        {"constantSourceSpan",
         tr.constantSourceSpan.has_value() ? toJson(*tr.constantSourceSpan) : Json(nullptr)},
        {"referenceDuration",
         tr.referenceDuration.has_value() ? toJson(*tr.referenceDuration) : Json(nullptr)},
        {"speedRampOffsetSeconds", animatableToJson(tr.speedRampOffsetSeconds)},
    };
    const AnimatableProperty<double> defaultSpeedCurve{1.0};
    if (tr.speedCurve != defaultSpeedCurve) {
        out["speedCurve"] = animatableToJson(tr.speedCurve);
    }
    return out;
}

[[nodiscard]] Result<TimeRemap> timeRemapFromJson(const Json& j) {
    TimeRemap tr;
    const auto modeStr = requireString(j, "mode", "TimeRemap");
    if (!modeStr) return Err(modeStr.error().code, modeStr.error().message);
    const auto mode = parseTimeRemapMode(modeStr.value());
    if (!mode) return Err(mode.error().code, mode.error().message);
    const auto rate = requireNumber(j, "rate", "TimeRemap");
    if (!rate) return Err(rate.error().code, rate.error().message);
    const auto rev = requireBool(j, "reverse", "TimeRemap");
    if (!rev) return Err(rev.error().code, rev.error().message);
    const auto pitch = requireBool(j, "preservePitch", "TimeRemap");
    if (!pitch) return Err(pitch.error().code, pitch.error().message);
    const auto fbStr = requireString(j, "frameBlend", "TimeRemap");
    if (!fbStr) return Err(fbStr.error().code, fbStr.error().message);
    const auto fb = parseFrameBlendMode(fbStr.value());
    if (!fb) return Err(fb.error().code, fb.error().message);
    const auto curveF = requireField(j, "speedRampOffsetSeconds", "TimeRemap");
    if (!curveF) return Err(curveF.error().code, curveF.error().message);
    const auto curve = animatableFromJson<double>(**curveF);
    if (!curve) return Err(curve.error().code, curve.error().message);

    tr.mode = mode.value();
    tr.rate = rate.value();
    tr.reverse = rev.value();
    tr.preservePitch = pitch.value();
    tr.freezeFrame = (tr.mode == TimeRemapMode::FreezeFrame);
    tr.frameBlend = fb.value();
    tr.speedRampOffsetSeconds = curve.value();

    if (const auto scIt = j.find("speedCurve"); scIt != j.end() && !scIt->is_null()) {
        const auto sc = animatableFromJson<double>(*scIt);
        if (!sc) return Err(sc.error().code, sc.error().message);
        tr.speedCurve = sc.value();
    }

    if (const auto ffIt = j.find("freezeFrame"); ffIt != j.end() && !ffIt->is_null()) {
        if (!ffIt->is_boolean()) {
            return Err(ErrorCode::ParseError, "Field 'freezeFrame' in TimeRemap must be boolean");
        }
        tr.freezeFrame = ffIt->get<bool>();
    }
    if (const auto fstIt = j.find("frozenSourceTime"); fstIt != j.end() && !fstIt->is_null()) {
        const auto fst = rationalTimeFromJson(*fstIt);
        if (!fst) return Err(fst.error().code, fst.error().message);
        tr.frozenSourceTime = fst.value();
    }
    if (const auto cssIt = j.find("constantSourceSpan"); cssIt != j.end() && !cssIt->is_null()) {
        const auto css = rationalTimeFromJson(*cssIt);
        if (!css) return Err(css.error().code, css.error().message);
        tr.constantSourceSpan = css.value();
    }
    if (const auto rdIt = j.find("referenceDuration"); rdIt != j.end() && !rdIt->is_null()) {
        const auto rd = rationalTimeFromJson(*rdIt);
        if (!rd) return Err(rd.error().code, rd.error().message);
        tr.referenceDuration = rd.value();
    }
    return tr;
}

[[nodiscard]] Json clipSourceToJson(const ClipSource& src) {
    return std::visit(
        [](const auto& s) -> Json {
            using S = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<S, MediaClipSource>) {
                return Json{{"type", "media"}, {"assetId", s.assetId.value()}};
            } else if constexpr (std::is_same_v<S, SequenceClipSource>) {
                return Json{{"type", "sequence"}, {"sequenceId", s.sequenceId.value()}};
            } else if constexpr (std::is_same_v<S, AdjustmentLayerSource>) {
                return Json{{"type", "adjustment_layer"}};
            } else if constexpr (std::is_same_v<S, TextClipSource>) {
                return Json{
                    {"type", "text"},
                    {"text", s.text},
                    {"style", toJson(s.style)},
                    {"captionData", s.captionData.has_value() ? toJson(*s.captionData) : Json(nullptr)},
                    {"inAnimation",
                     Json{
                         {"type", toString(s.inAnimation.type)},
                         {"duration", toJson(s.inAnimation.duration)},
                     }},
                    {"outAnimation",
                     Json{
                         {"type", toString(s.outAnimation.type)},
                         {"duration", toJson(s.outAnimation.duration)},
                     }},
                    {"loopAnimation",
                     Json{
                         {"type", toString(s.loopAnimation.type)},
                         {"cycleDuration", toJson(s.loopAnimation.cycleDuration)},
                     }},
                };
            } else if constexpr (std::is_same_v<S, StickerClipSource>) {
                return Json{
                    {"type", "sticker"},
                    {"stickerAssetId", s.stickerAssetId.value()},
                    {"loopAnimation", s.loopAnimation},
                    {"stickerId", s.stickerId},
                    {"filePath", pathToUtf8String(s.filePath)},
                    {"playbackRate", s.playbackRate},
                };
            } else {
                return Json{{"type", "solid_color"}, {"color", toJson(s.color)}};
            }
        },
        src);
}

[[nodiscard]] Result<ClipSource> clipSourceFromJson(const Json& j) {
    const auto typeStr = requireString(j, "type", "ClipSource");
    if (!typeStr) return Err(typeStr.error().code, typeStr.error().message);
    const std::string& t = typeStr.value();

    if (t == "media") {
        const auto id = requireString(j, "assetId", "MediaClipSource");
        if (!id) return Err(id.error().code, id.error().message);
        return ClipSource{MediaClipSource{AssetId(id.value())}};
    }
    if (t == "sequence") {
        const auto id = requireString(j, "sequenceId", "SequenceClipSource");
        if (!id) return Err(id.error().code, id.error().message);
        return ClipSource{SequenceClipSource{SequenceId(id.value())}};
    }
    if (t == "adjustment_layer") {
        return ClipSource{AdjustmentLayerSource{}};
    }
    if (t == "text") {
        const auto txt = requireString(j, "text", "TextClipSource");
        if (!txt) return Err(txt.error().code, txt.error().message);
        const auto stF = requireField(j, "style", "TextClipSource");
        if (!stF) return Err(stF.error().code, stF.error().message);
        const auto st = captionStyleFromJson(**stF);
        if (!st) return Err(st.error().code, st.error().message);

        TextClipSource out{txt.value(), st.value(), std::nullopt};
        if (const auto capIt = j.find("captionData"); capIt != j.end() && !capIt->is_null()) {
            const auto cap = captionSegmentFromJson(*capIt);
            if (!cap) return Err(cap.error().code, cap.error().message);
            out.captionData = cap.value();
        }
        if (const auto inIt = j.find("inAnimation"); inIt != j.end() && inIt->is_object()) {
            const auto tpStr = requireString(*inIt, "type", "TextInOutAnimation");
            if (!tpStr) return Err(tpStr.error().code, tpStr.error().message);
            const auto tp = parseTextInOutAnimationType(tpStr.value());
            if (!tp) return Err(tp.error().code, tp.error().message);
            out.inAnimation.type = tp.value();
            if (const auto dIt = inIt->find("duration"); dIt != inIt->end() && !dIt->is_null()) {
                const auto d = rationalTimeFromJson(*dIt);
                if (!d) return Err(d.error().code, d.error().message);
                out.inAnimation.duration = d.value();
            }
        }
        if (const auto outIt = j.find("outAnimation"); outIt != j.end() && outIt->is_object()) {
            const auto tpStr = requireString(*outIt, "type", "TextInOutAnimation");
            if (!tpStr) return Err(tpStr.error().code, tpStr.error().message);
            const auto tp = parseTextInOutAnimationType(tpStr.value());
            if (!tp) return Err(tp.error().code, tp.error().message);
            out.outAnimation.type = tp.value();
            if (const auto dIt = outIt->find("duration"); dIt != outIt->end() && !dIt->is_null()) {
                const auto d = rationalTimeFromJson(*dIt);
                if (!d) return Err(d.error().code, d.error().message);
                out.outAnimation.duration = d.value();
            }
        }
        if (const auto lpIt = j.find("loopAnimation"); lpIt != j.end() && lpIt->is_object()) {
            const auto tpStr = requireString(*lpIt, "type", "TextLoopAnimation");
            if (!tpStr) return Err(tpStr.error().code, tpStr.error().message);
            const auto tp = parseTextLoopAnimationType(tpStr.value());
            if (!tp) return Err(tp.error().code, tp.error().message);
            out.loopAnimation.type = tp.value();
            if (const auto dIt = lpIt->find("cycleDuration");
                dIt != lpIt->end() && !dIt->is_null()) {
                const auto d = rationalTimeFromJson(*dIt);
                if (!d) return Err(d.error().code, d.error().message);
                out.loopAnimation.cycleDuration = d.value();
            }
        }
        return ClipSource{std::move(out)};
    }
    if (t == "sticker") {
        StickerClipSource stOut;
        if (const auto idIt = j.find("stickerAssetId"); idIt != j.end() && idIt->is_string()) {
            stOut.stickerAssetId = AssetId(idIt->get<std::string>());
        } else {
            const auto reqId = requireString(j, "stickerAssetId", "StickerClipSource");
            if (!reqId) return Err(reqId.error().code, reqId.error().message);
        }
        if (const auto loopIt = j.find("loopAnimation"); loopIt != j.end() && !loopIt->is_null()) {
            if (!loopIt->is_boolean()) {
                return Err(ErrorCode::ParseError, "StickerClipSource.loopAnimation must be bool");
            }
            stOut.loopAnimation = loopIt->get<bool>();
        }
        if (const auto sidIt = j.find("stickerId"); sidIt != j.end() && !sidIt->is_null()) {
            if (!sidIt->is_string()) {
                return Err(ErrorCode::ParseError, "StickerClipSource.stickerId must be string");
            }
            stOut.stickerId = sidIt->get<std::string>();
        }
        if (const auto fpIt = j.find("filePath"); fpIt != j.end() && !fpIt->is_null()) {
            if (!fpIt->is_string()) {
                return Err(ErrorCode::ParseError, "StickerClipSource.filePath must be string");
            }
            stOut.filePath = utf8StringToPath(fpIt->get<std::string>());
        }
        if (const auto prIt = j.find("playbackRate"); prIt != j.end() && !prIt->is_null()) {
            if (!prIt->is_number()) {
                return Err(ErrorCode::ParseError, "StickerClipSource.playbackRate must be number");
            }
            stOut.playbackRate = prIt->get<double>();
        }
        return ClipSource{std::move(stOut)};
    }
    if (t == "solid_color") {
        const auto colF = requireField(j, "color", "SolidColorSource");
        if (!colF) return Err(colF.error().code, colF.error().message);
        const auto col = colorFromJson(**colF);
        if (!col) return Err(col.error().code, col.error().message);
        return ClipSource{SolidColorSource{col.value()}};
    }
    return Err(ErrorCode::ParseError, "Unknown ClipSource type: " + t);
}

[[nodiscard]] Json toJson(const EffectInstance& fx) {
    Json masks = Json::array();
    for (const Mask& m : fx.masks) {
        masks.push_back(toJson(m));
    }
    return Json{
        {"id", fx.id.value()},
        {"definitionId", fx.definitionId},
        {"displayName", fx.displayName},
        {"enabled", fx.enabled},
        {"parameters", paramMapToJson(fx.parameters)},
        {"masks", std::move(masks)},
    };
}

[[nodiscard]] Result<EffectInstance> effectFromJson(const Json& j) {
    EffectInstance fx;
    const auto id = requireString(j, "id", "EffectInstance");
    if (!id) return Err(id.error().code, id.error().message);
    const auto defId = requireString(j, "definitionId", "EffectInstance");
    if (!defId) return Err(defId.error().code, defId.error().message);
    const auto disp = requireString(j, "displayName", "EffectInstance");
    if (!disp) return Err(disp.error().code, disp.error().message);
    const auto en = requireBool(j, "enabled", "EffectInstance");
    if (!en) return Err(en.error().code, en.error().message);
    const auto paramsF = requireField(j, "parameters", "EffectInstance");
    if (!paramsF) return Err(paramsF.error().code, paramsF.error().message);
    const auto masksF = requireField(j, "masks", "EffectInstance");
    if (!masksF) return Err(masksF.error().code, masksF.error().message);

    const auto params = paramMapFromJson(**paramsF);
    if (!params) return Err(params.error().code, params.error().message);
    if (!(*masksF)->is_array()) {
        return Err(ErrorCode::ParseError, "EffectInstance.masks must be an array");
    }

    fx.id = EffectId(id.value());
    fx.definitionId = defId.value();
    fx.displayName = disp.value();
    fx.enabled = en.value();
    fx.parameters = params.value();
    for (const Json& mj : **masksF) {
        const auto m = maskFromJson(mj);
        if (!m) return Err(m.error().code, m.error().message);
        fx.masks.push_back(m.value());
    }
    return fx;
}

constexpr std::pair<ReframeTarget, std::string_view> kReframeTargetNames[] = {
    {ReframeTarget::Subject, "subject"},
    {ReframeTarget::Face, "face"},
    {ReframeTarget::Object, "object"},
};

// Measured samples can be many, so they are kept as plain numbers with one common time rate
[[nodiscard]] Json toJson(const ReframeSettings& r) {
    Json out{{"enabled", r.enabled},
             {"smoothness", r.smoothness},
             {"zoom", r.zoom},
             {"keepSize", r.keepSize},
             {"referenceSize", r.referenceSize},
             {"fileSize", r.sourceFileSizeSnapshot},
             {"fileTime", r.sourceLastWriteTicksSnapshot}};
    for (const auto& [value, name] : kReframeTargetNames) {
        if (value == r.target) out["target"] = name;
    }
    if (!r.samples.empty()) {
        const Rational rate = r.samples.front().sourcePts.rate();
        Json list = Json::array();
        for (const ReframeSample& s : r.samples) {
            list.push_back(Json::array({s.sourcePts.rescaledTo(rate).value(), s.center.x, s.center.y, s.size,
                                        s.confidence, s.cut ? 1 : 0}));
        }
        out["rate"] = toJson(rate);
        out["samples"] = std::move(list);
    }
    return out;
}

[[nodiscard]] Json toJson(const std::vector<ImageStroke>& strokes);
[[nodiscard]] Result<void> readStrokes(const Json& parent, const char* key, std::vector<ImageStroke>& out);

[[nodiscard]] Json toJson(const VideoCleanupSettings& c) {
    Json out{{"noiseReduction", c.noiseReduction},
             {"deflicker", c.deflicker},
             {"deflickerStrength", c.deflickerStrength},
             {"fileSize", c.sourceFileSizeSnapshot},
             {"fileTime", c.sourceLastWriteTicksSnapshot}};
    if (c.flicker != nullptr && !c.flicker->samples.empty()) {
        const Rational rate = c.flicker->samples.front().sourcePts.rate();
        Json list = Json::array();
        for (const FlickerCurve::Sample& s : c.flicker->samples) {
            Json row = Json::array({s.sourcePts.rescaledTo(rate).value(), s.cut ? 1 : 0});
            for (const std::int16_t v : s.level) {
                row.push_back(v);
            }
            list.push_back(std::move(row));
        }
        out["rate"] = toJson(rate);
        out["flicker"] = std::move(list);
    }
    return out;
}

void readFileSignature(const Json& j, std::uint64_t& size, std::int64_t& time) {
    if (const auto it = j.find("fileSize"); it != j.end() && it->is_number_integer()) {
        size = it->get<std::uint64_t>();
    }
    if (const auto it = j.find("fileTime"); it != j.end() && it->is_number_integer()) {
        time = it->get<std::int64_t>();
    }
}

// Calls `add(time, row)` for each row of `count` numbers in `j[key]`.
template <typename Add>
[[nodiscard]] Result<void> readSampleRows(const Json& j, const char* key, std::size_t count, Add add) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) {
        return Result<void>::ok();
    }
    const auto rateField = requireField(j, "rate", key);
    if (!rateField) return Err(rateField.error().code, rateField.error().message);
    const auto rate = rationalFromJson(**rateField);
    if (!rate) return Err(rate.error().code, rate.error().message);
    if (!it->is_array()) {
        return Err(ErrorCode::ParseError, std::string(key) + " must be an array");
    }
    for (const Json& row : *it) {
        if (!row.is_array() || row.size() != count || !row[0].is_number_integer() ||
            !std::all_of(row.begin(), row.end(), [](const Json& v) { return v.is_number(); })) {
            return Err(ErrorCode::ParseError, std::string(key) + " has a broken row");
        }
        add(RationalTime{row[0].get<std::int64_t>(), rate.value()}, row);
    }
    return Result<void>::ok();
}

[[nodiscard]] Result<void> readReframe(const Json& clip, ReframeSettings& out) {
    const auto read = OptionalFieldReader(clip, "reframe", "Clip.")
                          .boolean("enabled", out.enabled)
                          .name("target", kReframeTargetNames, out.target)
                          .number("smoothness", 0.0f, 1.0f, out.smoothness)
                          .number("zoom", 1.0f, ReframeSettings::kMaxZoom, out.zoom)
                          .boolean("keepSize", out.keepSize)
                          .number("referenceSize", 0.0f, 1.0f, out.referenceSize)
                          .result();
    const auto it = clip.find("reframe");
    if (!read || it == clip.end() || it->is_null()) {
        return read;
    }
    readFileSignature(*it, out.sourceFileSizeSnapshot, out.sourceLastWriteTicksSnapshot);
    const auto rows = readSampleRows(*it, "samples", 6, [&](const RationalTime& time, const Json& row) {
        const auto unit = [&row](std::size_t i) { return std::clamp(row[i].get<float>(), 0.0f, 1.0f); };
        out.samples.push_back(ReframeSample{time, Vec2{unit(1), unit(2)}, unit(3), unit(4), row[5].get<float>() != 0.0f});
    });
    std::stable_sort(out.samples.begin(), out.samples.end(),
                     [](const ReframeSample& a, const ReframeSample& b) { return a.sourcePts < b.sourcePts; });
    return rows;
}

[[nodiscard]] Result<void> readCleanup(const Json& clip, VideoCleanupSettings& out) {
    const auto read = OptionalFieldReader(clip, "cleanup", "Clip.")
                          .number("noiseReduction", 0.0f, 1.0f, out.noiseReduction)
                          .boolean("deflicker", out.deflicker)
                          .number("deflickerStrength", 0.0f, 1.0f, out.deflickerStrength)
                          .result();
    const auto it = clip.find("cleanup");
    if (!read || it == clip.end() || it->is_null()) {
        return read;
    }
    readFileSignature(*it, out.sourceFileSizeSnapshot, out.sourceLastWriteTicksSnapshot);
    auto curve = std::make_shared<FlickerCurve>();
    const auto rows = readSampleRows(*it, "flicker", 2 + FlickerCurve::kBands, [&](const RationalTime& time, const Json& row) {
        FlickerCurve::Sample s;
        s.sourcePts = time;
        s.cut = row[1].get<float>() != 0.0f;
        for (std::size_t b = 0; b < s.level.size(); ++b) {
            s.level[b] = static_cast<std::int16_t>(std::clamp(row[2 + b].get<double>(), -32767.0, 32767.0));
        }
        curve->samples.push_back(s);
    });
    std::stable_sort(curve->samples.begin(), curve->samples.end(),
                     [](const FlickerCurve::Sample& a, const FlickerCurve::Sample& b) { return a.sourcePts < b.sourcePts; });
    if (!curve->samples.empty()) {
        out.flicker = std::move(curve);
    }
    return rows;
}

[[nodiscard]] Json toJson(const ObjectRemovalSettings& r) {
    Json marks = Json::array();
    for (const ObjectMarkKeyframe& m : r.marks) {
        Json mj{{"sourcePts", toJson(m.sourcePts)}};
        if (m.box.has_value()) {
            mj["box"] = Json::array({m.box->x, m.box->y, m.box->width, m.box->height});
        }
        if (!m.strokes.empty()) {
            mj["strokes"] = toJson(m.strokes);
        }
        marks.push_back(std::move(mj));
    }

    Json out{
        {"enabled", r.enabled},
        {"useLamaModel", r.useLamaModel},
        {"edgeBlend", r.edgeBlend},
        {"fileSize", r.sourceFileSizeSnapshot},
        {"fileTime", r.sourceLastWriteTicksSnapshot},
        {"marks", std::move(marks)},
    };

    if (!r.track.empty()) {
        const Rational rate = r.track.front().sourcePts.rate();
        Json list = Json::array();
        for (const ObjectTrackSample& s : r.track) {
            list.push_back(Json::array({s.sourcePts.rescaledTo(rate).value(),
                                        s.center.x,
                                        s.center.y,
                                        s.scale,
                                        s.rotationDegrees,
                                        s.confidence,
                                        s.cut ? 1 : 0}));
        }
        out["rate"] = toJson(rate);
        out["track"] = std::move(list);
    }
    return out;
}

[[nodiscard]] Result<void> readObjectRemoval(const Json& clip, ObjectRemovalSettings& out) {
    const auto read = OptionalFieldReader(clip, "objectRemoval", "Clip.")
                          .boolean("enabled", out.enabled)
                          .boolean("useLamaModel", out.useLamaModel)
                          .number("edgeBlend", 0.0f, 1.0f, out.edgeBlend)
                          .result();
    const auto it = clip.find("objectRemoval");
    if (!read || it == clip.end() || it->is_null()) {
        return read;
    }
    readFileSignature(*it, out.sourceFileSizeSnapshot, out.sourceLastWriteTicksSnapshot);

    if (const auto mIt = it->find("marks"); mIt != it->end() && !mIt->is_null()) {
        if (!mIt->is_array() || mIt->size() > ObjectRemovalSettings::kMaxKeyframes) {
            return Err(ErrorCode::ParseError, "Clip.objectRemoval.marks must be an array");
        }
        for (const Json& mj : *mIt) {
            if (!mj.is_object()) {
                return Err(ErrorCode::ParseError, "Clip.objectRemoval.marks item must be an object");
            }
            const auto ptsField = requireField(mj, "sourcePts", "ObjectMarkKeyframe");
            if (!ptsField) return Err(ptsField.error().code, ptsField.error().message);
            const auto pts = rationalTimeFromJson(**ptsField);
            if (!pts) return Err(pts.error().code, pts.error().message);

            ObjectMarkKeyframe kf;
            kf.sourcePts = pts.value();
            if (const auto bIt = mj.find("box"); bIt != mj.end() && !bIt->is_null()) {
                if (!bIt->is_array() || bIt->size() != 4 ||
                    !std::all_of(bIt->begin(), bIt->end(), [](const Json& v) { return v.is_number(); })) {
                    return Err(ErrorCode::ParseError, "ObjectMarkKeyframe.box must be 4 numbers");
                }
                kf.box = RectF{(*bIt)[0].get<float>(),
                               (*bIt)[1].get<float>(),
                               (*bIt)[2].get<float>(),
                               (*bIt)[3].get<float>()};
            }
            if (const auto sr = readStrokes(mj, "strokes", kf.strokes); !sr) {
                return Err(sr.error().code, sr.error().message);
            }
            out.marks.push_back(std::move(kf));
        }
    }

    const auto rows = readSampleRows(*it, "track", 7, [&](const RationalTime& time, const Json& row) {
        out.track.push_back(ObjectTrackSample{
            time,
            Vec2{row[1].get<float>(), row[2].get<float>()},
            row[3].get<float>(),
            row[4].get<float>(),
            row[5].get<float>(),
            row[6].get<float>() != 0.0f,
        });
    });
    if (!rows) return rows;
    sanitizeObjectRemovalSettings(out);
    return Result<void>::ok();
}

[[nodiscard]] Json toJson(const VideoBeautySettings& b) {
    auto rgbaArr = [](const ColorRGBA& c) { return Json::array({c.r, c.g, c.b, c.a}); };
    Json out{
        {"enabled", b.enabled},
        {"face",
         Json{{"smooth", b.face.smooth},
              {"evenTone", b.face.evenTone},
              {"brighten", b.face.brighten},
              {"whitenTeeth", b.face.whitenTeeth},
              {"brightenEyes", b.face.brightenEyes},
              {"enlargeEyes", b.face.enlargeEyes},
              {"slimFace", b.face.slimFace}}},
        {"darkCircles", b.darkCircles},
        {"noseSize", b.noseSize},
        {"makeup",
         Json{{"presetId", b.makeup.presetId},
              {"lipstickColor", rgbaArr(b.makeup.lipstickColor)},
              {"lipstickStrength", b.makeup.lipstickStrength},
              {"blushColor", rgbaArr(b.makeup.blushColor)},
              {"blushStrength", b.makeup.blushStrength},
              {"eyeShadowColor", rgbaArr(b.makeup.eyeShadowColor)},
              {"eyeShadowStrength", b.makeup.eyeShadowStrength},
              {"eyebrowColor", rgbaArr(b.makeup.eyebrowColor)},
              {"eyebrowStrength", b.makeup.eyebrowStrength}}},
        {"body",
         Json{{"slim", b.body.slim},
              {"waist", b.body.waist},
              {"legs", b.body.legs},
              {"shoulders", b.body.shoulders}}},
        {"targetFaceId", b.targetFaceId},
        {"bodyAvailable", b.bodyAvailable},
        {"bodyUnavailableReason", b.bodyUnavailableReason},
        {"fileSize", b.sourceFileSizeSnapshot},
        {"fileTime", b.sourceLastWriteTicksSnapshot},
    };
    if (!b.tracks.empty()) {
        Json tracksJson = Json::array();
        for (const TrackedFaceTrack& t : b.tracks) {
            if (t.samples.empty()) continue;
            const Rational rate = t.samples.front().sourcePts.rate();
            Json rows = Json::array();
            for (const TrackedFaceSample& s : t.samples) {
                rows.push_back(Json::array({
                    s.sourcePts.rescaledTo(rate).value(),
                    s.box.x, s.box.y, s.box.width, s.box.height,
                    s.leftEye.x, s.leftEye.y,
                    s.rightEye.x, s.rightEye.y,
                    s.mouth.x, s.mouth.y,
                    s.confidence,
                    s.cut ? 1 : 0,
                }));
            }
            tracksJson.push_back(Json{
                {"id", t.id},
                {"label", t.label},
                {"rate", toJson(rate)},
                {"samples", std::move(rows)},
            });
        }
        out["tracks"] = std::move(tracksJson);
    }
    return out;
}

[[nodiscard]] Result<void> readVideoBeauty(const Json& clip, VideoBeautySettings& out) {
    const auto it = clip.find("beauty");
    if (it == clip.end() || it->is_null()) {
        return Result<void>::ok();
    }
    if (!it->is_object()) {
        return Err(ErrorCode::ParseError, "Clip.beauty must be an object");
    }
    const auto readTop = OptionalFieldReader(clip, "beauty", "Clip.")
                             .boolean("enabled", out.enabled)
                             .number("darkCircles", 0.0f, 1.0f, out.darkCircles)
                             .number("noseSize", -1.0f, 1.0f, out.noseSize)
                             .boolean("bodyAvailable", out.bodyAvailable)
                             .result();
    if (!readTop) return readTop;
    if (const auto tf = it->find("targetFaceId"); tf != it->end() && tf->is_number_integer()) {
        out.targetFaceId = tf->get<int>();
    }
    if (const auto br = it->find("bodyUnavailableReason"); br != it->end() && br->is_string()) {
        out.bodyUnavailableReason = br->get<std::string>();
    }
    readFileSignature(*it, out.sourceFileSizeSnapshot, out.sourceLastWriteTicksSnapshot);

    if (const auto readFace = OptionalFieldReader(*it, "face", "Clip.beauty.")
                                  .number("smooth", 0.0f, 1.0f, out.face.smooth)
                                  .number("evenTone", 0.0f, 1.0f, out.face.evenTone)
                                  .number("brighten", 0.0f, 1.0f, out.face.brighten)
                                  .number("whitenTeeth", 0.0f, 1.0f, out.face.whitenTeeth)
                                  .number("brightenEyes", 0.0f, 1.0f, out.face.brightenEyes)
                                  .number("enlargeEyes", 0.0f, 1.0f, out.face.enlargeEyes)
                                  .number("slimFace", 0.0f, 1.0f, out.face.slimFace)
                                  .result();
        !readFace) {
        return readFace;
    }

    if (const auto mIt = it->find("makeup"); mIt != it->end() && mIt->is_object()) {
        const auto readMakeup = OptionalFieldReader(*it, "makeup", "Clip.beauty.")
                                    .number("lipstickStrength", 0.0f, 1.0f, out.makeup.lipstickStrength)
                                    .number("blushStrength", 0.0f, 1.0f, out.makeup.blushStrength)
                                    .number("eyeShadowStrength", 0.0f, 1.0f, out.makeup.eyeShadowStrength)
                                    .number("eyebrowStrength", 0.0f, 1.0f, out.makeup.eyebrowStrength)
                                    .result();
        if (!readMakeup) return readMakeup;
        if (const auto pid = mIt->find("presetId"); pid != mIt->end() && pid->is_string()) {
            out.makeup.presetId = pid->get<std::string>();
        }
        auto readRgba = [](const Json& parent, const char* key, ColorRGBA& dst) {
            if (const auto c = parent.find(key);
                c != parent.end() && c->is_array() && c->size() >= 3 &&
                std::all_of(c->begin(), c->end(), [](const Json& v) { return v.is_number(); })) {
                dst.r = (*c)[0].get<float>();
                dst.g = (*c)[1].get<float>();
                dst.b = (*c)[2].get<float>();
                dst.a = (c->size() >= 4) ? (*c)[3].get<float>() : 1.0f;
            }
        };
        readRgba(*mIt, "lipstickColor", out.makeup.lipstickColor);
        readRgba(*mIt, "blushColor", out.makeup.blushColor);
        readRgba(*mIt, "eyeShadowColor", out.makeup.eyeShadowColor);
        readRgba(*mIt, "eyebrowColor", out.makeup.eyebrowColor);
    }

    if (const auto readBody = OptionalFieldReader(*it, "body", "Clip.beauty.")
                                  .number("slim", -1.0f, 1.0f, out.body.slim)
                                  .number("waist", -1.0f, 1.0f, out.body.waist)
                                  .number("legs", -1.0f, 1.0f, out.body.legs)
                                  .number("shoulders", -1.0f, 1.0f, out.body.shoulders)
                                  .result();
        !readBody) {
        return readBody;
    }

    if (const auto trIt = it->find("tracks"); trIt != it->end() && !trIt->is_null()) {
        if (!trIt->is_array() || trIt->size() > VideoBeautySettings::kMaxFaces) {
            return Err(ErrorCode::ParseError, "Clip.beauty.tracks must be an array");
        }
        for (const Json& tj : *trIt) {
            if (!tj.is_object()) {
                return Err(ErrorCode::ParseError, "Clip.beauty.tracks item must be an object");
            }
            TrackedFaceTrack track;
            if (const auto idIt = tj.find("id"); idIt != tj.end() && idIt->is_number_integer()) {
                track.id = idIt->get<int>();
            }
            if (const auto lblIt = tj.find("label"); lblIt != tj.end() && lblIt->is_string()) {
                track.label = lblIt->get<std::string>();
            }
            const auto rows = readSampleRows(tj, "samples", 13, [&](const RationalTime& time, const Json& row) {
                track.samples.push_back(TrackedFaceSample{
                    time,
                    RectF{row[1].get<float>(), row[2].get<float>(), row[3].get<float>(), row[4].get<float>()},
                    Vec2{row[5].get<float>(), row[6].get<float>()},
                    Vec2{row[7].get<float>(), row[8].get<float>()},
                    Vec2{row[9].get<float>(), row[10].get<float>()},
                    row[11].get<float>(),
                    row[12].get<float>() != 0.0f,
                });
            });
            if (!rows) return rows;
            out.tracks.push_back(std::move(track));
        }
    }
    sanitizeVideoBeautySettings(out);
    return Result<void>::ok();
}

[[nodiscard]] Json toJson(const Clip& clip) {
    Json masks = Json::array();
    for (const Mask& m : clip.masks) {
        masks.push_back(toJson(m));
    }
    Json effects = Json::array();
    for (const EffectInstance& fx : clip.effects) {
        effects.push_back(toJson(fx));
    }
    Json out{
        {"id", clip.id.value()},
        {"name", clip.name},
        {"enabled", clip.enabled},
        {"source", clipSourceToJson(clip.source)},
        {"timelineStart", toJson(clip.timelineStart)},
        {"duration", toJson(clip.duration)},
        {"sourceIn", toJson(clip.sourceIn)},
        {"linkGroupId", clip.linkGroupId.has_value() ? Json(clip.linkGroupId->value()) : Json(nullptr)},
        {"timeRemap", toJson(clip.timeRemap)},
        {"transform", toJson(clip.transform)},
        {"opacity", animatableToJson(clip.opacity)},
        {"blendMode", toString(clip.blendMode)},
        {"colorGrade", toJson(clip.colorGrade)},
        {"masks", std::move(masks)},
        {"effects", std::move(effects)},
        {"audioSettings",
         Json{
             {"muted", clip.audioSettings.muted},
             {"gainDb", animatableToJson(clip.audioSettings.gainDb)},
             {"pan", animatableToJson(clip.audioSettings.pan)},
             {"fadeInDuration", toJson(clip.audioSettings.fadeInDuration)},
             {"fadeOutDuration", toJson(clip.audioSettings.fadeOutDuration)},
             {"denoise", toJson(clip.audioSettings.denoise)},
         }},
        {"backgroundRemoval",
         Json{
             {"enabled", clip.backgroundRemoval.enabled},
             {"modelId", clip.backgroundRemoval.modelId},
             {"modelPath", pathToUtf8String(clip.backgroundRemoval.modelPath)},
             {"matteCachePath", pathToUtf8String(clip.backgroundRemoval.matteCachePath)},
             {"matteCacheKey", clip.backgroundRemoval.matteCacheKey},
             {"matteSourceIn", toJson(clip.backgroundRemoval.matteSourceIn)},
             {"matteSourceDuration", toJson(clip.backgroundRemoval.matteSourceDuration)},
             {"sourceFileSizeSnapshot", clip.backgroundRemoval.sourceFileSizeSnapshot},
             {"sourceLastWriteTicksSnapshot", clip.backgroundRemoval.sourceLastWriteTicksSnapshot},
             {"feather", clip.backgroundRemoval.feather},
             {"edgeExpand", clip.backgroundRemoval.edgeExpand},
             {"invert", clip.backgroundRemoval.invert},
         }},
        {"stabilization",
         [&]() {
             Json sampArr = Json::array();
             for (const StabilizationSample& sm : clip.stabilization.samples) {
                 sampArr.push_back(Json{
                     {"sourcePts", toJson(sm.sourcePts)},
                     {"translationNorm", toJson(sm.translationNorm)},
                     {"scale", sm.scale},
                     {"rotationDegrees", sm.rotationDegrees},
                     {"confidence", sm.confidence},
                 });
             }
             return Json{
                 {"enabled", clip.stabilization.enabled},
                 {"smoothness", clip.stabilization.smoothness},
                 {"maxAutoCrop", clip.stabilization.maxAutoCrop},
                 {"edgeMirrorPadding", clip.stabilization.edgeMirrorPadding},
                 {"sourceFileSizeSnapshot", clip.stabilization.sourceFileSizeSnapshot},
                 {"sourceLastWriteTicksSnapshot", clip.stabilization.sourceLastWriteTicksSnapshot},
                 {"samples", std::move(sampArr)},
             };
         }()},
    };
    writeClipVoiceSettings(clip.audioSettings, out["audioSettings"]);
    if (!clip.inputColor.isDefault()) {
        Json ic{
            {"enabled", clip.inputColor.enabled},
            {"exposureEv", clip.inputColor.exposureEv},
        };
        if (clip.inputColor.profileOverride.has_value()) {
            ic["profileOverride"] = std::string(toString(*clip.inputColor.profileOverride));
        }
        out["inputColor"] = std::move(ic);
    }
    if (clip.reframe != ReframeSettings{}) {
        out["reframe"] = toJson(clip.reframe);
    }
    if (clip.cleanup != VideoCleanupSettings{}) {
        out["cleanup"] = toJson(clip.cleanup);
    }
    if (clip.objectRemoval != ObjectRemovalSettings{}) {
        out["objectRemoval"] = toJson(clip.objectRemoval);
    }
    if (clip.beauty != VideoBeautySettings{}) {
        out["beauty"] = toJson(clip.beauty);
    }
    if (clip.relight != VideoRelightSettings{}) {
        out["relight"] = Json{
            {"enabled", clip.relight.enabled},
            {"position", animatableToJson(clip.relight.position)},
            {"strength", animatableToJson(clip.relight.strength)},
            {"color", Json::array({clip.relight.color.r, clip.relight.color.g, clip.relight.color.b, 1.0f})},
            {"size", clip.relight.size},
            {"softness", clip.relight.softness},
            {"ambient", clip.relight.ambient},
            {"subjectBoost", clip.relight.subjectBoost},
        };
    }
    if (clip.follow.has_value()) {
        out["follow"] = Json{{"videoClip", clip.follow->videoClipId.value()},
                             {"size", clip.follow->size},
                             {"rotation", clip.follow->rotation}};
    }
    if (clip.multicam.has_value()) {
        out["multicam"] = Json{{"group", clip.multicam->groupId.value()}, {"angle", clip.multicam->angle}};
    }
    if (clip.animation != ClipAnimationSettings{}) {
        out["animation"] = Json{
            {"in",
             Json{
                 {"type", ClipAnimationEvaluator::toString(clip.animation.inAnimation.type)},
                 {"duration", toJson(clip.animation.inAnimation.duration)},
                 {"intensity", clip.animation.inAnimation.intensity},
             }},
            {"out",
             Json{
                 {"type", ClipAnimationEvaluator::toString(clip.animation.outAnimation.type)},
                 {"duration", toJson(clip.animation.outAnimation.duration)},
                 {"intensity", clip.animation.outAnimation.intensity},
             }},
            {"combo",
             Json{
                 {"type", ClipAnimationEvaluator::toString(clip.animation.comboAnimation.type)},
                 {"cycleDuration", toJson(clip.animation.comboAnimation.cycleDuration)},
                 {"intensity", clip.animation.comboAnimation.intensity},
             }},
        };
    }
    return out;
}

[[nodiscard]] Result<Clip> clipFromJson(const Json& j) {
    Clip clip;
    const auto id = requireString(j, "id", "Clip");
    if (!id) return Err(id.error().code, id.error().message);
    const auto name = requireString(j, "name", "Clip");
    if (!name) return Err(name.error().code, name.error().message);
    const auto en = requireBool(j, "enabled", "Clip");
    if (!en) return Err(en.error().code, en.error().message);
    const auto srcF = requireField(j, "source", "Clip");
    if (!srcF) return Err(srcF.error().code, srcF.error().message);
    const auto tsF = requireField(j, "timelineStart", "Clip");
    if (!tsF) return Err(tsF.error().code, tsF.error().message);
    const auto durF = requireField(j, "duration", "Clip");
    if (!durF) return Err(durF.error().code, durF.error().message);
    const auto sinF = requireField(j, "sourceIn", "Clip");
    if (!sinF) return Err(sinF.error().code, sinF.error().message);
    const auto trF = requireField(j, "timeRemap", "Clip");
    if (!trF) return Err(trF.error().code, trF.error().message);
    const auto xfF = requireField(j, "transform", "Clip");
    if (!xfF) return Err(xfF.error().code, xfF.error().message);
    const auto opF = requireField(j, "opacity", "Clip");
    if (!opF) return Err(opF.error().code, opF.error().message);
    const auto bmStr = requireString(j, "blendMode", "Clip");
    if (!bmStr) return Err(bmStr.error().code, bmStr.error().message);
    const auto cgF = requireField(j, "colorGrade", "Clip");
    if (!cgF) return Err(cgF.error().code, cgF.error().message);
    const auto masksF = requireField(j, "masks", "Clip");
    if (!masksF) return Err(masksF.error().code, masksF.error().message);
    const auto audF = requireField(j, "audioSettings", "Clip");
    if (!audF) return Err(audF.error().code, audF.error().message);

    const auto src = clipSourceFromJson(**srcF);
    if (!src) return Err(src.error().code, src.error().message);
    const auto ts = rationalTimeFromJson(**tsF);
    if (!ts) return Err(ts.error().code, ts.error().message);
    const auto dur = rationalTimeFromJson(**durF);
    if (!dur) return Err(dur.error().code, dur.error().message);
    const auto sin = rationalTimeFromJson(**sinF);
    if (!sin) return Err(sin.error().code, sin.error().message);
    const auto tr = timeRemapFromJson(**trF);
    if (!tr) return Err(tr.error().code, tr.error().message);
    const auto xf = transformFromJson(**xfF);
    if (!xf) return Err(xf.error().code, xf.error().message);
    const auto op = animatableFromJson<float>(**opF);
    if (!op) return Err(op.error().code, op.error().message);
    const auto bm = parseBlendMode(bmStr.value());
    if (!bm) return Err(bm.error().code, bm.error().message);
    const auto cg = colorGradeFromJson(**cgF);
    if (!cg) return Err(cg.error().code, cg.error().message);

    clip.id = ClipId(id.value());
    clip.name = name.value();
    clip.enabled = en.value();
    clip.source = src.value();
    clip.timelineStart = ts.value();
    clip.duration = dur.value();
    clip.sourceIn = sin.value();
    clip.timeRemap = tr.value();
    clip.transform = xf.value();
    clip.opacity = op.value();
    clip.blendMode = bm.value();
    clip.colorGrade = cg.value();

    if (const auto icIt = j.find("inputColor"); icIt != j.end() && !icIt->is_null()) {
        if (!icIt->is_object()) {
            return Err(ErrorCode::ParseError, "Clip.inputColor must be an object");
        }
        ClipInputColorSettings ic;
        if (const auto it = icIt->find("enabled"); it != icIt->end() && !it->is_null()) {
            if (!it->is_boolean()) {
                return Err(ErrorCode::ParseError, "ClipInputColorSettings.enabled must be bool");
            }
            ic.enabled = it->get<bool>();
        }
        if (const auto it = icIt->find("exposureEv"); it != icIt->end() && !it->is_null()) {
            if (!it->is_number()) {
                return Err(ErrorCode::ParseError, "ClipInputColorSettings.exposureEv must be number");
            }
            const float ev = it->get<float>();
            ic.exposureEv = std::isfinite(ev) ? std::clamp(ev, -6.0f, 6.0f) : 0.0f;
        }
        if (const auto it = icIt->find("profileOverride"); it != icIt->end() && !it->is_null()) {
            if (!it->is_string()) {
                return Err(ErrorCode::ParseError,
                           "ClipInputColorSettings.profileOverride must be string");
            }
            const auto parsed = parseInputColorProfile(it->get<std::string>());
            if (!parsed.has_value()) {
                return Err(ErrorCode::ParseError,
                           "Unknown ClipInputColorSettings.profileOverride: " +
                               it->get<std::string>());
            }
            ic.profileOverride = *parsed;
        }
        clip.inputColor = ic;
    }

    if (const auto lgIt = j.find("linkGroupId"); lgIt != j.end() && !lgIt->is_null()) {
        if (!lgIt->is_string()) return Err(ErrorCode::ParseError, "Clip.linkGroupId must be string");
        clip.linkGroupId = LinkGroupId(lgIt->get<std::string>());
    }

    if (!(*masksF)->is_array()) {
        return Err(ErrorCode::ParseError, "Clip masks must be an array");
    }
    for (const Json& mj : **masksF) {
        const auto m = maskFromJson(mj);
        if (!m) return Err(m.error().code, m.error().message);
        clip.masks.push_back(m.value());
    }
    if (const auto fxIt = j.find("effects"); fxIt != j.end() && !fxIt->is_null()) {
        if (!fxIt->is_array()) {
            return Err(ErrorCode::ParseError, "Clip effects must be an array");
        }
        for (const Json& ej : *fxIt) {
            const auto e = effectFromJson(ej);
            if (!e) return Err(e.error().code, e.error().message);
            clip.effects.push_back(e.value());
        }
    }

    const Json& aj = **audF;
    const auto aMuted = requireBool(aj, "muted", "AudioClipSettings");
    if (!aMuted) return Err(aMuted.error().code, aMuted.error().message);
    const auto aGainF = requireField(aj, "gainDb", "AudioClipSettings");
    if (!aGainF) return Err(aGainF.error().code, aGainF.error().message);
    const auto aPanF = requireField(aj, "pan", "AudioClipSettings");
    if (!aPanF) return Err(aPanF.error().code, aPanF.error().message);
    const auto aFiF = requireField(aj, "fadeInDuration", "AudioClipSettings");
    if (!aFiF) return Err(aFiF.error().code, aFiF.error().message);
    const auto aFoF = requireField(aj, "fadeOutDuration", "AudioClipSettings");
    if (!aFoF) return Err(aFoF.error().code, aFoF.error().message);
    const auto aDenF = requireField(aj, "denoise", "AudioClipSettings");
    if (!aDenF) return Err(aDenF.error().code, aDenF.error().message);

    const auto aGain = animatableFromJson<float>(**aGainF);
    if (!aGain) return Err(aGain.error().code, aGain.error().message);
    const auto aPan = animatableFromJson<float>(**aPanF);
    if (!aPan) return Err(aPan.error().code, aPan.error().message);
    const auto aFi = rationalTimeFromJson(**aFiF);
    if (!aFi) return Err(aFi.error().code, aFi.error().message);
    const auto aFo = rationalTimeFromJson(**aFoF);
    if (!aFo) return Err(aFo.error().code, aFo.error().message);
    const auto aDen = noiseReductionFromJson(**aDenF);
    if (!aDen) return Err(aDen.error().code, aDen.error().message);

    clip.audioSettings = AudioClipSettings{
        aMuted.value(),
        aGain.value(),
        aPan.value(),
        aFi.value(),
        aFo.value(),
        aDen.value(),
    };
    if (const auto r = readClipVoiceSettings(aj, clip.audioSettings); !r) {
        return Err(r.error().code, r.error().message);
    }

    if (const auto bgIt = j.find("backgroundRemoval"); bgIt != j.end() && !bgIt->is_null()) {
        if (!bgIt->is_object()) {
            return Err(ErrorCode::ParseError, "Clip.backgroundRemoval must be an object");
        }
        BackgroundRemovalSettings bg;
        if (const auto it = bgIt->find("enabled"); it != bgIt->end() && !it->is_null()) {
            if (!it->is_boolean()) {
                return Err(ErrorCode::ParseError, "BackgroundRemovalSettings.enabled must be bool");
            }
            bg.enabled = it->get<bool>();
        }
        if (const auto it = bgIt->find("modelId"); it != bgIt->end() && !it->is_null()) {
            if (!it->is_string()) {
                return Err(ErrorCode::ParseError,
                           "BackgroundRemovalSettings.modelId must be string");
            }
            bg.modelId = it->get<std::string>();
        }
        if (const auto it = bgIt->find("modelPath"); it != bgIt->end() && !it->is_null()) {
            if (!it->is_string()) {
                return Err(ErrorCode::ParseError,
                           "BackgroundRemovalSettings.modelPath must be string");
            }
            bg.modelPath = utf8StringToPath(it->get<std::string>());
        }
        if (const auto it = bgIt->find("matteCachePath"); it != bgIt->end() && !it->is_null()) {
            if (!it->is_string()) {
                return Err(ErrorCode::ParseError,
                           "BackgroundRemovalSettings.matteCachePath must be string");
            }
            bg.matteCachePath = utf8StringToPath(it->get<std::string>());
        }
        if (const auto it = bgIt->find("matteCacheKey"); it != bgIt->end() && !it->is_null()) {
            if (!it->is_string()) {
                return Err(ErrorCode::ParseError,
                           "BackgroundRemovalSettings.matteCacheKey must be string");
            }
            bg.matteCacheKey = it->get<std::string>();
        }
        if (const auto it = bgIt->find("matteSourceIn"); it != bgIt->end() && !it->is_null()) {
            const auto rt = rationalTimeFromJson(*it);
            if (!rt) return Err(rt.error().code, rt.error().message);
            bg.matteSourceIn = rt.value();
        }
        if (const auto it = bgIt->find("matteSourceDuration");
            it != bgIt->end() && !it->is_null()) {
            const auto rt = rationalTimeFromJson(*it);
            if (!rt) return Err(rt.error().code, rt.error().message);
            bg.matteSourceDuration = rt.value();
        }
        if (const auto it = bgIt->find("sourceFileSizeSnapshot");
            it != bgIt->end() && it->is_number_unsigned()) {
            bg.sourceFileSizeSnapshot = it->get<std::uint64_t>();
        } else if (const auto itS = bgIt->find("sourceFileSizeSnapshot");
                   itS != bgIt->end() && itS->is_number_integer()) {
            bg.sourceFileSizeSnapshot =
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, itS->get<std::int64_t>()));
        }
        if (const auto it = bgIt->find("sourceLastWriteTicksSnapshot");
            it != bgIt->end() && it->is_number_integer()) {
            bg.sourceLastWriteTicksSnapshot = it->get<std::int64_t>();
        }
        if (const auto it = bgIt->find("feather"); it != bgIt->end() && it->is_number()) {
            bg.feather = std::clamp(it->get<float>(), 0.0f, 1.0f);
        }
        if (const auto it = bgIt->find("edgeExpand"); it != bgIt->end() && it->is_number()) {
            bg.edgeExpand = std::clamp(it->get<float>(), -1.0f, 1.0f);
        }
        if (const auto it = bgIt->find("invert"); it != bgIt->end() && it->is_boolean()) {
            bg.invert = it->get<bool>();
        }
        clip.backgroundRemoval = std::move(bg);
    }

    if (const auto stIt = j.find("stabilization"); stIt != j.end() && !stIt->is_null()) {
        if (!stIt->is_object()) {
            return Err(ErrorCode::ParseError, "Clip.stabilization must be an object");
        }
        StabilizationSettings stab;
        if (const auto it = stIt->find("enabled"); it != stIt->end() && it->is_boolean()) {
            stab.enabled = it->get<bool>();
        }
        if (const auto it = stIt->find("smoothness"); it != stIt->end() && it->is_number()) {
            stab.smoothness = std::clamp(it->get<float>(), 0.0f, 1.0f);
        }
        if (const auto it = stIt->find("maxAutoCrop"); it != stIt->end() && it->is_number()) {
            stab.maxAutoCrop = std::clamp(it->get<float>(), 0.0f, 0.35f);
        }
        if (const auto it = stIt->find("edgeMirrorPadding");
            it != stIt->end() && it->is_boolean()) {
            stab.edgeMirrorPadding = it->get<bool>();
        }
        if (const auto it = stIt->find("sourceFileSizeSnapshot");
            it != stIt->end() && it->is_number_unsigned()) {
            stab.sourceFileSizeSnapshot = it->get<std::uint64_t>();
        } else if (const auto itS = stIt->find("sourceFileSizeSnapshot");
                   itS != stIt->end() && itS->is_number_integer()) {
            stab.sourceFileSizeSnapshot =
                static_cast<std::uint64_t>(std::max<std::int64_t>(0, itS->get<std::int64_t>()));
        }
        if (const auto it = stIt->find("sourceLastWriteTicksSnapshot");
            it != stIt->end() && it->is_number_integer()) {
            stab.sourceLastWriteTicksSnapshot = it->get<std::int64_t>();
        }
        if (const auto sArrIt = stIt->find("samples");
            sArrIt != stIt->end() && !sArrIt->is_null()) {
            if (!sArrIt->is_array()) {
                return Err(ErrorCode::ParseError, "StabilizationSettings.samples must be array");
            }
            stab.samples.reserve(sArrIt->size());
            for (const Json& sj : *sArrIt) {
                const auto ptsF = requireField(sj, "sourcePts", "StabilizationSample");
                if (!ptsF) return Err(ptsF.error().code, ptsF.error().message);
                const auto trF2 = requireField(sj, "translationNorm", "StabilizationSample");
                if (!trF2) return Err(trF2.error().code, trF2.error().message);
                const auto scN = requireNumber(sj, "scale", "StabilizationSample");
                if (!scN) return Err(scN.error().code, scN.error().message);
                const auto rotN = requireNumber(sj, "rotationDegrees", "StabilizationSample");
                if (!rotN) return Err(rotN.error().code, rotN.error().message);

                const auto pts = rationalTimeFromJson(**ptsF);
                if (!pts) return Err(pts.error().code, pts.error().message);
                const auto trVec = vec2FromJson(**trF2);
                if (!trVec) return Err(trVec.error().code, trVec.error().message);

                float conf = 1.0f;
                if (const auto cfIt = sj.find("confidence");
                    cfIt != sj.end() && cfIt->is_number()) {
                    conf = std::clamp(cfIt->get<float>(), 0.0f, 1.0f);
                }
                stab.samples.push_back(StabilizationSample{
                    pts.value(),
                    trVec.value(),
                    static_cast<float>(scN.value()),
                    static_cast<float>(rotN.value()),
                    conf,
                });
            }
        }
        clip.stabilization = std::move(stab);
    }

    if (const auto animIt = j.find("animation"); animIt != j.end() && !animIt->is_null()) {
        if (!animIt->is_object()) {
            return Err(ErrorCode::ParseError, "Clip.animation must be an object");
        }
        ClipAnimationSettings anim;
        auto parseInOutSlot = [&](const char* key, ClipInOutAnimation& outSlot) -> Result<void> {
            const auto sIt = animIt->find(key);
            if (sIt == animIt->end() || sIt->is_null()) {
                return {};
            }
            if (!sIt->is_object()) {
                return Err(ErrorCode::ParseError,
                           std::string("Clip.animation.") + key + " must be object");
            }
            if (const auto tIt = sIt->find("type"); tIt != sIt->end() && tIt->is_string()) {
                const auto parsed =
                    ClipAnimationEvaluator::parseInOutType(tIt->get<std::string>());
                if (!parsed) {
                    return Err(ErrorCode::ParseError,
                               "Unknown ClipInOutAnimationType: " + tIt->get<std::string>());
                }
                outSlot.type = *parsed;
            }
            if (const auto dIt = sIt->find("duration"); dIt != sIt->end() && !dIt->is_null()) {
                const auto rt = rationalTimeFromJson(*dIt);
                if (!rt) return Err(rt.error().code, rt.error().message);
                outSlot.duration = rt.value();
            }
            if (const auto iIt = sIt->find("intensity"); iIt != sIt->end() && iIt->is_number()) {
                outSlot.intensity = std::clamp(iIt->get<float>(), 0.0f, 1.0f);
            }
            return {};
        };

        if (const auto rIn = parseInOutSlot("in", anim.inAnimation); !rIn) {
            return Err(rIn.error().code, rIn.error().message);
        }
        if (const auto rOut = parseInOutSlot("out", anim.outAnimation); !rOut) {
            return Err(rOut.error().code, rOut.error().message);
        }
        if (const auto cIt = animIt->find("combo"); cIt != animIt->end() && !cIt->is_null()) {
            if (!cIt->is_object()) {
                return Err(ErrorCode::ParseError, "Clip.animation.combo must be object");
            }
            if (const auto tIt = cIt->find("type"); tIt != cIt->end() && tIt->is_string()) {
                const auto parsed =
                    ClipAnimationEvaluator::parseComboType(tIt->get<std::string>());
                if (!parsed) {
                    return Err(ErrorCode::ParseError,
                               "Unknown ClipComboAnimationType: " + tIt->get<std::string>());
                }
                anim.comboAnimation.type = *parsed;
            }
            if (const auto dIt = cIt->find("cycleDuration");
                dIt != cIt->end() && !dIt->is_null()) {
                const auto rt = rationalTimeFromJson(*dIt);
                if (!rt) return Err(rt.error().code, rt.error().message);
                anim.comboAnimation.cycleDuration = rt.value();
            }
            if (const auto iIt = cIt->find("intensity"); iIt != cIt->end() && iIt->is_number()) {
                anim.comboAnimation.intensity = std::clamp(iIt->get<float>(), 0.0f, 1.0f);
            }
        }
        clip.animation = std::move(anim);
    }
    if (const auto read = readReframe(j, clip.reframe); !read) return Err(read.error().code, read.error().message);
    if (const auto read = readCleanup(j, clip.cleanup); !read) return Err(read.error().code, read.error().message);
    if (const auto read = readObjectRemoval(j, clip.objectRemoval); !read) {
        return Err(read.error().code, read.error().message);
    }
    if (const auto read = readVideoBeauty(j, clip.beauty); !read) {
        return Err(read.error().code, read.error().message);
    }
    if (const auto rlIt = j.find("relight"); rlIt != j.end() && !rlIt->is_null()) {
        if (!rlIt->is_object()) {
            return Err(ErrorCode::ParseError, "Clip.relight must be an object");
        }
        const auto readRl = OptionalFieldReader(j, "relight", "Clip.")
                                .boolean("enabled", clip.relight.enabled)
                                .number("size", 0.05f, 2.0f, clip.relight.size)
                                .number("softness", 0.0f, 1.0f, clip.relight.softness)
                                .number("ambient", 0.0f, 1.5f, clip.relight.ambient)
                                .number("subjectBoost", 0.0f, 1.0f, clip.relight.subjectBoost)
                                .result();
        if (!readRl) return Err(readRl.error().code, readRl.error().message);
        if (const auto pIt = rlIt->find("position"); pIt != rlIt->end() && pIt->is_object()) {
            auto pRes = animatableFromJson<Vec2>(*pIt);
            if (!pRes) return Err(pRes.error().code, pRes.error().message);
            clip.relight.position = std::move(pRes.value());
        }
        if (const auto sIt = rlIt->find("strength"); sIt != rlIt->end() && sIt->is_object()) {
            auto sRes = animatableFromJson<float>(*sIt);
            if (!sRes) return Err(sRes.error().code, sRes.error().message);
            clip.relight.strength = std::move(sRes.value());
        }
        if (const auto cIt = rlIt->find("color");
            cIt != rlIt->end() && cIt->is_array() && cIt->size() >= 3 &&
            std::all_of(cIt->begin(), cIt->end(), [](const Json& v) { return v.is_number(); })) {
            clip.relight.color.r = (*cIt)[0].get<float>();
            clip.relight.color.g = (*cIt)[1].get<float>();
            clip.relight.color.b = (*cIt)[2].get<float>();
            clip.relight.color.a = 1.0f;
        }
        sanitizeVideoRelightSettings(clip.relight);
    }
    if (const auto it = j.find("follow"); it != j.end() && !it->is_null()) {
        const auto video = requireString(*it, "videoClip", "Clip.follow");
        if (!video) return Err(video.error().code, video.error().message);
        ObjectFollow follow{ClipId(video.value())};
        if (const auto read = OptionalFieldReader(j, "follow", "Clip.")
                                  .boolean("size", follow.size)
                                  .boolean("rotation", follow.rotation)
                                  .result();
            !read) {
            return Err(read.error().code, read.error().message);
        }
        clip.follow = std::move(follow);
    }
    if (const auto it = j.find("multicam"); it != j.end() && !it->is_null()) {
        const auto group = requireString(*it, "group", "Clip.multicam");
        if (!group) return Err(group.error().code, group.error().message);
        const auto angle = requireInt64(*it, "angle", "Clip.multicam");
        if (!angle) return Err(angle.error().code, angle.error().message);
        if (angle.value() < 0 || angle.value() >= static_cast<std::int64_t>(MulticamGroup::kMaxAngles)) {
            return Err(ErrorCode::ParseError, "Clip.multicam.angle is out of range");
        }
        clip.multicam = MulticamClipRef{MulticamId(group.value()), static_cast<std::uint32_t>(angle.value())};
    }

    return clip;
}

[[nodiscard]] Json toJson(const Transition& tr) {
    return Json{
        {"id", tr.id.value()},
        {"fromClipId", tr.fromClipId.value()},
        {"toClipId", tr.toClipId.value()},
        {"alignment", toString(tr.alignment)},
        {"duration", toJson(tr.duration)},
        {"shaderId", tr.shaderId},
        {"parameters", paramMapToJson(tr.parameters)},
    };
}

[[nodiscard]] Result<Transition> transitionFromJson(const Json& j) {
    Transition tr;
    const auto id = requireString(j, "id", "Transition");
    if (!id) return Err(id.error().code, id.error().message);
    const auto fromId = requireString(j, "fromClipId", "Transition");
    if (!fromId) return Err(fromId.error().code, fromId.error().message);
    const auto toId = requireString(j, "toClipId", "Transition");
    if (!toId) return Err(toId.error().code, toId.error().message);
    const auto alignStr = requireString(j, "alignment", "Transition");
    if (!alignStr) return Err(alignStr.error().code, alignStr.error().message);
    const auto align = parseCutAlignment(alignStr.value());
    if (!align) return Err(align.error().code, align.error().message);
    const auto durF = requireField(j, "duration", "Transition");
    if (!durF) return Err(durF.error().code, durF.error().message);
    const auto dur = rationalTimeFromJson(**durF);
    if (!dur) return Err(dur.error().code, dur.error().message);
    const auto sh = requireString(j, "shaderId", "Transition");
    if (!sh) return Err(sh.error().code, sh.error().message);
    const auto paramsF = requireField(j, "parameters", "Transition");
    if (!paramsF) return Err(paramsF.error().code, paramsF.error().message);
    const auto params = paramMapFromJson(**paramsF);
    if (!params) return Err(params.error().code, params.error().message);

    tr.id = TransitionId(id.value());
    tr.fromClipId = ClipId(fromId.value());
    tr.toClipId = ClipId(toId.value());
    tr.alignment = align.value();
    tr.duration = dur.value();
    tr.shaderId = sh.value();
    tr.parameters = params.value();
    return tr;
}

constexpr std::pair<ImageBackgroundMode, std::string_view> kImageBackgroundNames[] = {
    {ImageBackgroundMode::Keep, "keep"},
    {ImageBackgroundMode::Transparent, "transparent"},
    {ImageBackgroundMode::Color, "color"},
    {ImageBackgroundMode::Gradient, "gradient"},
    {ImageBackgroundMode::Blur, "blur"},
    {ImageBackgroundMode::Picture, "picture"},
};
constexpr std::pair<CutoutSubject, std::string_view> kCutoutSubjectNames[] = {
    {CutoutSubject::Main, "main"},
    {CutoutSubject::Face, "face"},
};

template <typename E, std::size_t N>
[[nodiscard]] std::string nameOf(const std::pair<E, std::string_view> (&names)[N], E value) {
    for (const auto& [v, text] : names) {
        if (v == value) {
            return std::string(text);
        }
    }
    return std::string(names[0].second);
}

[[nodiscard]] Json toJson(const std::vector<ImageStroke>& strokes) {
    Json out = Json::array();
    for (const ImageStroke& s : strokes) {
        Json points = Json::array();
        for (const Vec2& p : s.points) {
            points.push_back(p.x);
            points.push_back(p.y);
        }
        out.push_back(Json{{"radius", s.radius}, {"points", std::move(points)}});
    }
    return out;
}

// A missing list leaves `out` empty.
[[nodiscard]] Result<void> readStrokes(const Json& parent, const char* key, std::vector<ImageStroke>& out) {
    const auto it = parent.find(key);
    if (it == parent.end() || it->is_null()) {
        return Result<void>::ok();
    }
    const std::string context = std::string("ImageEdit.") + key;
    if (!it->is_array() || it->size() > ImageEdit::kMaxStrokes) {
        return Err(ErrorCode::ParseError, context + " must be a list of strokes");
    }
    for (const Json& j : *it) {
        const auto radius = requireNumber(j, "radius", context.c_str());
        if (!radius) return Err(radius.error().code, radius.error().message);
        const auto points = requireField(j, "points", context.c_str());
        if (!points) return Err(points.error().code, points.error().message);
        const Json& list = **points;
        if (!list.is_array() || list.size() % 2 != 0 || list.size() > 2 * ImageStroke::kMaxPoints ||
            !std::all_of(list.begin(), list.end(), [](const Json& v) { return v.is_number(); })) {
            return Err(ErrorCode::ParseError, context + ".points must hold pairs of numbers");
        }
        ImageStroke s;
        s.radius = static_cast<float>(radius.value());
        for (std::size_t i = 0; i < list.size(); i += 2) {
            s.points.push_back(Vec2{list[i].get<float>(), list[i + 1].get<float>()});
        }
        out.push_back(std::move(s));
    }
    return Result<void>::ok();
}

// Only what differs from an untouched picture is written.
[[nodiscard]] Json toJson(const ImageEdit& e) {
    const ImageEdit plain;
    Json out{{"source", e.sourceAssetId.value()}};
    if (!e.removeStrokes.empty()) out["removeStrokes"] = toJson(e.removeStrokes);
    if (e.removeText) out["removeText"] = true;
    if (e.enhance != plain.enhance) {
        out["enhance"] = Json{{"autoTone", e.enhance.autoTone},
                              {"denoise", e.enhance.denoise},
                              {"detail", e.enhance.detail},
                              {"lowLight", e.enhance.lowLight}};
    }
    if (e.face != plain.face) {
        out["face"] = Json{{"smooth", e.face.smooth},
                           {"evenTone", e.face.evenTone},
                           {"brighten", e.face.brighten},
                           {"whitenTeeth", e.face.whitenTeeth},
                           {"brightenEyes", e.face.brightenEyes},
                           {"enlargeEyes", e.face.enlargeEyes},
                           {"slimFace", e.face.slimFace}};
    }
    if (e.body != plain.body) {
        out["body"] = Json{{"slim", e.body.slim},
                           {"waist", e.body.waist},
                           {"legs", e.body.legs},
                           {"shoulders", e.body.shoulders}};
    }
    if (e.upscale != 1) out["upscale"] = e.upscale;
    if (e.resizeWidth != 0) out["resizeWidth"] = e.resizeWidth;
    if (e.resizeHeight != 0) out["resizeHeight"] = e.resizeHeight;
    if (e.background != plain.background) {
        const ImageBackground& b = e.background;
        Json bg{{"mode", nameOf(kImageBackgroundNames, b.mode)},
                {"subject", nameOf(kCutoutSubjectNames, b.subject)},
                {"color", toJson(b.color)},
                {"color2", toJson(b.color2)},
                {"blur", b.blur},
                {"feather", b.feather}};
        if (!b.picture.empty()) bg["picture"] = pathToUtf8String(b.picture);
        if (!b.keepStrokes.empty()) bg["keepStrokes"] = toJson(b.keepStrokes);
        if (!b.dropStrokes.empty()) bg["dropStrokes"] = toJson(b.dropStrokes);
        out["background"] = std::move(bg);
    }
    return out;
}

[[nodiscard]] Result<ImageEdit> readImageEdit(const Json& j) {
    if (!j.is_object()) {
        return Err(ErrorCode::ParseError, "MediaAsset.imageEdit must be an object");
    }
    ImageEdit e;
    const auto source = requireString(j, "source", "ImageEdit");
    if (!source) return Err(source.error().code, source.error().message);
    e.sourceAssetId = AssetId(source.value());

    float upscale = 1.0f;
    float width = 0.0f;
    float height = 0.0f;
    std::string picture;
    const Json self{{"edit", j}};
    for (const Result<void>& part : {
             OptionalFieldReader(self, "edit", "ImageEdit.")
                 .boolean("removeText", e.removeText)
                 .number("upscale", 1.0f, 4.0f, upscale)
                 .number("resizeWidth", 0.0f, static_cast<float>(ImageEdit::kMaxSide), width)
                 .number("resizeHeight", 0.0f, static_cast<float>(ImageEdit::kMaxSide), height)
                 .result(),
             OptionalFieldReader(j, "enhance", "ImageEdit.")
                 .number("autoTone", 0.0f, 1.0f, e.enhance.autoTone)
                 .number("denoise", 0.0f, 1.0f, e.enhance.denoise)
                 .number("detail", 0.0f, 1.0f, e.enhance.detail)
                 .number("lowLight", 0.0f, 1.0f, e.enhance.lowLight)
                 .result(),
             OptionalFieldReader(j, "face", "ImageEdit.")
                 .number("smooth", 0.0f, 1.0f, e.face.smooth)
                 .number("evenTone", 0.0f, 1.0f, e.face.evenTone)
                 .number("brighten", 0.0f, 1.0f, e.face.brighten)
                 .number("whitenTeeth", 0.0f, 1.0f, e.face.whitenTeeth)
                 .number("brightenEyes", 0.0f, 1.0f, e.face.brightenEyes)
                 .number("enlargeEyes", 0.0f, 1.0f, e.face.enlargeEyes)
                 .number("slimFace", 0.0f, 1.0f, e.face.slimFace)
                 .result(),
             OptionalFieldReader(j, "body", "ImageEdit.")
                 .number("slim", -1.0f, 1.0f, e.body.slim)
                 .number("waist", -1.0f, 1.0f, e.body.waist)
                 .number("legs", -1.0f, 1.0f, e.body.legs)
                 .number("shoulders", -1.0f, 1.0f, e.body.shoulders)
                 .result(),
             OptionalFieldReader(j, "background", "ImageEdit.")
                 .name("mode", kImageBackgroundNames, e.background.mode)
                 .name("subject", kCutoutSubjectNames, e.background.subject)
                 .color("color", e.background.color)
                 .color("color2", e.background.color2)
                 .number("blur", 0.0f, 1.0f, e.background.blur)
                 .number("feather", 0.0f, 1.0f, e.background.feather)
                 .text("picture", picture)
                 .result(),
             readStrokes(j, "removeStrokes", e.removeStrokes),
         }) {
        if (!part) return Err(part.error().code, part.error().message);
    }
    if (const auto bg = j.find("background"); bg != j.end() && bg->is_object()) {
        const auto keep = readStrokes(*bg, "keepStrokes", e.background.keepStrokes);
        if (!keep) return Err(keep.error().code, keep.error().message);
        const auto drop = readStrokes(*bg, "dropStrokes", e.background.dropStrokes);
        if (!drop) return Err(drop.error().code, drop.error().message);
    }
    e.upscale = static_cast<std::uint32_t>(std::lround(upscale));
    e.resizeWidth = static_cast<std::uint32_t>(std::lround(width));
    e.resizeHeight = static_cast<std::uint32_t>(std::lround(height));
    e.background.picture = utf8StringToPath(picture);
    clampImageEdit(e);
    return e;
}

[[nodiscard]] Json toJson(const MediaAsset& asset) {
    Json out{
        {"id", asset.id.value()},
        {"name", asset.name},
        {"filePath", pathToUtf8String(asset.filePath)},
        {"kind", toString(asset.kind)},
        {"duration", toJson(asset.duration)},
        {"video", nullptr},
        {"audio", nullptr},
        {"proxy",
         Json{
             {"proxyPath", pathToUtf8String(asset.proxy.proxyPath)},
             {"status", toString(asset.proxy.status)},
             {"width", asset.proxy.width},
             {"height", asset.proxy.height},
         }},
    };
    if (asset.video.has_value()) {
        Json vj{
            {"width", asset.video->width},
            {"height", asset.video->height},
            {"nominalFps", toJson(asset.video->nominalFps)},
            {"isVfr", asset.video->isVfr},
            {"pixelFormat", asset.video->pixelFormat},
            {"codecName", asset.video->codecName},
            {"colorSpace", toJson(asset.video->colorSpace)},
            {"rotationDegrees", asset.video->rotationDegrees},
        };
        if (asset.video->detectedColorProfile != InputColorProfile::Rec709) {
            vj["detectedColorProfile"] = std::string(toString(asset.video->detectedColorProfile));
        }
        out["video"] = std::move(vj);
    }
    if (asset.inputColorProfile != InputColorProfile::Auto) {
        out["inputColorProfile"] = std::string(toString(asset.inputColorProfile));
    }
    if (asset.audio.has_value()) {
        out["audio"] = Json{
            {"sampleRate", asset.audio->sampleRate},
            {"channels", asset.audio->channels},
            {"codecName", asset.audio->codecName},
        };
    }
    if (asset.beats.has_value()) {
        out["beats"] = Json{{"bpm", asset.beats->bpm}, {"samples", asset.beats->beatSamples}};
    }
    if (!asset.folderId.empty()) {
        out["folderId"] = asset.folderId.value();
    }
    if (!asset.licenseNote.empty()) {
        out["licenseNote"] = asset.licenseNote;
    }
    if (asset.markIn.has_value()) {
        out["markIn"] = toJson(*asset.markIn);
    }
    if (asset.markOut.has_value()) {
        out["markOut"] = toJson(*asset.markOut);
    }
    if (asset.imageEdit.has_value()) {
        out["imageEdit"] = toJson(*asset.imageEdit);
    }
    return out;
}

[[nodiscard]] Result<BeatGrid> beatGridFromJson(const Json& j) {
    const auto bpm = requireNumber(j, "bpm", "BeatGrid");
    if (!bpm) return Err(bpm.error().code, bpm.error().message);
    const auto samples = requireField(j, "samples", "BeatGrid");
    if (!samples) return Err(samples.error().code, samples.error().message);
    if (!(*samples)->is_array() || (*samples)->size() > BeatGrid::kMaxBeats) {
        return Err(ErrorCode::ParseError, "BeatGrid.samples must be an array of beat positions");
    }
    BeatGrid grid;
    grid.bpm = std::isfinite(bpm.value()) ? std::clamp(bpm.value(), 0.0, 400.0) : 0.0;
    grid.beatSamples.reserve((*samples)->size());
    for (const Json& s : **samples) {
        if (!s.is_number_integer() || s.get<std::int64_t>() < 0) {
            return Err(ErrorCode::ParseError, "BeatGrid.samples must hold positions of 0 or more");
        }
        grid.beatSamples.push_back(s.get<std::int64_t>());
    }
    std::sort(grid.beatSamples.begin(), grid.beatSamples.end());
    grid.beatSamples.erase(std::unique(grid.beatSamples.begin(), grid.beatSamples.end()),
                           grid.beatSamples.end());
    return grid;
}

[[nodiscard]] Result<MediaAsset> mediaAssetFromJson(const Json& j) {
    MediaAsset asset;
    const auto id = requireString(j, "id", "MediaAsset");
    if (!id) return Err(id.error().code, id.error().message);
    const auto name = requireString(j, "name", "MediaAsset");
    if (!name) return Err(name.error().code, name.error().message);
    const auto fp = requireString(j, "filePath", "MediaAsset");
    if (!fp) return Err(fp.error().code, fp.error().message);
    const auto kindStr = requireString(j, "kind", "MediaAsset");
    if (!kindStr) return Err(kindStr.error().code, kindStr.error().message);
    const auto kind = parseMediaKind(kindStr.value());
    if (!kind) return Err(kind.error().code, kind.error().message);
    const auto durF = requireField(j, "duration", "MediaAsset");
    if (!durF) return Err(durF.error().code, durF.error().message);
    const auto dur = rationalTimeFromJson(**durF);
    if (!dur) return Err(dur.error().code, dur.error().message);
    const auto proxyF = requireField(j, "proxy", "MediaAsset");
    if (!proxyF) return Err(proxyF.error().code, proxyF.error().message);

    asset.id = AssetId(id.value());
    asset.name = name.value();
    asset.filePath = utf8StringToPath(fp.value());
    asset.kind = kind.value();
    asset.duration = dur.value();

    if (const auto vIt = j.find("video"); vIt != j.end() && !vIt->is_null()) {
        const auto w = requireInt64(*vIt, "width", "VideoStreamInfo");
        if (!w) return Err(w.error().code, w.error().message);
        const auto h = requireInt64(*vIt, "height", "VideoStreamInfo");
        if (!h) return Err(h.error().code, h.error().message);
        const auto fpsF = requireField(*vIt, "nominalFps", "VideoStreamInfo");
        if (!fpsF) return Err(fpsF.error().code, fpsF.error().message);
        const auto fps = rationalFromJson(**fpsF);
        if (!fps) return Err(fps.error().code, fps.error().message);
        const auto vfr = requireBool(*vIt, "isVfr", "VideoStreamInfo");
        if (!vfr) return Err(vfr.error().code, vfr.error().message);
        const auto pix = requireString(*vIt, "pixelFormat", "VideoStreamInfo");
        if (!pix) return Err(pix.error().code, pix.error().message);
        const auto cod = requireString(*vIt, "codecName", "VideoStreamInfo");
        if (!cod) return Err(cod.error().code, cod.error().message);
        const auto csF = requireField(*vIt, "colorSpace", "VideoStreamInfo");
        if (!csF) return Err(csF.error().code, csF.error().message);
        const auto cs = colorSpaceFromJson(**csF);
        if (!cs) return Err(cs.error().code, cs.error().message);

        int rotDeg = 0;
        if (const auto rotIt = vIt->find("rotationDegrees"); rotIt != vIt->end()) {
            if (!rotIt->is_number_integer()) {
                return Err(ErrorCode::ParseError, "VideoStreamInfo.rotationDegrees must be integer");
            }
            rotDeg = rotIt->get<int>();
        }

        InputColorProfile detectedProfile = InputColorProfile::Rec709;
        if (const auto detIt = vIt->find("detectedColorProfile");
            detIt != vIt->end() && !detIt->is_null()) {
            if (!detIt->is_string()) {
                return Err(ErrorCode::ParseError,
                           "VideoStreamInfo.detectedColorProfile must be string");
            }
            const auto parsed = parseInputColorProfile(detIt->get<std::string>());
            if (!parsed.has_value()) {
                return Err(ErrorCode::ParseError,
                           "Unknown VideoStreamInfo.detectedColorProfile: " +
                               detIt->get<std::string>());
            }
            detectedProfile = *parsed;
        }

        asset.video = VideoStreamInfo{
            static_cast<std::uint32_t>(w.value()),
            static_cast<std::uint32_t>(h.value()),
            fps.value(),
            vfr.value(),
            pix.value(),
            cod.value(),
            cs.value(),
            rotDeg,
            detectedProfile,
        };
    }

    if (const auto icpIt = j.find("inputColorProfile"); icpIt != j.end() && !icpIt->is_null()) {
        if (!icpIt->is_string()) {
            return Err(ErrorCode::ParseError, "MediaAsset.inputColorProfile must be string");
        }
        const auto parsed = parseInputColorProfile(icpIt->get<std::string>());
        if (!parsed.has_value()) {
            return Err(ErrorCode::ParseError,
                       "Unknown MediaAsset.inputColorProfile: " + icpIt->get<std::string>());
        }
        asset.inputColorProfile = *parsed;
    }

    if (const auto aIt = j.find("audio"); aIt != j.end() && !aIt->is_null()) {
        const auto sr = requireInt64(*aIt, "sampleRate", "AudioStreamInfo");
        if (!sr) return Err(sr.error().code, sr.error().message);
        const auto ch = requireInt64(*aIt, "channels", "AudioStreamInfo");
        if (!ch) return Err(ch.error().code, ch.error().message);
        const auto cod = requireString(*aIt, "codecName", "AudioStreamInfo");
        if (!cod) return Err(cod.error().code, cod.error().message);

        asset.audio = AudioStreamInfo{
            static_cast<std::uint32_t>(sr.value()),
            static_cast<std::uint32_t>(ch.value()),
            cod.value(),
        };
    }

    const Json& pj = **proxyF;
    const auto pp = requireString(pj, "proxyPath", "ProxyInfo");
    if (!pp) return Err(pp.error().code, pp.error().message);
    const auto psStr = requireString(pj, "status", "ProxyInfo");
    if (!psStr) return Err(psStr.error().code, psStr.error().message);
    const auto ps = parseProxyStatus(psStr.value());
    if (!ps) return Err(ps.error().code, ps.error().message);
    const auto pw = requireInt64(pj, "width", "ProxyInfo");
    if (!pw) return Err(pw.error().code, pw.error().message);
    const auto ph = requireInt64(pj, "height", "ProxyInfo");
    if (!ph) return Err(ph.error().code, ph.error().message);
    asset.proxy = ProxyInfo{
        utf8StringToPath(pp.value()),
        ps.value(),
        static_cast<std::uint32_t>(pw.value()),
        static_cast<std::uint32_t>(ph.value()),
    };
    if (const auto it = j.find("beats"); it != j.end() && !it->is_null()) {
        const auto beats = beatGridFromJson(*it);
        if (!beats) return Err(beats.error().code, beats.error().message);
        asset.beats = beats.value();
    }
    if (const auto it = j.find("folderId"); it != j.end() && it->is_string()) {
        asset.folderId = MediaFolderId(it->get<std::string>());
    }
    if (const auto it = j.find("licenseNote"); it != j.end() && !it->is_null()) {
        if (!it->is_string()) {
            return Err(ErrorCode::ParseError, "MediaAsset.licenseNote must be a string");
        }
        asset.licenseNote = it->get<std::string>();
    }
    for (const auto& [key, mark] : {std::pair{"markIn", &asset.markIn}, std::pair{"markOut", &asset.markOut}}) {
        if (const auto it = j.find(key); it != j.end() && !it->is_null()) {
            const auto time = rationalTimeFromJson(*it);
            if (!time) return Err(time.error().code, time.error().message);
            *mark = time.value();
        }
    }
    if (const auto it = j.find("imageEdit"); it != j.end() && !it->is_null()) {
        const auto edit = readImageEdit(*it);
        if (!edit) return Err(edit.error().code, edit.error().message);
        asset.imageEdit = edit.value();
    }
    return asset;
}

[[nodiscard]] Json toJson(const Track& track) {
    Json clips = Json::array();
    for (const Clip& c : track.clips) {
        clips.push_back(toJson(c));
    }
    Json transitions = Json::array();
    for (const Transition& t : track.transitions) {
        transitions.push_back(toJson(t));
    }
    Json captions = Json::array();
    for (const CaptionSegment& seg : track.captionCues) {
        captions.push_back(toJson(seg));
    }
    return Json{
        {"id", track.id.value()},
        {"name", track.name},
        {"type", toString(track.type)},
        {"muted", track.muted},
        {"solo", track.solo},
        {"locked", track.locked},
        {"syncLock", track.syncLock},
        {"magnetic", track.magnetic},
        {"visible", track.visible},
        {"blendMode", toString(track.blendMode)},
        {"opacity", animatableToJson(track.opacity)},
        {"channelStrip", toJson(track.channelStrip)},
        {"clips", std::move(clips)},
        {"transitions", std::move(transitions)},
        {"captionCues", std::move(captions)},
    };
}

[[nodiscard]] Result<Track> trackFromJson(const Json& j) {
    Track track;
    const auto id = requireString(j, "id", "Track");
    if (!id) return Err(id.error().code, id.error().message);
    const auto name = requireString(j, "name", "Track");
    if (!name) return Err(name.error().code, name.error().message);
    const auto typeStr = requireString(j, "type", "Track");
    if (!typeStr) return Err(typeStr.error().code, typeStr.error().message);
    const auto tt = parseTrackType(typeStr.value());
    if (!tt) return Err(tt.error().code, tt.error().message);
    const auto muted = requireBool(j, "muted", "Track");
    if (!muted) return Err(muted.error().code, muted.error().message);
    const auto solo = requireBool(j, "solo", "Track");
    if (!solo) return Err(solo.error().code, solo.error().message);
    const auto locked = requireBool(j, "locked", "Track");
    if (!locked) return Err(locked.error().code, locked.error().message);
    const auto syncLock = requireBool(j, "syncLock", "Track");
    if (!syncLock) return Err(syncLock.error().code, syncLock.error().message);
    const auto visible = requireBool(j, "visible", "Track");
    if (!visible) return Err(visible.error().code, visible.error().message);
    const auto bmStr = requireString(j, "blendMode", "Track");
    if (!bmStr) return Err(bmStr.error().code, bmStr.error().message);
    const auto bm = parseBlendMode(bmStr.value());
    if (!bm) return Err(bm.error().code, bm.error().message);
    const auto opF = requireField(j, "opacity", "Track");
    if (!opF) return Err(opF.error().code, opF.error().message);
    const auto op = animatableFromJson<float>(**opF);
    if (!op) return Err(op.error().code, op.error().message);
    const auto csF = requireField(j, "channelStrip", "Track");
    if (!csF) return Err(csF.error().code, csF.error().message);
    const auto cs = channelStripFromJson(**csF);
    if (!cs) return Err(cs.error().code, cs.error().message);
    const auto clipsF = requireField(j, "clips", "Track");
    if (!clipsF) return Err(clipsF.error().code, clipsF.error().message);
    const auto capsF = requireField(j, "captionCues", "Track");
    if (!capsF) return Err(capsF.error().code, capsF.error().message);

    if (!(*clipsF)->is_array() || !(*capsF)->is_array()) {
        return Err(ErrorCode::ParseError, "Track clips/captionCues must be arrays");
    }

    track.id = TrackId(id.value());
    track.name = name.value();
    track.type = tt.value();
    track.muted = muted.value();
    track.solo = solo.value();
    track.locked = locked.value();
    track.syncLock = syncLock.value();
    if (const auto magIt = j.find("magnetic"); magIt != j.end()) {
        if (!magIt->is_boolean()) {
            return Err(ErrorCode::ParseError, "Field 'magnetic' in Track must be a boolean");
        }
        track.magnetic = magIt->get<bool>();
    }
    track.visible = visible.value();
    track.blendMode = bm.value();
    track.opacity = op.value();
    track.channelStrip = cs.value();

    for (const Json& cj : **clipsF) {
        const auto c = clipFromJson(cj);
        if (!c) return Err(c.error().code, c.error().message);
        track.clips.push_back(c.value());
    }
    if (const auto transIt = j.find("transitions"); transIt != j.end() && !transIt->is_null()) {
        if (!transIt->is_array()) {
            return Err(ErrorCode::ParseError, "Track transitions must be an array");
        }
        for (const Json& tj : *transIt) {
            const auto t = transitionFromJson(tj);
            if (!t) return Err(t.error().code, t.error().message);
            track.transitions.push_back(t.value());
        }
    }
    for (const Json& gj : **capsF) {
        const auto g = captionSegmentFromJson(gj);
        if (!g) return Err(g.error().code, g.error().message);
        track.captionCues.push_back(g.value());
    }
    return track;
}

[[nodiscard]] const char* toString(CanvasFitMode m) noexcept {
    switch (m) {
        case CanvasFitMode::Fit: return "fit";
        case CanvasFitMode::Fill: return "fill";
    }
    return "fit";
}

[[nodiscard]] Result<CanvasFitMode> parseCanvasFitMode(std::string_view s) {
    if (s == "fit") return CanvasFitMode::Fit;
    if (s == "fill") return CanvasFitMode::Fill;
    return Err(ErrorCode::ParseError, "Unknown CanvasFitMode: " + std::string(s));
}

[[nodiscard]] const char* toString(CanvasBackgroundMode m) noexcept {
    switch (m) {
        case CanvasBackgroundMode::SolidColor: return "solid";
        case CanvasBackgroundMode::BlurBackdrop: return "blur_backdrop";
    }
    return "solid";
}

[[nodiscard]] Result<CanvasBackgroundMode> parseCanvasBackgroundMode(std::string_view s) {
    if (s == "solid" || s == "solid_color") return CanvasBackgroundMode::SolidColor;
    if (s == "blur_backdrop" || s == "blur") return CanvasBackgroundMode::BlurBackdrop;
    return Err(ErrorCode::ParseError, "Unknown CanvasBackgroundMode: " + std::string(s));
}

constexpr std::pair<MarkerColor, std::string_view> kMarkerColorNames[] = {
    {MarkerColor::Blue, "blue"},     {MarkerColor::Green, "green"}, {MarkerColor::Yellow, "yellow"},
    {MarkerColor::Orange, "orange"}, {MarkerColor::Red, "red"},     {MarkerColor::Purple, "purple"},
};

[[nodiscard]] Json markersToJson(const std::vector<TimelineMarker>& markers) {
    Json out = Json::array();
    for (const TimelineMarker& m : markers) {
        out.push_back(Json{{"id", m.id.value()},
                           {"time", toJson(m.time)},
                           {"name", m.name},
                           {"note", m.note},
                           {"color", enumName(kMarkerColorNames, m.color)}});
    }
    return out;
}

[[nodiscard]] Result<std::vector<TimelineMarker>> markersFromJson(const Json& j) {
    if (!j.is_array() || j.size() > TimelineMarker::kMaxPerSequence) {
        return Err(ErrorCode::ParseError, "Sequence.markers must be a list of up to " +
                                              std::to_string(TimelineMarker::kMaxPerSequence) + " markers");
    }
    std::vector<TimelineMarker> out;
    for (const Json& entry : j) {
        TimelineMarker m;
        const auto id = requireString(entry, "id", "Marker");
        if (!id) return Err(id.error().code, id.error().message);
        m.id = MarkerId(id.value());
        const auto timeField = requireField(entry, "time", "Marker");
        if (!timeField) return Err(timeField.error().code, timeField.error().message);
        const auto time = rationalTimeFromJson(**timeField);
        if (!time) return Err(time.error().code, time.error().message);
        if (time->isNegative()) {
            return Err(ErrorCode::ParseError, "Marker.time must not be negative");
        }
        m.time = time.value();
        const Json wrapped{{"marker", entry}};
        const Result<void> rest = OptionalFieldReader(wrapped, "marker", "Sequence.")
                                      .text("name", m.name)
                                      .text("note", m.note)
                                      .name("color", kMarkerColorNames, m.color)
                                      .result();
        if (!rest) return Err(rest.error().code, rest.error().message);
        out.push_back(std::move(m));
    }
    std::stable_sort(out.begin(), out.end(), [](const TimelineMarker& a, const TimelineMarker& b) {
        return a.time < b.time;
    });
    return out;
}

[[nodiscard]] Json multicamsToJson(const std::vector<MulticamGroup>& groups) {
    Json out = Json::array();
    for (const MulticamGroup& g : groups) {
        Json angles = Json::array();
        for (const MulticamAngle& a : g.angles) {
            angles.push_back(
                Json{{"assetId", a.assetId.value()}, {"name", a.name}, {"syncStart", toJson(a.syncStart)}});
        }
        out.push_back(Json{{"id", g.id.value()}, {"name", g.name}, {"angles", std::move(angles)}});
    }
    return out;
}

[[nodiscard]] Result<std::vector<MulticamGroup>> multicamsFromJson(const Json& j) {
    if (!j.is_array()) {
        return Err(ErrorCode::ParseError, "Project.multicams must be an array");
    }
    std::vector<MulticamGroup> out;
    for (const Json& entry : j) {
        MulticamGroup g;
        const auto id = requireString(entry, "id", "Multicam");
        if (!id) return Err(id.error().code, id.error().message);
        const auto name = requireString(entry, "name", "Multicam");
        if (!name) return Err(name.error().code, name.error().message);
        const auto angles = requireField(entry, "angles", "Multicam");
        if (!angles) return Err(angles.error().code, angles.error().message);
        if (!(*angles)->is_array() || (*angles)->size() > MulticamGroup::kMaxAngles) {
            return Err(ErrorCode::ParseError, "Multicam.angles must be a list of up to " +
                                                  std::to_string(MulticamGroup::kMaxAngles) + " angles");
        }
        g.id = MulticamId(id.value());
        g.name = name.value();
        for (const Json& aj : **angles) {
            const auto asset = requireString(aj, "assetId", "Multicam.angle");
            if (!asset) return Err(asset.error().code, asset.error().message);
            const auto label = requireString(aj, "name", "Multicam.angle");
            if (!label) return Err(label.error().code, label.error().message);
            const auto start = requireField(aj, "syncStart", "Multicam.angle");
            if (!start) return Err(start.error().code, start.error().message);
            const auto time = rationalTimeFromJson(**start);
            if (!time) return Err(time.error().code, time.error().message);
            if (time->isNegative()) {
                return Err(ErrorCode::ParseError, "Multicam.angle.syncStart must not be negative");
            }
            g.angles.push_back(MulticamAngle{AssetId(asset.value()), label.value(), time.value()});
        }
        out.push_back(std::move(g));
    }
    return out;
}

[[nodiscard]] Json toJson(const Sequence& seq) {
    Json tracks = Json::array();
    for (const Track& tr : seq.tracks) {
        tracks.push_back(toJson(tr));
    }
    Json out{
        {"id", seq.id.value()},
        {"name", seq.name},
        {"frameRate", toJson(seq.frameRate)},
        {"width", seq.width},
        {"height", seq.height},
        {"aspectLabel", seq.aspectLabel},
        {"defaultScalingMode", toString(seq.defaultScalingMode)},
        {"background",
         Json{
             {"mode", toString(seq.background.mode)},
             {"solidColor", toJson(seq.background.solidColor)},
             {"blurStrength", seq.background.blurStrength},
             {"backdropDarken", seq.background.backdropDarken},
         }},
        {"coverFrameTimestamp",
         seq.coverFrameTimestamp.has_value() ? toJson(*seq.coverFrameTimestamp) : Json(nullptr)},
        {"sampleRate", seq.sampleRate},
        {"colorSpace", toJson(seq.colorSpace)},
        {"tracks", std::move(tracks)},
        {"masterBus", toJson(seq.masterBus)},
    };
    if (seq.design.has_value()) {
        Json design{{"template", seq.design->templateId},
                    {"palette", seq.design->paletteId},
                    {"gap", seq.design->gap},
                    {"corner", seq.design->corner}};
        if (seq.design->background.has_value()) {
            design["background"] = toJson(*seq.design->background);
        }
        out["design"] = std::move(design);
    }
    if (!seq.markers.empty()) {
        out["markers"] = markersToJson(seq.markers);
    }
    return out;
}

[[nodiscard]] Result<Sequence> sequenceFromJson(const Json& j) {
    Sequence seq;
    const auto id = requireString(j, "id", "Sequence");
    if (!id) return Err(id.error().code, id.error().message);
    const auto name = requireString(j, "name", "Sequence");
    if (!name) return Err(name.error().code, name.error().message);
    const auto frF = requireField(j, "frameRate", "Sequence");
    if (!frF) return Err(frF.error().code, frF.error().message);
    const auto fr = rationalFromJson(**frF);
    if (!fr) return Err(fr.error().code, fr.error().message);
    const auto w = requireInt64(j, "width", "Sequence");
    if (!w) return Err(w.error().code, w.error().message);
    const auto h = requireInt64(j, "height", "Sequence");
    if (!h) return Err(h.error().code, h.error().message);
    const auto sr = requireInt64(j, "sampleRate", "Sequence");
    if (!sr) return Err(sr.error().code, sr.error().message);
    const auto csF = requireField(j, "colorSpace", "Sequence");
    if (!csF) return Err(csF.error().code, csF.error().message);
    const auto cs = colorSpaceFromJson(**csF);
    if (!cs) return Err(cs.error().code, cs.error().message);
    const auto tracksF = requireField(j, "tracks", "Sequence");
    if (!tracksF) return Err(tracksF.error().code, tracksF.error().message);
    const auto mbF = requireField(j, "masterBus", "Sequence");
    if (!mbF) return Err(mbF.error().code, mbF.error().message);
    const auto mb = channelStripFromJson(**mbF);
    if (!mb) return Err(mb.error().code, mb.error().message);

    if (!(*tracksF)->is_array()) {
        return Err(ErrorCode::ParseError, "Sequence.tracks must be an array");
    }

    seq.id = SequenceId(id.value());
    seq.name = name.value();
    seq.frameRate = fr.value();
    seq.width = static_cast<std::uint32_t>(w.value());
    seq.height = static_cast<std::uint32_t>(h.value());
    seq.aspectLabel = CanvasPresetCatalog::inferAspectLabel(seq.width, seq.height);
    seq.sampleRate = static_cast<std::uint32_t>(sr.value());
    seq.colorSpace = cs.value();
    seq.masterBus = mb.value();

    if (const auto alIt = j.find("aspectLabel"); alIt != j.end() && !alIt->is_null()) {
        if (!alIt->is_string()) {
            return Err(ErrorCode::ParseError, "Sequence.aspectLabel must be a string");
        }
        seq.aspectLabel = alIt->get<std::string>();
    }
    if (const auto smIt = j.find("defaultScalingMode"); smIt != j.end() && !smIt->is_null()) {
        if (!smIt->is_string()) {
            return Err(ErrorCode::ParseError, "Sequence.defaultScalingMode must be a string");
        }
        const auto parsedSm = parseCanvasFitMode(smIt->get<std::string>());
        if (!parsedSm) return Err(parsedSm.error().code, parsedSm.error().message);
        seq.defaultScalingMode = parsedSm.value();
    }
    if (const auto bgIt = j.find("background"); bgIt != j.end() && !bgIt->is_null()) {
        if (!bgIt->is_object()) {
            return Err(ErrorCode::ParseError, "Sequence.background must be an object");
        }
        CanvasBackgroundSettings bg{};
        if (const auto mIt = bgIt->find("mode"); mIt != bgIt->end() && !mIt->is_null()) {
            if (!mIt->is_string()) {
                return Err(ErrorCode::ParseError, "Sequence.background.mode must be a string");
            }
            const auto pm = parseCanvasBackgroundMode(mIt->get<std::string>());
            if (!pm) return Err(pm.error().code, pm.error().message);
            bg.mode = pm.value();
        }
        if (const auto scIt = bgIt->find("solidColor"); scIt != bgIt->end() && !scIt->is_null()) {
            const auto sc = colorFromJson(*scIt);
            if (!sc) return Err(sc.error().code, sc.error().message);
            bg.solidColor = sc.value();
        }
        if (const auto bsIt = bgIt->find("blurStrength"); bsIt != bgIt->end() && !bsIt->is_null()) {
            if (!bsIt->is_number()) {
                return Err(ErrorCode::ParseError, "Sequence.background.blurStrength must be number");
            }
            bg.blurStrength = std::clamp(static_cast<float>(bsIt->get<double>()), 0.0f, 1.0f);
        }
        if (const auto bdIt = bgIt->find("backdropDarken");
            bdIt != bgIt->end() && !bdIt->is_null()) {
            if (!bdIt->is_number()) {
                return Err(ErrorCode::ParseError,
                           "Sequence.background.backdropDarken must be number");
            }
            bg.backdropDarken = std::clamp(static_cast<float>(bdIt->get<double>()), 0.0f, 0.85f);
        }
        seq.background = bg;
    }
    if (const auto cfIt = j.find("coverFrameTimestamp"); cfIt != j.end() && !cfIt->is_null()) {
        const auto cf = rationalTimeFromJson(*cfIt);
        if (!cf) return Err(cf.error().code, cf.error().message);
        seq.coverFrameTimestamp = cf.value();
    }
    if (const auto it = j.find("design"); it != j.end() && !it->is_null()) {
        DesignSettings design;
        ColorRGBA background;
        const Result<void> read = OptionalFieldReader(j, "design", "Sequence.")
                                      .text("template", design.templateId)
                                      .text("palette", design.paletteId)
                                      .number("gap", 0.0f, DesignSettings::kMaxGap, design.gap)
                                      .number("corner", 0.0f, DesignSettings::kMaxCorner, design.corner)
                                      .color("background", background)
                                      .result();
        if (!read) return Err(read.error().code, read.error().message);
        if (it->contains("background") && !(*it)["background"].is_null()) {
            design.background = background;
        }
        seq.design = std::move(design);
    }
    if (const auto it = j.find("markers"); it != j.end() && !it->is_null()) {
        auto markers = markersFromJson(*it);
        if (!markers) return Err(markers.error().code, markers.error().message);
        seq.markers = std::move(markers.value());
    }

    for (const Json& tj : **tracksF) {
        const auto tr = trackFromJson(tj);
        if (!tr) return Err(tr.error().code, tr.error().message);
        seq.tracks.push_back(tr.value());
    }
    return seq;
}

[[nodiscard]] const char* toString(PlaceholderMediaType t) noexcept {
    switch (t) {
        case PlaceholderMediaType::Any: return "any";
        case PlaceholderMediaType::Video: return "video";
        case PlaceholderMediaType::Audio: return "audio";
        case PlaceholderMediaType::Image: return "image";
    }
    return "video";
}

[[nodiscard]] Result<PlaceholderMediaType> parsePlaceholderMediaType(std::string_view s) {
    if (s == "any") return PlaceholderMediaType::Any;
    if (s == "video") return PlaceholderMediaType::Video;
    if (s == "audio") return PlaceholderMediaType::Audio;
    if (s == "image") return PlaceholderMediaType::Image;
    return Err(ErrorCode::ParseError, "Unknown PlaceholderMediaType: " + std::string(s));
}

[[nodiscard]] Json toJson(const TemplateManifest& tm) {
    Json slots = Json::array();
    for (const PlaceholderSlot& s : tm.placeholders) {
        Json linkedArr = Json::array();
        for (const ClipId& lcid : s.linkedClipIds) {
            linkedArr.push_back(lcid.value());
        }
        slots.push_back(Json{
            {"id", s.id.value()},
            {"label", s.label},
            {"boundClipId", s.boundClipId.value()},
            {"targetDuration", toJson(s.targetDuration)},
            {"aspectRatioHint", toJson(s.aspectRatioHint)},
            {"linkedClipIds", std::move(linkedArr)},
            {"expectedMediaType", toString(s.expectedMediaType)},
            {"hint", s.hint},
            {"filled", s.filled},
        });
        if (s.frame.has_value()) {
            slots.back()["frame"] = Json::array({s.frame->x, s.frame->y, s.frame->width, s.frame->height});
        }
    }
    Json tagsArr = Json::array();
    for (const std::string& tag : tm.tags) {
        tagsArr.push_back(tag);
    }
    Json out{
        {"isTemplate", tm.isTemplate},
        {"templateName", tm.templateName},
        {"author", tm.author},
        {"description", tm.description},
        {"templateId", tm.templateId},
        {"category", tm.category},
        {"aspectLabel", tm.aspectLabel},
        {"tags", std::move(tagsArr)},
        {"totalDuration", toJson(tm.totalDuration)},
        {"previewHint", tm.previewHint},
        {"placeholders", std::move(slots)},
    };
    if (!tm.musicId.empty()) {
        out["musicId"] = tm.musicId;
    }
    return out;
}

[[nodiscard]] Result<TemplateManifest> templateManifestFromJson(const Json& j) {
    TemplateManifest tm;
    const auto isT = requireBool(j, "isTemplate", "TemplateManifest");
    if (!isT) return Err(isT.error().code, isT.error().message);
    const auto tName = requireString(j, "templateName", "TemplateManifest");
    if (!tName) return Err(tName.error().code, tName.error().message);
    const auto auth = requireString(j, "author", "TemplateManifest");
    if (!auth) return Err(auth.error().code, auth.error().message);
    const auto desc = requireString(j, "description", "TemplateManifest");
    if (!desc) return Err(desc.error().code, desc.error().message);
    const auto slotsF = requireField(j, "placeholders", "TemplateManifest");
    if (!slotsF) return Err(slotsF.error().code, slotsF.error().message);

    if (!(*slotsF)->is_array()) {
        return Err(ErrorCode::ParseError, "TemplateManifest.placeholders must be an array");
    }

    tm.isTemplate = isT.value();
    tm.templateName = tName.value();
    tm.author = auth.value();
    tm.description = desc.value();

    if (const auto tidIt = j.find("templateId"); tidIt != j.end() && tidIt->is_string()) {
        tm.templateId = tidIt->get<std::string>();
    }
    if (const auto catIt = j.find("category"); catIt != j.end() && catIt->is_string()) {
        tm.category = catIt->get<std::string>();
    }
    if (const auto aspIt = j.find("aspectLabel"); aspIt != j.end() && aspIt->is_string()) {
        tm.aspectLabel = aspIt->get<std::string>();
    }
    if (const auto tagsIt = j.find("tags"); tagsIt != j.end() && !tagsIt->is_null()) {
        if (!tagsIt->is_array()) {
            return Err(ErrorCode::ParseError, "TemplateManifest.tags must be an array");
        }
        for (const Json& tj : *tagsIt) {
            if (!tj.is_string()) {
                return Err(ErrorCode::ParseError, "TemplateManifest.tags items must be strings");
            }
            tm.tags.push_back(tj.get<std::string>());
        }
    }
    if (const auto tdIt = j.find("totalDuration"); tdIt != j.end() && !tdIt->is_null()) {
        const auto td = rationalTimeFromJson(*tdIt);
        if (!td) return Err(td.error().code, td.error().message);
        tm.totalDuration = td.value();
    }
    if (const auto phIt = j.find("previewHint"); phIt != j.end() && phIt->is_string()) {
        tm.previewHint = phIt->get<std::string>();
    }
    if (const auto muIt = j.find("musicId"); muIt != j.end()) {
        if (!muIt->is_string()) {
            return Err(ErrorCode::ParseError, "TemplateManifest.musicId must be a string");
        }
        tm.musicId = muIt->get<std::string>();
    }

    for (const Json& sj : **slotsF) {
        const auto id = requireString(sj, "id", "PlaceholderSlot");
        if (!id) return Err(id.error().code, id.error().message);
        const auto lbl = requireString(sj, "label", "PlaceholderSlot");
        if (!lbl) return Err(lbl.error().code, lbl.error().message);
        const auto cid = requireString(sj, "boundClipId", "PlaceholderSlot");
        if (!cid) return Err(cid.error().code, cid.error().message);
        const auto tdF = requireField(sj, "targetDuration", "PlaceholderSlot");
        if (!tdF) return Err(tdF.error().code, tdF.error().message);
        const auto arF = requireField(sj, "aspectRatioHint", "PlaceholderSlot");
        if (!arF) return Err(arF.error().code, arF.error().message);

        const auto td = rationalTimeFromJson(**tdF);
        if (!td) return Err(td.error().code, td.error().message);
        const auto ar = rationalFromJson(**arF);
        if (!ar) return Err(ar.error().code, ar.error().message);

        PlaceholderSlot slot{
            PlaceholderId(id.value()),
            lbl.value(),
            ClipId(cid.value()),
            td.value(),
            ar.value(),
        };

        if (const auto lkIt = sj.find("linkedClipIds"); lkIt != sj.end() && !lkIt->is_null()) {
            if (!lkIt->is_array()) {
                return Err(ErrorCode::ParseError, "PlaceholderSlot.linkedClipIds must be an array");
            }
            for (const Json& lj : *lkIt) {
                if (!lj.is_string()) {
                    return Err(ErrorCode::ParseError,
                               "PlaceholderSlot.linkedClipIds items must be strings");
                }
                slot.linkedClipIds.emplace_back(lj.get<std::string>());
            }
        }
        if (const auto mtIt = sj.find("expectedMediaType"); mtIt != sj.end() && mtIt->is_string()) {
            const auto mt = parsePlaceholderMediaType(mtIt->get<std::string>());
            if (!mt) return Err(mt.error().code, mt.error().message);
            slot.expectedMediaType = mt.value();
        }
        if (const auto hIt = sj.find("hint"); hIt != sj.end() && hIt->is_string()) {
            slot.hint = hIt->get<std::string>();
        }
        if (const auto flIt = sj.find("filled"); flIt != sj.end() && !flIt->is_null()) {
            if (!flIt->is_boolean()) {
                return Err(ErrorCode::ParseError, "PlaceholderSlot.filled must be boolean");
            }
            slot.filled = flIt->get<bool>();
        }
        if (const auto frIt = sj.find("frame"); frIt != sj.end()) {
            if (!frIt->is_array() || frIt->size() != 4 ||
                !std::all_of(frIt->begin(), frIt->end(), [](const Json& v) { return v.is_number(); })) {
                return Err(ErrorCode::ParseError, "PlaceholderSlot.frame must be four numbers");
            }
            const auto part = [&](std::size_t i, float low, float high) { return std::clamp((*frIt)[i].get<float>(), low, high); };
            slot.frame = RectF{part(0, -1.0f, 1.0f), part(1, -1.0f, 1.0f), part(2, 0.01f, 2.0f), part(3, 0.01f, 2.0f)};
        }

        tm.placeholders.push_back(std::move(slot));
    }
    return tm;
}

} // namespace

namespace {

// `folder`: where the file is saved, so that a project that is moved together with its media finds
// it again
[[nodiscard]] Result<std::string> projectToJson(const Project& project, int indent, const std::filesystem::path& folder) {
    if (project.schemaVersion < 1 || project.schemaVersion > currentSchemaVersion()) {
        return Err(ErrorCode::UnsupportedSchemaVersion,
                   "Cannot serialize Project with unsupported schemaVersion " +
                       std::to_string(project.schemaVersion));
    }
    if (const auto dagCheck = project.validateSequenceGraph(); !dagCheck) {
        return Err(dagCheck.error().code, dagCheck.error().message);
    }

    Json assetsArr = Json::array();
    for (const auto& [_, asset] : project.assets) {
        assetsArr.push_back(toJson(asset));
    }

    Json seqsArr = Json::array();
    for (const auto& [_, seq] : project.sequences) {
        seqsArr.push_back(toJson(seq));
    }

    Json root{
        {"schemaVersion", project.schemaVersion},
        {"name", project.name},
        {"activeSequenceId",
         project.activeSequenceId.has_value() ? Json(project.activeSequenceId->value())
                                              : Json(nullptr)},
        {"assets", std::move(assetsArr)},
        {"sequences", std::move(seqsArr)},
        {"templateManifest", toJson(project.templateManifest)},
    };
    if (!project.multicams.empty()) {
        root["multicams"] = multicamsToJson(project.multicams);
    }
    if (!project.mediaFolders.empty()) {
        Json folders = Json::array();
        for (const MediaFolder& f : project.mediaFolders) {
            Json one{{"id", f.id.value()}, {"name", f.name}};
            if (!f.parentId.empty()) one["parentId"] = f.parentId.value();
            folders.push_back(std::move(one));
        }
        root["mediaFolders"] = std::move(folders);
    }
    if (!folder.empty()) {
        root["savedIn"] = pathToUtf8String(folder);
    }

    try {
        return root.dump(indent);
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("JSON serialization error: ") + ex.what());
    }
}

[[nodiscard]] Result<Project> projectFromJson(std::string_view jsonText, std::filesystem::path* folder) {
    if (jsonText.empty()) {
        return Err(ErrorCode::ParseError, "Project JSON input is empty");
    }

    Json root;
    try {
        root = Json::parse(jsonText.begin(), jsonText.end());
    } catch (const Json::parse_error& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed Project JSON: ") + ex.what());
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("JSON error: ") + ex.what());
    }

    if (!root.is_object()) {
        return Err(ErrorCode::ParseError, "Project JSON root must be an object");
    }

    const auto ver = requireInt64(root, "schemaVersion", "Project");
    if (!ver) {
        return Err(ver.error().code, ver.error().message);
    }
    if (ver.value() < 1 || ver.value() > currentSchemaVersion()) {
        return Err(ErrorCode::UnsupportedSchemaVersion,
                   "Unsupported Project schemaVersion " + std::to_string(ver.value()) +
                       " (current supported version: " + std::to_string(currentSchemaVersion()) + ")");
    }

    const auto name = requireString(root, "name", "Project");
    if (!name) return Err(name.error().code, name.error().message);
    const auto assetsF = requireField(root, "assets", "Project");
    if (!assetsF) return Err(assetsF.error().code, assetsF.error().message);
    const auto seqsF = requireField(root, "sequences", "Project");
    if (!seqsF) return Err(seqsF.error().code, seqsF.error().message);

    if (!(*assetsF)->is_array()) {
        return Err(ErrorCode::ParseError, "Project.assets must be an array");
    }
    if (!(*seqsF)->is_array()) {
        return Err(ErrorCode::ParseError, "Project.sequences must be an array");
    }

    Project proj;
    proj.schemaVersion = static_cast<int>(ver.value());
    proj.name = name.value();

    if (const auto actIt = root.find("activeSequenceId"); actIt != root.end() && !actIt->is_null()) {
        if (!actIt->is_string()) {
            return Err(ErrorCode::ParseError, "Project.activeSequenceId must be string or null");
        }
        proj.activeSequenceId = SequenceId(actIt->get<std::string>());
    }

    for (const Json& aj : **assetsF) {
        const auto asset = mediaAssetFromJson(aj);
        if (!asset) return Err(asset.error().code, asset.error().message);
        if (proj.assets.contains(asset.value().id)) {
            return Err(ErrorCode::AlreadyExists,
                       "Duplicate AssetId in Project JSON: " + asset.value().id.value());
        }
        proj.assets.emplace(asset.value().id, asset.value());
    }

    for (const Json& sj : **seqsF) {
        const auto seq = sequenceFromJson(sj);
        if (!seq) return Err(seq.error().code, seq.error().message);
        if (proj.sequences.contains(seq.value().id)) {
            return Err(ErrorCode::AlreadyExists,
                       "Duplicate SequenceId in Project JSON: " + seq.value().id.value());
        }
        proj.sequences.emplace(seq.value().id, seq.value());
    }

    if (const auto tmIt = root.find("templateManifest"); tmIt != root.end() && !tmIt->is_null()) {
        const auto tm = templateManifestFromJson(*tmIt);
        if (!tm) return Err(tm.error().code, tm.error().message);
        proj.templateManifest = tm.value();
    }
    if (const auto it = root.find("multicams"); it != root.end() && !it->is_null()) {
        auto groups = multicamsFromJson(*it);
        if (!groups) return Err(groups.error().code, groups.error().message);
        proj.multicams = std::move(groups.value());
    }
    if (const auto it = root.find("mediaFolders"); it != root.end() && it->is_array()) {
        for (const Json& f : *it) {
            const auto id = requireString(f, "id", "MediaFolder");
            if (!id) return Err(id.error().code, id.error().message);
            const auto folderName = requireString(f, "name", "MediaFolder");
            if (!folderName) return Err(folderName.error().code, folderName.error().message);
            const auto parent = f.find("parentId");
            proj.mediaFolders.push_back({MediaFolderId(id.value()), folderName.value(),
                                         MediaFolderId(parent != f.end() && parent->is_string() ? parent->get<std::string>() : std::string())});
        }
    }
    repairMediaFolders(proj);
    if (const auto it = root.find("savedIn"); folder != nullptr && it != root.end() && it->is_string()) {
        *folder = utf8StringToPath(it->get<std::string>());
    }

    if (const auto dagRes = proj.validateSequenceGraph(); !dagRes) {
        return Err(dagRes.error().code, dagRes.error().message);
    }

    return proj;
}

} // namespace

Result<std::string> serializeProjectToJson(const Project& project, int indent) {
    return projectToJson(project, indent, {});
}

Result<Project> deserializeProjectFromJson(std::string_view jsonText) {
    return projectFromJson(jsonText, nullptr);
}

Result<std::string> serializeClipToJson(const Clip& clip, int indent) {
    try {
        return toJson(clip).dump(indent);
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("JSON serialization error: ") + ex.what());
    }
}

Result<std::string> serializeColorGradeToJson(const ColorGrade& grade, int indent) {
    try {
        return toJson(grade).dump(indent);
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("JSON serialization error: ") + ex.what());
    }
}

Result<ColorGrade> deserializeColorGradeFromJson(std::string_view jsonText) {
    try {
        return colorGradeFromJson(Json::parse(jsonText.begin(), jsonText.end()));
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed color grade JSON: ") + ex.what());
    }
}

std::string imageEditToJson(const ImageEdit& edit) {
    return toJson(edit).dump(-1, ' ', false, Json::error_handler_t::replace);
}

Result<ImageEdit> imageEditFromJson(std::string_view jsonText) {
    try {
        return readImageEdit(Json::parse(jsonText.begin(), jsonText.end()));
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed picture recipe: ") + ex.what());
    }
}

Result<Clip> deserializeClipFromJson(std::string_view jsonText) {
    try {
        return clipFromJson(Json::parse(jsonText.begin(), jsonText.end()));
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("Malformed clip JSON: ") + ex.what());
    }
}

Result<void> saveProjectToFile(const Project& project,
                               const std::filesystem::path& filePath,
                               int indent) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Target project file path cannot be empty");
    }

    std::error_code folderError;
    const std::filesystem::path folder = std::filesystem::absolute(filePath, folderError).parent_path();
    const auto jsonRes = projectToJson(project, indent, folder);
    if (!jsonRes) {
        return Err(jsonRes.error().code, jsonRes.error().message);
    }

    std::error_code ec;
    const std::filesystem::path parentDir = filePath.parent_path();
    if (!parentDir.empty()) {
        std::filesystem::create_directories(parentDir, ec);
        if (ec) {
            return Err(ErrorCode::IoError,
                       "Failed to create parent directory for project save: " + ec.message());
        }
    }

    static std::atomic<std::uint64_t> sTempCounter{0};
    const auto nowTicks = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t seq = sTempCounter.fetch_add(1, std::memory_order_relaxed);

    std::filesystem::path tempPath = filePath;
    tempPath += ".tmp." + std::to_string(nowTicks) + "_" + std::to_string(seq);

    const std::string& payload = jsonRes.value();

#ifdef _WIN32
    {
        HANDLE h = ::CreateFileW(tempPath.c_str(),
                                 GENERIC_WRITE,
                                 0,
                                 nullptr,
                                 CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
                                 nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            return Err(ErrorCode::IoError, "Failed to open temporary file for atomic project save");
        }
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(payload.data());
        std::size_t remaining = payload.size();
        bool writeOk = true;
        while (remaining > 0) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 16ULL * 1024ULL * 1024ULL));
            DWORD written = 0;
            if (!::WriteFile(h, ptr, chunk, &written, nullptr) || written != chunk) {
                writeOk = false;
                break;
            }
            ptr += written;
            remaining -= written;
        }
        if (writeOk) {
            writeOk = (::FlushFileBuffers(h) != FALSE);
        }
        ::CloseHandle(h);
        if (!writeOk) {
            std::filesystem::remove(tempPath, ec);
            return Err(ErrorCode::IoError, "Failed while writing project data to temporary file");
        }
    }
    const auto writtenSize = std::filesystem::file_size(tempPath, ec);
    if (ec || writtenSize != payload.size()) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return Err(ErrorCode::IoError, "Temporary project file size verification failed");
    }
    if (!::MoveFileExW(tempPath.c_str(),
                       filePath.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD lastErr = ::GetLastError();
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return Err(ErrorCode::IoError,
                   "Atomic replace failed while saving project file (win32=" +
                       std::to_string(lastErr) + ")");
    }
#else
    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return Err(ErrorCode::IoError, "Failed to open temporary file for atomic project save");
        }
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tempPath, ec);
            return Err(ErrorCode::IoError, "Failed while writing project data to temporary file");
        }
    }
    const auto writtenSize = std::filesystem::file_size(tempPath, ec);
    if (ec || writtenSize != payload.size()) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return Err(ErrorCode::IoError, "Temporary project file size verification failed");
    }
    std::filesystem::rename(tempPath, filePath, ec);
    if (ec) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return Err(ErrorCode::IoError,
                   "Atomic rename failed while saving project file: " + ec.message());
    }
#endif

    return Result<void>::ok();
}

Result<Project> loadProjectFromFile(const std::filesystem::path& filePath) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Project file path cannot be empty");
    }

    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || ec) {
        return Err(ErrorCode::NotFound, "Project file does not exist");
    }
    const std::uint64_t fileSize = std::filesystem::file_size(filePath, ec);
    if (ec) {
        return Err(ErrorCode::IoError, "Failed to inspect project file size");
    }
    if (fileSize == 0) {
        return Err(ErrorCode::ParseError, "Project file is empty");
    }
    constexpr std::uint64_t kMaxProjectFileBytes = 128ULL * 1024ULL * 1024ULL;
    if (fileSize > kMaxProjectFileBytes) {
        return Err(ErrorCode::OutOfRange, "Project file exceeds maximum supported size");
    }

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::IoError, "Failed to open project file for reading");
    }

    std::string buffer;
    buffer.resize(static_cast<std::size_t>(fileSize));
    if (!ifs.read(buffer.data(), static_cast<std::streamsize>(fileSize))) {
        return Err(ErrorCode::IoError, "I/O error while reading project file");
    }

    std::filesystem::path savedIn;
    auto project = projectFromJson(buffer, &savedIn);
    if (project) {
        followMovedFolder(project.value(), savedIn, std::filesystem::absolute(filePath, ec).parent_path());
    }
    return project;
}

} // namespace cutpro::core
