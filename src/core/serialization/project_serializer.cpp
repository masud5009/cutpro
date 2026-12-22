#include <cutpro/core/serialization/project_serializer.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>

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
    if (s == "add") return BlendMode::Add;
    if (s == "darken") return BlendMode::Darken;
    if (s == "lighten") return BlendMode::Lighten;
    if (s == "difference") return BlendMode::Difference;
    if (s == "exclusion") return BlendMode::Exclusion;
    if (s == "luminosity") return BlendMode::Luminosity;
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
    }
    return "constant";
}

[[nodiscard]] Result<TimeRemapMode> parseTimeRemapMode(std::string_view s) {
    if (s == "constant") return TimeRemapMode::Constant;
    if (s == "speed_ramp_curve") return TimeRemapMode::SpeedRampCurve;
    return Err(ErrorCode::ParseError, "Unknown TimeRemapMode: " + std::string(s));
}

[[nodiscard]] const char* toString(FrameBlendMode v) noexcept {
    switch (v) {
        case FrameBlendMode::Nearest: return "nearest";
        case FrameBlendMode::FrameBlend: return "frame_blend";
    }
    return "nearest";
}

[[nodiscard]] Result<FrameBlendMode> parseFrameBlendMode(std::string_view s) {
    if (s == "nearest") return FrameBlendMode::Nearest;
    if (s == "frame_blend") return FrameBlendMode::FrameBlend;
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
        case NoiseReductionMode::AiRnnoise: return "ai_rnnoise";
    }
    return "off";
}

[[nodiscard]] Result<NoiseReductionMode> parseNoiseReductionMode(std::string_view s) {
    if (s == "off") return NoiseReductionMode::Off;
    if (s == "spectral") return NoiseReductionMode::Spectral;
    if (s == "ai_rnnoise") return NoiseReductionMode::AiRnnoise;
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
    return Json{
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
        out["trackerBinding"] = Json{
            {"trackerId", m.trackerBinding->trackerId},
            {"trackPosition", m.trackerBinding->trackPosition},
            {"trackScale", m.trackerBinding->trackScale},
            {"trackRotation", m.trackerBinding->trackRotation},
            {"trackedTransform", toJson(m.trackerBinding->trackedTransform)},
        };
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

        m.trackerBinding = TrackerBinding{tid.value(), tp.value(), ts.value(), tr.value(), tt.value()};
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
    return Json{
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
    return cg;
}

[[nodiscard]] Json toJson(const NoiseReductionSettings& nr) {
    return Json{{"mode", toString(nr.mode)}, {"strength", nr.strength}};
}

[[nodiscard]] Result<NoiseReductionSettings> noiseReductionFromJson(const Json& j) {
    const auto mStr = requireString(j, "mode", "NoiseReductionSettings");
    if (!mStr) return Err(mStr.error().code, mStr.error().message);
    const auto mode = parseNoiseReductionMode(mStr.value());
    if (!mode) return Err(mode.error().code, mode.error().message);
    const auto str = requireNumber(j, "strength", "NoiseReductionSettings");
    if (!str) return Err(str.error().code, str.error().message);
    return NoiseReductionSettings{mode.value(), static_cast<float>(str.value())};
}

[[nodiscard]] Json toJson(const AudioChannelStrip& strip) {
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

[[nodiscard]] Result<AudioChannelStrip> channelStripFromJson(const Json& j) {
    AudioChannelStrip strip;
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

    return strip;
}

[[nodiscard]] Json toJson(const CaptionStyle& s) {
    return Json{
        {"fontFamily", s.fontFamily},
        {"fontSize", s.fontSize},
        {"fillColor", toJson(s.fillColor)},
        {"highlightColor", toJson(s.highlightColor)},
        {"strokeColor", toJson(s.strokeColor)},
        {"strokeWidth", s.strokeWidth},
        {"backgroundColor", toJson(s.backgroundColor)},
        {"animationPresetId", s.animationPresetId},
    };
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
    return s;
}

[[nodiscard]] Json toJson(const CaptionSegment& seg) {
    Json words = Json::array();
    for (const TimedWord& w : seg.words) {
        words.push_back(Json{
            {"text", w.text},
            {"startOffset", toJson(w.startOffset)},
            {"duration", toJson(w.duration)},
            {"confidence", w.confidence},
        });
    }
    return Json{
        {"fullText", seg.fullText},
        {"words", std::move(words)},
        {"style", toJson(seg.style)},
    };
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
        seg.words.push_back(
            TimedWord{txt.value(), st.value(), du.value(), static_cast<float>(conf.value())});
    }

    const auto style = captionStyleFromJson(**styleF);
    if (!style) return Err(style.error().code, style.error().message);
    seg.style = style.value();
    return seg;
}

[[nodiscard]] Json toJson(const TimeRemap& tr) {
    return Json{
        {"mode", toString(tr.mode)},
        {"rate", tr.rate},
        {"reverse", tr.reverse},
        {"preservePitch", tr.preservePitch},
        {"frameBlend", toString(tr.frameBlend)},
        {"referenceDuration",
         tr.referenceDuration.has_value() ? toJson(*tr.referenceDuration) : Json(nullptr)},
        {"speedRampOffsetSeconds", animatableToJson(tr.speedRampOffsetSeconds)},
    };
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
    tr.frameBlend = fb.value();
    tr.speedRampOffsetSeconds = curve.value();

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
                };
            } else if constexpr (std::is_same_v<S, StickerClipSource>) {
                return Json{
                    {"type", "sticker"},
                    {"stickerAssetId", s.stickerAssetId.value()},
                    {"loopAnimation", s.loopAnimation},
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
        return ClipSource{std::move(out)};
    }
    if (t == "sticker") {
        const auto id = requireString(j, "stickerAssetId", "StickerClipSource");
        if (!id) return Err(id.error().code, id.error().message);
        const auto loop = requireBool(j, "loopAnimation", "StickerClipSource");
        if (!loop) return Err(loop.error().code, loop.error().message);
        return ClipSource{StickerClipSource{AssetId(id.value()), loop.value()}};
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

[[nodiscard]] Json toJson(const Clip& clip) {
    Json masks = Json::array();
    for (const Mask& m : clip.masks) {
        masks.push_back(toJson(m));
    }
    Json effects = Json::array();
    for (const EffectInstance& fx : clip.effects) {
        effects.push_back(toJson(fx));
    }
    return Json{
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
    };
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
    const auto fxF = requireField(j, "effects", "Clip");
    if (!fxF) return Err(fxF.error().code, fxF.error().message);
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

    if (const auto lgIt = j.find("linkGroupId"); lgIt != j.end() && !lgIt->is_null()) {
        if (!lgIt->is_string()) return Err(ErrorCode::ParseError, "Clip.linkGroupId must be string");
        clip.linkGroupId = LinkGroupId(lgIt->get<std::string>());
    }

    if (!(*masksF)->is_array() || !(*fxF)->is_array()) {
        return Err(ErrorCode::ParseError, "Clip masks and effects must be arrays");
    }
    for (const Json& mj : **masksF) {
        const auto m = maskFromJson(mj);
        if (!m) return Err(m.error().code, m.error().message);
        clip.masks.push_back(m.value());
    }
    for (const Json& ej : **fxF) {
        const auto e = effectFromJson(ej);
        if (!e) return Err(e.error().code, e.error().message);
        clip.effects.push_back(e.value());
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
        out["video"] = Json{
            {"width", asset.video->width},
            {"height", asset.video->height},
            {"nominalFps", toJson(asset.video->nominalFps)},
            {"isVfr", asset.video->isVfr},
            {"pixelFormat", asset.video->pixelFormat},
            {"codecName", asset.video->codecName},
            {"colorSpace", toJson(asset.video->colorSpace)},
            {"rotationDegrees", asset.video->rotationDegrees},
        };
    }
    if (asset.audio.has_value()) {
        out["audio"] = Json{
            {"sampleRate", asset.audio->sampleRate},
            {"channels", asset.audio->channels},
            {"codecName", asset.audio->codecName},
        };
    }
    return out;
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

        asset.video = VideoStreamInfo{
            static_cast<std::uint32_t>(w.value()),
            static_cast<std::uint32_t>(h.value()),
            fps.value(),
            vfr.value(),
            pix.value(),
            cod.value(),
            cs.value(),
            rotDeg,
        };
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
    const auto transF = requireField(j, "transitions", "Track");
    if (!transF) return Err(transF.error().code, transF.error().message);
    const auto capsF = requireField(j, "captionCues", "Track");
    if (!capsF) return Err(capsF.error().code, capsF.error().message);

    if (!(*clipsF)->is_array() || !(*transF)->is_array() || !(*capsF)->is_array()) {
        return Err(ErrorCode::ParseError, "Track clips/transitions/captionCues must be arrays");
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
    for (const Json& tj : **transF) {
        const auto t = transitionFromJson(tj);
        if (!t) return Err(t.error().code, t.error().message);
        track.transitions.push_back(t.value());
    }
    for (const Json& gj : **capsF) {
        const auto g = captionSegmentFromJson(gj);
        if (!g) return Err(g.error().code, g.error().message);
        track.captionCues.push_back(g.value());
    }
    return track;
}

[[nodiscard]] Json toJson(const Sequence& seq) {
    Json tracks = Json::array();
    for (const Track& tr : seq.tracks) {
        tracks.push_back(toJson(tr));
    }
    return Json{
        {"id", seq.id.value()},
        {"name", seq.name},
        {"frameRate", toJson(seq.frameRate)},
        {"width", seq.width},
        {"height", seq.height},
        {"sampleRate", seq.sampleRate},
        {"colorSpace", toJson(seq.colorSpace)},
        {"tracks", std::move(tracks)},
        {"masterBus", toJson(seq.masterBus)},
    };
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
    seq.sampleRate = static_cast<std::uint32_t>(sr.value());
    seq.colorSpace = cs.value();
    seq.masterBus = mb.value();

    for (const Json& tj : **tracksF) {
        const auto tr = trackFromJson(tj);
        if (!tr) return Err(tr.error().code, tr.error().message);
        seq.tracks.push_back(tr.value());
    }
    return seq;
}

[[nodiscard]] Json toJson(const TemplateManifest& tm) {
    Json slots = Json::array();
    for (const PlaceholderSlot& s : tm.placeholders) {
        slots.push_back(Json{
            {"id", s.id.value()},
            {"label", s.label},
            {"boundClipId", s.boundClipId.value()},
            {"targetDuration", toJson(s.targetDuration)},
            {"aspectRatioHint", toJson(s.aspectRatioHint)},
        });
    }
    return Json{
        {"isTemplate", tm.isTemplate},
        {"templateName", tm.templateName},
        {"author", tm.author},
        {"description", tm.description},
        {"placeholders", std::move(slots)},
    };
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

        tm.placeholders.push_back(PlaceholderSlot{
            PlaceholderId(id.value()),
            lbl.value(),
            ClipId(cid.value()),
            td.value(),
            ar.value(),
        });
    }
    return tm;
}

} // namespace

Result<std::string> serializeProjectToJson(const Project& project, int indent) {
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

    const Json root{
        {"schemaVersion", project.schemaVersion},
        {"name", project.name},
        {"activeSequenceId",
         project.activeSequenceId.has_value() ? Json(project.activeSequenceId->value())
                                              : Json(nullptr)},
        {"assets", std::move(assetsArr)},
        {"sequences", std::move(seqsArr)},
        {"templateManifest", toJson(project.templateManifest)},
    };

    try {
        return root.dump(indent);
    } catch (const Json::exception& ex) {
        return Err(ErrorCode::ParseError, std::string("JSON serialization error: ") + ex.what());
    }
}

Result<Project> deserializeProjectFromJson(std::string_view jsonText) {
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

    if (const auto dagRes = proj.validateSequenceGraph(); !dagRes) {
        return Err(dagRes.error().code, dagRes.error().message);
    }

    return proj;
}

Result<void> saveProjectToFile(const Project& project,
                               const std::filesystem::path& filePath,
                               int indent) {
    if (filePath.empty()) {
        return Err(ErrorCode::InvalidArgument, "Target project file path cannot be empty");
    }

    const auto jsonRes = serializeProjectToJson(project, indent);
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

    {
        std::ofstream ofs(tempPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            return Err(ErrorCode::IoError, "Failed to open temporary file for atomic project save");
        }
        const std::string& payload = jsonRes.value();
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tempPath, ec);
            return Err(ErrorCode::IoError, "Failed while writing project data to temporary file");
        }
    }

    std::filesystem::rename(tempPath, filePath, ec);
    if (ec) {
        std::error_code cleanupEc;
        std::filesystem::remove(tempPath, cleanupEc);
        return Err(ErrorCode::IoError,
                   "Atomic rename failed while saving project file: " + ec.message());
    }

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

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return Err(ErrorCode::IoError, "Failed to open project file for reading");
    }

    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    if (ifs.bad()) {
        return Err(ErrorCode::IoError, "I/O error while reading project file");
    }

    return deserializeProjectFromJson(buffer.str());
}

} // namespace cutpro::core
