#include <cutpro/core/math/log_color_space.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace cutpro::core {

namespace {

constexpr std::array<InputColorProfileInfo, 13> kProfiles{{
    {InputColorProfile::Auto, "auto", "Automatic", "", LogTransferCurveId::None},
    {InputColorProfile::Rec709, "rec709", "Rec.709", "", LogTransferCurveId::None},
    {InputColorProfile::SonySLog3SGamut3,
     "sony_slog3_sgamut3",
     "Sony S-Log3 / S-Gamut3",
     "S-Log3",
     LogTransferCurveId::SonySLog3},
    {InputColorProfile::SonySLog3SGamut3Cine,
     "sony_slog3_sgamut3_cine",
     "Sony S-Log3 / S-Gamut3.Cine",
     "S-Log3.Cine",
     LogTransferCurveId::SonySLog3},
    {InputColorProfile::PanasonicVLog,
     "panasonic_vlog",
     "Panasonic V-Log / V-Gamut",
     "V-Log",
     LogTransferCurveId::PanasonicVLog},
    {InputColorProfile::CanonLog2,
     "canon_log2",
     "Canon Log 2 / Cinema Gamut",
     "C-Log2",
     LogTransferCurveId::CanonLog2},
    {InputColorProfile::CanonLog3,
     "canon_log3",
     "Canon Log 3 / Cinema Gamut",
     "C-Log3",
     LogTransferCurveId::CanonLog3},
    {InputColorProfile::ArriLogC3,
     "arri_logc3",
     "ARRI LogC3 / Wide Gamut 3",
     "LogC3",
     LogTransferCurveId::ArriLogC3},
    {InputColorProfile::ArriLogC4,
     "arri_logc4",
     "ARRI LogC4 / Wide Gamut 4",
     "LogC4",
     LogTransferCurveId::ArriLogC4},
    {InputColorProfile::FujifilmFLog,
     "fujifilm_flog",
     "Fujifilm F-Log / F-Gamut",
     "F-Log",
     LogTransferCurveId::FujifilmFLog},
    {InputColorProfile::FujifilmFLog2,
     "fujifilm_flog2",
     "Fujifilm F-Log2 / F-Gamut",
     "F-Log2",
     LogTransferCurveId::FujifilmFLog2},
    {InputColorProfile::NikonNLog,
     "nikon_nlog",
     "Nikon N-Log / Rec.2020",
     "N-Log",
     LogTransferCurveId::NikonNLog},
    {InputColorProfile::DjiDLog,
     "dji_dlog",
     "DJI D-Log / D-Gamut",
     "D-Log",
     LogTransferCurveId::DjiDLog},
}};

// Computes the exact CIE 1931 / SMPTE RP 177-1993 3x3 RGB-to-XYZ normalized primary matrix in
// double precision and multiplies by `XYZ(D65) -> ITU-R BT.709(D65)` so every row sums to 1.0.
struct ChromaticityXY {
    double x = 0.0;
    double y = 0.0;
};

[[nodiscard]] std::array<double, 9> invert3x3(const std::array<double, 9>& m) noexcept {
    const double det = m[0] * (m[4] * m[8] - m[5] * m[7]) -
                       m[1] * (m[3] * m[8] - m[5] * m[6]) +
                       m[2] * (m[3] * m[7] - m[4] * m[6]);
    const double invDet = (std::abs(det) > 1e-15) ? (1.0 / det) : 1.0;
    return {{
        (m[4] * m[8] - m[5] * m[7]) * invDet,
        (m[2] * m[7] - m[1] * m[8]) * invDet,
        (m[1] * m[5] - m[2] * m[4]) * invDet,
        (m[5] * m[6] - m[3] * m[8]) * invDet,
        (m[0] * m[8] - m[2] * m[6]) * invDet,
        (m[2] * m[3] - m[0] * m[5]) * invDet,
        (m[3] * m[7] - m[4] * m[6]) * invDet,
        (m[1] * m[6] - m[0] * m[7]) * invDet,
        (m[0] * m[4] - m[1] * m[3]) * invDet,
    }};
}

[[nodiscard]] std::array<double, 9> rgbToXyzD65(ChromaticityXY r,
                                                ChromaticityXY g,
                                                ChromaticityXY b) noexcept {
    // CIE Standard Illuminant D65 (`x = 0.3127, y = 0.3290`, ITU-R BT.709-6)
    constexpr double kXw = 0.3127 / 0.3290;
    constexpr double kYw = 1.0;
    constexpr double kZw = (1.0 - 0.3127 - 0.3290) / 0.3290;

    const std::array<double, 9> p{{
        r.x / r.y, g.x / g.y, b.x / b.y,
        1.0,       1.0,       1.0,
        (1.0 - r.x - r.y) / r.y,
        (1.0 - g.x - g.y) / g.y,
        (1.0 - b.x - b.y) / b.y,
    }};
    const std::array<double, 9> pInv = invert3x3(p);
    const double sr = pInv[0] * kXw + pInv[1] * kYw + pInv[2] * kZw;
    const double sg = pInv[3] * kXw + pInv[4] * kYw + pInv[5] * kZw;
    const double sb = pInv[6] * kXw + pInv[7] * kYw + pInv[8] * kZw;
    return {{
        p[0] * sr, p[1] * sg, p[2] * sb,
        p[3] * sr, p[4] * sg, p[5] * sb,
        p[6] * sr, p[7] * sg, p[8] * sb,
    }};
}

[[nodiscard]] Mat3 buildGamutToBt709FromPrimaries(ChromaticityXY r,
                                                  ChromaticityXY g,
                                                  ChromaticityXY b) noexcept {
    // ITU-R BT.709-6 primaries: R(0.640, 0.330), G(0.300, 0.600), B(0.150, 0.060), D65(0.3127, 0.3290)
    const std::array<double, 9> m709 =
        rgbToXyzD65({0.640, 0.330}, {0.300, 0.600}, {0.150, 0.060});
    const std::array<double, 9> xyzTo709 = invert3x3(m709);
    const std::array<double, 9> camToXyz = rgbToXyzD65(r, g, b);

    Mat3 out{};
    for (int row = 0; row < 3; ++row) {
        double rowSum = 0.0;
        std::array<double, 3> vals{};
        for (int col = 0; col < 3; ++col) {
            vals[col] = xyzTo709[row * 3 + 0] * camToXyz[0 * 3 + col] +
                        xyzTo709[row * 3 + 1] * camToXyz[1 * 3 + col] +
                        xyzTo709[row * 3 + 2] * camToXyz[2 * 3 + col];
            rowSum += vals[col];
        }
        const double invSum = (std::abs(rowSum) > 1e-12) ? (1.0 / rowSum) : 1.0;
        out.m[row * 3 + 0] = static_cast<float>(vals[0] * invSum);
        out.m[row * 3 + 1] = static_cast<float>(vals[1] * invSum);
        // Set third entry so float row sum is exact `1.0f` for neutral grey preservation
        out.m[row * 3 + 2] = 1.0f - (out.m[row * 3 + 0] + out.m[row * 3 + 1]);
    }
    return out;
}

[[nodiscard]] std::string normalizeToken(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (u >= 'A' && u <= 'Z') {
            out.push_back(static_cast<char>(u - 'A' + 'a'));
        } else if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || ch == '.' || ch == '-' ||
                   ch == '_' || ch == '/' || ch == ' ') {
            out.push_back(ch);
        }
    }
    // Trim leading/trailing spaces
    while (!out.empty() && out.front() == ' ') {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] std::string compactAlphaNum(std::string_view norm) {
    std::string out;
    out.reserve(norm.size());
    for (const char ch : norm) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
        }
    }
    return out;
}

[[nodiscard]] bool isColorMetadataKey(std::string_view rawKey) {
    const std::string k = compactAlphaNum(normalizeToken(rawKey));
    if (k.empty()) {
        return false;
    }
    // Reject generic descriptive, editorial, or muxer keys even if they happen to mention a log name.
    if (k == "title" || k == "comment" || k == "description" || k == "synopsis" ||
        k == "artist" || k == "author" || k == "album" || k == "filename" ||
        k == "encoder" || k == "handlername") {
        return false;
    }
    // Accept only dedicated camera/container colour, gamma, transfer, or camera-XML metadata keys.
    return k == "cutproinputcolorprofile" ||
           k == "capturegammaequation" ||
           k == "capturecolorprimaries" ||
           k == "colortransfer" ||
           k == "transfercharacteristics" ||
           k == "colorgamma" ||
           k == "colorgammasxs" ||
           k == "comarricameracolorgamma" ||
           k == "comarricameracolorgammasxs" ||
           k == "comapplequicktimecolortransfer" ||
           k == "comappleproappscolorspace" ||
           k == "companasonicsemiprometadata" ||
           k == "companasonicsemiprometadataxml" ||
           k == "cameracolorprofile" ||
           k == "cameracolormode" ||
           k == "colormode" ||
           k == "djicolormode" ||
           k == "fujifilmgamma" ||
           k == "fujifilmflog" ||
           k == "nikongamma" ||
           k == "nikonnlog" ||
           k == "canongamma" ||
           k == "canonlog" ||
           k == "djidlog" ||
           k == "gamma" ||
           k == "logprofile" ||
           k == "xml";
}

// Extracts `<Item name="AttrName" value="..."/>` from Sony NonRealTimeMeta XML.
[[nodiscard]] std::string extractXmlItemValue(std::string_view xml, std::string_view itemName) {
    const std::string needle = "name=\"" + std::string(itemName) + "\"";
    const std::size_t pos = xml.find(needle);
    if (pos == std::string_view::npos) {
        return {};
    }
    const std::size_t lineEnd = xml.find("/>", pos);
    if (lineEnd == std::string_view::npos || (lineEnd - pos) > 256U) {
        return {};
    }
    const std::string_view span = xml.substr(pos, lineEnd - pos);
    const std::size_t vPos = span.find("value=\"");
    if (vPos == std::string_view::npos) {
        return {};
    }
    const std::size_t start = vPos + 7U;
    const std::size_t end = span.find('"', start);
    if (end == std::string_view::npos) {
        return {};
    }
    return std::string(span.substr(start, end - start));
}

// Extracts `<Tag>...</Tag>` from Panasonic/vendor camera XML.
[[nodiscard]] std::string extractXmlElementText(std::string_view xml, std::string_view tagName) {
    const std::string open = "<" + std::string(tagName) + ">";
    const std::string close = "</" + std::string(tagName) + ">";
    const std::size_t p0 = xml.find(open);
    if (p0 == std::string_view::npos) {
        return {};
    }
    const std::size_t start = p0 + open.size();
    const std::size_t p1 = xml.find(close, start);
    if (p1 == std::string_view::npos || (p1 - start) > 128U) {
        return {};
    }
    return std::string(xml.substr(start, p1 - start));
}

[[nodiscard]] std::optional<InputColorProfile> matchUnambiguousProfileValue(
    std::string_view rawVal,
    std::string_view companionPrimaries) noexcept {
    const std::string norm = normalizeToken(rawVal);
    const std::string c = compactAlphaNum(norm);
    if (c.empty()) {
        return std::nullopt;
    }

    // Exact CutPro canonical IDs (except `auto`)
    if (const auto exact = parseInputColorProfile(norm);
        exact.has_value() && *exact != InputColorProfile::Auto) {
        return *exact;
    }

    // Reject known standard/HDR or unsupported/ambiguous curves immediately
    if (c == "rec709" || c == "bt709" || c == "itu709" || c == "srgb" ||
        c.find("hlg") != std::string::npos || c.find("pq") != std::string::npos ||
        c.find("st2084") != std::string::npos || c.find("slog2") != std::string::npos ||
        c.find("flog2c") != std::string::npos || c.find("dlogm") != std::string::npos) {
        return std::nullopt;
    }

    const std::string primC = compactAlphaNum(normalizeToken(companionPrimaries));

    // Sony S-Log3: requires explicit S-Gamut3.Cine vs S-Gamut3 identification
    if (c.find("slog3") != std::string::npos) {
        if (c.find("sgamut3cine") != std::string::npos ||
            primC.find("sgamut3cine") != std::string::npos) {
            return InputColorProfile::SonySLog3SGamut3Cine;
        }
        if (c.find("sgamut3") != std::string::npos ||
            primC == "sgamut3") {
            return InputColorProfile::SonySLog3SGamut3;
        }
        return std::nullopt; // Ambiguous gamut (e.g. BT.2020 or S-Gamut unspecified) -> let user choose
    }

    // Panasonic V-Log (reject V-Log L unless explicitly full V-Log)
    if (c == "vlog" || c == "panasonicvlog" || c == "vlogvgamut") {
        return InputColorProfile::PanasonicVLog;
    }

    // Canon Log 2 & Canon Log 3 (only match when Cinema Gamut or explicit C-Log2/3 without BT.709-only tag)
    if (c == "canonlog2" || c == "clog2" || c == "canonlog2cinemagamut") {
        if (primC == "bt709" || primC == "rec709") {
            return std::nullopt;
        }
        return InputColorProfile::CanonLog2;
    }
    if (c == "canonlog3" || c == "clog3" || c == "canonlog3cinemagamut") {
        if (primC == "bt709" || primC == "rec709") {
            return std::nullopt;
        }
        return InputColorProfile::CanonLog3;
    }

    // ARRI LogC4 & LogC3
    if (c.find("logc4") != std::string::npos || c == "arrilogc4") {
        return InputColorProfile::ArriLogC4;
    }
    if (c.find("logc3") != std::string::npos || c == "logc" || c == "arrilogc" ||
        c == "alexalogc" || c == "logcei800" || c == "logc3ei800") {
        return InputColorProfile::ArriLogC3;
    }

    // Fujifilm F-Log2 & F-Log
    if (c == "flog2" || c == "fujifilmflog2") {
        return InputColorProfile::FujifilmFLog2;
    }
    if (c == "flog" || c == "fujifilmflog") {
        return InputColorProfile::FujifilmFLog;
    }

    // Nikon N-Log
    if (c == "nlog" || c == "nikonnlog") {
        return InputColorProfile::NikonNLog;
    }

    // DJI D-Log (`dlogm` / `D-Log M` was already rejected above!)
    if (c == "dlog" || c == "djidlog" || c == "dlogdgamut") {
        return InputColorProfile::DjiDLog;
    }

    return std::nullopt;
}

} // namespace

std::span<const InputColorProfileInfo> allInputColorProfiles() noexcept {
    return kProfiles;
}

const InputColorProfileInfo& inputColorProfileInfo(InputColorProfile profile) noexcept {
    const auto idx = static_cast<std::size_t>(profile);
    if (idx < kProfiles.size()) {
        return kProfiles[idx];
    }
    return kProfiles[1]; // Rec709 fallback
}

std::string_view toString(InputColorProfile profile) noexcept {
    return inputColorProfileInfo(profile).id;
}

std::optional<InputColorProfile> parseInputColorProfile(std::string_view id) noexcept {
    for (const InputColorProfileInfo& info : kProfiles) {
        if (info.id == id) {
            return info.profile;
        }
    }
    return std::nullopt;
}

EvaluatedInputColor resolveEffectiveInputColor(
    InputColorProfile assetSetting,
    InputColorProfile detectedFromMetadata,
    const ClipInputColorSettings& clipSettings) noexcept {
    if (!clipSettings.enabled) {
        return EvaluatedInputColor{InputColorProfile::Rec709, 0.0f};
    }
    const InputColorProfile chosen = clipSettings.profileOverride.value_or(assetSetting);
    const InputColorProfile resolved =
        (chosen == InputColorProfile::Auto)
            ? (isLogColorProfile(detectedFromMetadata) ? detectedFromMetadata
                                                       : InputColorProfile::Rec709)
            : chosen;
    if (!isLogColorProfile(resolved)) {
        return EvaluatedInputColor{InputColorProfile::Rec709, 0.0f};
    }
    return EvaluatedInputColor{
        resolved,
        std::clamp(clipSettings.exposureEv, -6.0f, 6.0f),
    };
}

float decodeLogCurveToLinear(InputColorProfile profile, float encoded) noexcept {
    const double v = static_cast<double>(encoded);

    switch (inputColorProfileInfo(profile).curveId) {
        case LogTransferCurveId::SonySLog3: {
            // Official document: Sony Corporation,
            // "Technical Summary for S-Gamut3.Cine/S-Log3 and S-Gamut3/S-Log3", Ver. 1.00.
            // Anchor code values (10-bit full range): 0% = 95, 18% = 420, 90% = 598.
            constexpr double kCut = 171.2102946929 / 1023.0;
            if (v >= kCut) {
                return static_cast<float>(
                    std::pow(10.0, (v * 1023.0 - 420.0) / 261.5) * (0.18 + 0.01) - 0.01);
            }
            return static_cast<float>((v * 1023.0 - 95.0) * 0.01125000 /
                                      (171.2102946929 - 95.0));
        }

        case LogTransferCurveId::PanasonicVLog: {
            // Official document: Panasonic Corporation,
            // "VARICAM V-Log/V-Gamut" Reference Manual, Rev. 1.0.
            // Anchor code values (10-bit): 0% = 128, 18% = 433, 90% = 602.
            constexpr double kCut2 = 0.181;
            constexpr double kB = 0.00873;
            constexpr double kC = 0.241514;
            constexpr double kD = 0.598206;
            if (v < kCut2) {
                return static_cast<float>((v - 0.125) / 5.6);
            }
            return static_cast<float>(std::pow(10.0, (v - kD) / kC) - kB);
        }

        case LogTransferCurveId::CanonLog2: {
            // Official document: Canon Inc.,
            // "White Paper: Canon Log Gamma Curves (Description of the Canon Log, Canon Log 2
            // and Canon Log 3 Gamma Curves)" & ACES `IDT.Canon.CanonLog2_CinemaGamut`.
            // Note: Canon's curve variable `x` normalizes 90% white to `1.0` (`sceneLinear = 0.9 * x`).
            // Anchor code values (10-bit full range): 0% = 95 (9.29%), 18% = 407 (39.83%), 90% = 575 (56.23%).
            constexpr double kOffset = 0.092864125;
            constexpr double kSlope = 0.24136077;
            constexpr double kGain = 87.099375;
            double x = 0.0;
            if (v < kOffset) {
                x = -(std::pow(10.0, (kOffset - v) / kSlope) - 1.0) / kGain;
            } else {
                x = (std::pow(10.0, (v - kOffset) / kSlope) - 1.0) / kGain;
            }
            return static_cast<float>(0.9 * x);
        }

        case LogTransferCurveId::CanonLog3: {
            // Official document: Canon Inc.,
            // "White Paper: Canon Log Gamma Curves (Description of the Canon Log, Canon Log 2
            // and Canon Log 3 Gamma Curves)" & ACES `IDT.Canon.CanonLog3_CinemaGamut`.
            // Anchor code values (10-bit full range): 0% = 128 (12.51%), 18% = 351 (34.34%), 90% = 577 (56.45%).
            double x = 0.0;
            if (v < 0.097465473) {
                x = -(std::pow(10.0, (0.12783901 - v) / 0.36726845) - 1.0) / 14.98325;
            } else if (v <= 0.15277891) {
                x = (v - 0.12512219) / 1.9754798;
            } else {
                x = (std::pow(10.0, (v - 0.12240537) / 0.36726845) - 1.0) / 14.98325;
            }
            return static_cast<float>(0.9 * x);
        }

        case LogTransferCurveId::ArriLogC3: {
            // Official document: ARRI (Harald Brendel),
            // "ALEXA Log C Curve — Usage in VFX", Document Version 09-Mar-2017 (EI 800).
            // Anchor code values (10-bit): 0% = 95, 18% = 400, 90% = 572.
            constexpr double kCut = 0.010591;
            constexpr double kA = 5.555556;
            constexpr double kB = 0.052272;
            constexpr double kC = 0.247190;
            constexpr double kD = 0.385537;
            constexpr double kE = 5.367655;
            constexpr double kF = 0.092809;
            constexpr double kEncCut = kE * kCut + kF; // 0.1496582
            if (v > kEncCut) {
                return static_cast<float>((std::pow(10.0, (v - kD) / kC) - kB) / kA);
            }
            return static_cast<float>((v - kF) / kE);
        }

        case LogTransferCurveId::ArriLogC4: {
            // Official document: ARRI,
            // "ARRI LogC4 Logarithmic Color Space Specification", Document ID D5000013 (2022).
            // Anchor code values (10-bit): 0% = 95, 18% = 285 (27.84%), 90% = 428.
            constexpr double kA = (262144.0 - 16.0) / 117.45; // 2231.8263090676883
            constexpr double kB = (1023.0 - 95.0) / 1023.0;   // 928 / 1023
            constexpr double kC = 95.0 / 1023.0;
            // Exact closed-form `s` & `t` from Section 4.1 of D5000013:
            const double s =
                (7.0 * 0.69314718055994530942 * std::exp2(7.0 - 14.0 * kC / kB)) / (kA * kB);
            const double t = (std::exp2(14.0 * (-kC / kB) + 6.0) - 64.0) / kA;
            if (v >= 0.0) {
                return static_cast<float>((std::exp2(14.0 * (v - kC) / kB + 6.0) - 64.0) / kA);
            }
            return static_cast<float>(v * s + t);
        }

        case LogTransferCurveId::FujifilmFLog: {
            // Official document: FUJIFILM Corporation,
            // "F-Log Data Sheet Ver.1.0".
            // Anchor code values (10-bit full range): 0% = 95, 18% = 470, 90% = 705.
            constexpr double kCut2 = 0.100537775223865;
            constexpr double kA = 0.555556;
            constexpr double kB = 0.009468;
            constexpr double kC = 0.344676;
            constexpr double kD = 0.790453;
            constexpr double kE = 8.735631;
            constexpr double kF = 0.092864;
            if (v >= kCut2) {
                return static_cast<float>((std::pow(10.0, (v - kD) / kC) - kB) / kA);
            }
            return static_cast<float>((v - kF) / kE);
        }

        case LogTransferCurveId::FujifilmFLog2: {
            // Official document: FUJIFILM Corporation,
            // "F-Log2 Data Sheet Ver.1.0".
            // Anchor code values (10-bit full range): 0% = 95, 18% = 400, 90% = 570.
            constexpr double kCut2 = 0.100686685370811;
            constexpr double kA = 5.555556;
            constexpr double kB = 0.064829;
            constexpr double kC = 0.245281;
            constexpr double kD = 0.384316;
            constexpr double kE = 8.799461;
            constexpr double kF = 0.092864;
            if (v >= kCut2) {
                return static_cast<float>((std::pow(10.0, (v - kD) / kC) - kB) / kA);
            }
            return static_cast<float>((v - kF) / kE);
        }

        case LogTransferCurveId::NikonNLog: {
            // Official document: Nikon Corporation,
            // "N-Log Specification Document Version 1.0.0" (J35304R01).
            // Anchor code values (10-bit): 0% = 127, 18% = 372, 90% = 603.
            const double x = v * 1023.0;
            if (x < 452.0) {
                const double u = x / 650.0;
                return static_cast<float>(u * u * u - 0.0075);
            }
            return static_cast<float>(std::exp((x - 619.0) / 150.0));
        }

        case LogTransferCurveId::DjiDLog: {
            // Official document: SZ DJI Technology Co., Ltd.,
            // "White Paper on D-Log and D-Gamut", Ver. 1.0 (2017).
            // Anchor code values (10-bit): 0% = 95, 18% = 408, 90% = 586.
            if (v <= 0.14) {
                return static_cast<float>((v - 0.0929) / 6.025);
            }
            return static_cast<float>((std::pow(10.0, (v - 0.584555) / 0.256663) - 0.0108) /
                                      0.9892);
        }

        case LogTransferCurveId::None:
        default:
            return encoded;
    }
}

Vec3 decodeLogCurveToLinear(InputColorProfile profile, const Vec3& encoded) noexcept {
    if (!isLogColorProfile(profile)) {
        return encoded;
    }
    return Vec3{
        decodeLogCurveToLinear(profile, encoded.x),
        decodeLogCurveToLinear(profile, encoded.y),
        decodeLogCurveToLinear(profile, encoded.z),
    };
}

float encodeLinearToLogCurve(InputColorProfile profile, float sceneLinear) noexcept {
    const double r = static_cast<double>(sceneLinear);

    switch (inputColorProfileInfo(profile).curveId) {
        case LogTransferCurveId::SonySLog3: {
            // Sony "Technical Summary for S-Gamut3.Cine/S-Log3 and S-Gamut3/S-Log3", Ver. 1.00
            if (r >= 0.01125000) {
                return static_cast<float>(
                    (420.0 + std::log10((r + 0.01) / (0.18 + 0.01)) * 261.5) / 1023.0);
            }
            return static_cast<float>(
                (r * (171.2102946929 - 95.0) / 0.01125000 + 95.0) / 1023.0);
        }

        case LogTransferCurveId::PanasonicVLog: {
            // Panasonic "VARICAM V-Log/V-Gamut" Reference Manual, Rev. 1.0
            if (r < 0.01) {
                return static_cast<float>(5.6 * r + 0.125);
            }
            return static_cast<float>(0.241514 * std::log10(r + 0.00873) + 0.598206);
        }

        case LogTransferCurveId::CanonLog2: {
            // Canon "White Paper: Canon Log Gamma Curves" (`x = sceneLinear / 0.9`)
            const double x = r / 0.9;
            if (x < 0.0) {
                return static_cast<float>(-0.24136077 * std::log10(1.0 - 87.099375 * x) +
                                          0.092864125);
            }
            return static_cast<float>(0.24136077 * std::log10(87.099375 * x + 1.0) + 0.092864125);
        }

        case LogTransferCurveId::CanonLog3: {
            // Canon "White Paper: Canon Log Gamma Curves" (`x = sceneLinear / 0.9`)
            const double x = r / 0.9;
            if (x < -0.014) {
                return static_cast<float>(-0.36726845 * std::log10(1.0 - 14.98325 * x) +
                                          0.12783901);
            }
            if (x <= 0.014) {
                return static_cast<float>(1.9754798 * x + 0.12512219);
            }
            return static_cast<float>(0.36726845 * std::log10(14.98325 * x + 1.0) + 0.12240537);
        }

        case LogTransferCurveId::ArriLogC3: {
            // ARRI "ALEXA Log C Curve — Usage in VFX" (09-Mar-2017, EI 800)
            if (r > 0.010591) {
                return static_cast<float>(0.247190 * std::log10(5.555556 * r + 0.052272) +
                                          0.385537);
            }
            return static_cast<float>(5.367655 * r + 0.092809);
        }

        case LogTransferCurveId::ArriLogC4: {
            // ARRI "ARRI LogC4 Logarithmic Color Space Specification", D5000013 (2022)
            constexpr double kA = (262144.0 - 16.0) / 117.45;
            constexpr double kB = (1023.0 - 95.0) / 1023.0;
            constexpr double kC = 95.0 / 1023.0;
            const double s =
                (7.0 * 0.69314718055994530942 * std::exp2(7.0 - 14.0 * kC / kB)) / (kA * kB);
            const double t = (std::exp2(14.0 * (-kC / kB) + 6.0) - 64.0) / kA;
            if (r >= t) {
                return static_cast<float>((std::log2(kA * r + 64.0) - 6.0) / 14.0 * kB + kC);
            }
            return static_cast<float>((r - t) / s);
        }

        case LogTransferCurveId::FujifilmFLog: {
            // FUJIFILM "F-Log Data Sheet Ver.1.0"
            if (r >= 0.00089) {
                return static_cast<float>(0.344676 * std::log10(0.555556 * r + 0.009468) +
                                          0.790453);
            }
            return static_cast<float>(8.735631 * r + 0.092864);
        }

        case LogTransferCurveId::FujifilmFLog2: {
            // FUJIFILM "F-Log2 Data Sheet Ver.1.0"
            if (r >= 0.000889) {
                return static_cast<float>(0.245281 * std::log10(5.555556 * r + 0.064829) +
                                          0.384316);
            }
            return static_cast<float>(8.799461 * r + 0.092864);
        }

        case LogTransferCurveId::NikonNLog: {
            // Nikon "N-Log Specification Document Version 1.0.0" (J35304R01)
            if (r < 0.328) {
                const double clamped = std::max(0.0, r + 0.0075);
                return static_cast<float>(650.0 * std::cbrt(clamped) / 1023.0);
            }
            return static_cast<float>((150.0 * std::log(r) + 619.0) / 1023.0);
        }

        case LogTransferCurveId::DjiDLog: {
            // DJI "White Paper on D-Log and D-Gamut", Ver. 1.0 (2017)
            if (r <= 0.0078) {
                return static_cast<float>(6.025 * r + 0.0929);
            }
            return static_cast<float>(std::log10(r * 0.9892 + 0.0108) * 0.256663 + 0.584555);
        }

        case LogTransferCurveId::None:
        default:
            return sceneLinear;
    }
}

Vec3 encodeLinearToLogCurve(InputColorProfile profile, const Vec3& sceneLinear) noexcept {
    if (!isLogColorProfile(profile)) {
        return sceneLinear;
    }
    return Vec3{
        encodeLinearToLogCurve(profile, sceneLinear.x),
        encodeLinearToLogCurve(profile, sceneLinear.y),
        encodeLinearToLogCurve(profile, sceneLinear.z),
    };
}

Mat3 gamutToRec709Matrix(InputColorProfile profile) noexcept {
    // Cached static CIE 1931 / official published matrices (all share D65 `(0.3127, 0.3290)` white
    // point, so zero chromatic adaptation guesswork is needed and every row sums to exact `1.0f`).
    switch (profile) {
        case InputColorProfile::SonySLog3SGamut3: {
            // Sony "Technical Summary for S-Gamut3.Cine/S-Log3 and S-Gamut3/S-Log3", Ver. 1.00:
            // S-Gamut3 primaries R(0.730, 0.280), G(0.140, 0.855), B(0.100, -0.050), D65(0.3127, 0.3290)
            static const Mat3 kM =
                buildGamutToBt709FromPrimaries({0.730, 0.280}, {0.140, 0.855}, {0.100, -0.050});
            return kM;
        }

        case InputColorProfile::SonySLog3SGamut3Cine: {
            // Sony "Technical Summary for S-Gamut3.Cine/S-Log3 and S-Gamut3/S-Log3", Ver. 1.00:
            // S-Gamut3.Cine primaries R(0.766, 0.275), G(0.225, 0.800), B(0.089, -0.087), D65(0.3127, 0.3290)
            static const Mat3 kM =
                buildGamutToBt709FromPrimaries({0.766, 0.275}, {0.225, 0.800}, {0.089, -0.087});
            return kM;
        }

        case InputColorProfile::PanasonicVLog: {
            // Panasonic "VARICAM V-Log/V-Gamut" Reference Manual, Rev. 1.0 (Section 4, V-Gamut -> BT.709):
            // R(0.730, 0.280), G(0.165, 0.840), B(0.100, -0.030), D65(0.3127, 0.3290)
            return Mat3{{
                 1.806576f, -0.695697f, -0.110879f,
                -0.170090f,  1.305955f, -0.135865f,
                -0.025206f, -0.154468f,  1.179674f,
            }};
        }

        case InputColorProfile::CanonLog2:
        case InputColorProfile::CanonLog3: {
            // Canon Cinema EOS Cinema Gamut specification / ACES `IDT.Canon.CinemaGamut`:
            // Cinema Gamut primaries R(0.7400, 0.2700), G(0.1700, 1.1400), B(0.0800, -0.1000), D65(0.3127, 0.3290)
            static const Mat3 kM =
                buildGamutToBt709FromPrimaries({0.7400, 0.2700}, {0.1700, 1.1400}, {0.0800, -0.1000});
            return kM;
        }

        case InputColorProfile::ArriLogC3: {
            // ARRI "ALEXA Log C Curve — Usage in VFX" (09-Mar-2017), ARRI Wide Gamut 3 -> ITU-R BT.709:
            // R(0.6840, 0.3130), G(0.2210, 0.8480), B(0.0861, -0.1020), D65(0.3127, 0.3290)
            return Mat3{{
                 1.617523f, -0.537287f, -0.080236f,
                -0.070573f,  1.334613f, -0.264040f,
                -0.021102f, -0.226954f,  1.248056f,
            }};
        }

        case InputColorProfile::ArriLogC4: {
            // ARRI "ARRI LogC4 Logarithmic Color Space Specification", D5000013 (2022):
            // ARRI Wide Gamut 4 primaries R(0.7347, 0.2653), G(0.1424, 0.8576), B(0.0991, -0.0308), D65(0.3127, 0.3290)
            static const Mat3 kM =
                buildGamutToBt709FromPrimaries({0.7347, 0.2653}, {0.1424, 0.8576}, {0.0991, -0.0308});
            return kM;
        }

        case InputColorProfile::FujifilmFLog:
        case InputColorProfile::FujifilmFLog2:
        case InputColorProfile::NikonNLog: {
            // FUJIFILM "F-Log / F-Log2 Data Sheet Ver.1.0" (F-Gamut == ITU-R BT.2020) and
            // Nikon "N-Log Specification Document Version 1.0.0" (ITU-R BT.2020) + ITU-R BT.2087:
            // BT.2020 primaries R(0.708, 0.292), G(0.170, 0.797), B(0.131, 0.046), D65(0.3127, 0.3290)
            static const Mat3 kM =
                buildGamutToBt709FromPrimaries({0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046});
            return kM;
        }

        case InputColorProfile::DjiDLog: {
            // DJI "White Paper on D-Log and D-Gamut", Ver. 1.0 (Section 2.3, D-Gamut -> Rec.709):
            // D-Gamut primaries R(0.71, 0.31), G(0.21, 0.88), B(0.09, -0.08), D65(0.3127, 0.3290)
            return Mat3{{
                 1.6746f, -0.5797f, -0.0949f,
                -0.0981f,  1.3340f, -0.2359f,
                -0.0410f, -0.2430f,  1.2840f,
            }};
        }

        case InputColorProfile::Auto:
        case InputColorProfile::Rec709:
        default:
            return Mat3{};
    }
}

Vec3 compressOutOfGamutRec709(const Vec3& linear709) noexcept {
    const float minC = std::min({linear709.x, linear709.y, linear709.z});
    if (minC >= 0.0f) {
        return linear709;
    }
    const float luma = 0.2126f * linear709.x + 0.7152f * linear709.y + 0.0722f * linear709.z;
    if (luma <= 0.00001f) {
        return Vec3{
            std::max(0.0f, linear709.x),
            std::max(0.0f, linear709.y),
            std::max(0.0f, linear709.z),
        };
    }
    const float scale = luma / (luma - minC);
    return Vec3{
        std::max(0.0f, luma + (linear709.x - luma) * scale),
        std::max(0.0f, luma + (linear709.y - luma) * scale),
        std::max(0.0f, luma + (linear709.z - luma) * scale),
    };
}

float applyHighlightRollOffScalar(float linearVal) noexcept {
    const float x = std::max(0.0f, linearVal);
    if (x <= 0.5f) {
        return x;
    }
    // C1-smooth rational shoulder: at `x = 0.5`, value is `0.5` and derivative is `0.25 / 0.25 = 1.0`;
    // as `x -> +inf`, value smoothly approaches `1.0`.
    return 1.0f - (0.25f / x);
}

Vec3 applyHighlightRollOff(const Vec3& linear709) noexcept {
    const Vec3 pos{
        std::max(0.0f, linear709.x),
        std::max(0.0f, linear709.y),
        std::max(0.0f, linear709.z),
    };
    const float peak = std::max({pos.x, pos.y, pos.z});
    if (peak <= 0.5f) {
        return pos;
    }
    const float rolledPeak = applyHighlightRollOffScalar(peak);
    const float ratio = rolledPeak / peak;
    const Vec3 huePreserved{pos.x * ratio, pos.y * ratio, pos.z * ratio};
    const Vec3 perChannel{
        applyHighlightRollOffScalar(pos.x),
        applyHighlightRollOffScalar(pos.y),
        applyHighlightRollOffScalar(pos.z),
    };
    return Vec3{
        huePreserved.x * 0.75f + perChannel.x * 0.25f,
        huePreserved.y * 0.75f + perChannel.y * 0.25f,
        huePreserved.z * 0.75f + perChannel.z * 0.25f,
    };
}

float encodeRec709Oetf(float linearVal) noexcept {
    // Official document: Recommendation ITU-R BT.709-6, Section 1.2 (Opto-electronic conversion).
    const float l = std::clamp(linearVal, 0.0f, 1.0f);
    if (l < 0.018f) {
        return 4.5f * l;
    }
    return std::clamp(1.099f * std::pow(l, 0.45f) - 0.099f, 0.0f, 1.0f);
}

Vec3 encodeRec709Oetf(const Vec3& linear709) noexcept {
    return Vec3{
        encodeRec709Oetf(linear709.x),
        encodeRec709Oetf(linear709.y),
        encodeRec709Oetf(linear709.z),
    };
}

Vec3 evaluateInputColorTransform(const Vec3& encodedRgb,
                                 InputColorProfile profile,
                                 float exposureEv) noexcept {
    if (!isLogColorProfile(profile)) {
        return encodedRgb;
    }
    Vec3 sceneLin = decodeLogCurveToLinear(profile, encodedRgb);
    if (std::abs(exposureEv) > 1e-6f) {
        const float gain = std::exp2(std::clamp(exposureEv, -6.0f, 6.0f));
        sceneLin = Vec3{sceneLin.x * gain, sceneLin.y * gain, sceneLin.z * gain};
    }
    const Vec3 rec709Lin = gamutToRec709Matrix(profile).multiply(sceneLin);
    const Vec3 inGamut = compressOutOfGamutRec709(rec709Lin);
    const Vec3 rolled = applyHighlightRollOff(inGamut);
    return encodeRec709Oetf(rolled);
}

InputColorProfile detectLogProfileFromMetadata(
    std::span<const std::pair<std::string, std::string>> metadataTags,
    std::string_view embeddedXml) noexcept {
    // 1. Gather any companion primaries hint from recognized colour/primaries tags or Sony XML
    std::string primariesHint;
    for (const auto& [k, v] : metadataTags) {
        const std::string ck = compactAlphaNum(normalizeToken(k));
        if (ck == "capturecolorprimaries" || ck == "colorprimaries" ||
            ck == "comarricameracolorprimaries" || ck == "cameracolorgamut") {
            primariesHint = v;
            break;
        }
    }
    if (primariesHint.empty() && !embeddedXml.empty()) {
        primariesHint = extractXmlItemValue(embeddedXml, "CaptureColorPrimaries");
    }

    // 2. Check recognized container / stream colour metadata tags
    for (const auto& [k, v] : metadataTags) {
        if (!isColorMetadataKey(k)) {
            continue;
        }
        if (v.find("<NonRealTimeMeta") != std::string::npos ||
            v.find("<ClipMain") != std::string::npos ||
            v.find("<Gamma>") != std::string::npos ||
            v.find("CaptureGammaEquation") != std::string::npos) {
            const std::string xmlPrim =
                primariesHint.empty() ? extractXmlItemValue(v, "CaptureColorPrimaries")
                                      : primariesHint;
            if (const std::string sg = extractXmlItemValue(v, "CaptureGammaEquation"); !sg.empty()) {
                if (const auto m = matchUnambiguousProfileValue(sg, xmlPrim);
                    m.has_value() && isLogColorProfile(*m)) {
                    return *m;
                }
            }
            if (const std::string pg = extractXmlElementText(v, "Gamma"); !pg.empty()) {
                if (const auto m = matchUnambiguousProfileValue(pg, xmlPrim);
                    m.has_value() && isLogColorProfile(*m)) {
                    return *m;
                }
            }
            continue;
        }
        if (const auto matched = matchUnambiguousProfileValue(v, primariesHint);
            matched.has_value() && isLogColorProfile(*matched)) {
            return *matched;
        }
    }

    // 3. Check embedded camera XML (`Sony NonRealTimeMeta` / `Panasonic Semi-Pro XML`)
    if (!embeddedXml.empty()) {
        const std::string sonyGamma = extractXmlItemValue(embeddedXml, "CaptureGammaEquation");
        if (!sonyGamma.empty()) {
            if (const auto matched = matchUnambiguousProfileValue(sonyGamma, primariesHint);
                matched.has_value() && isLogColorProfile(*matched)) {
                return *matched;
            }
        }
        const std::string panGamma = extractXmlElementText(embeddedXml, "Gamma");
        if (!panGamma.empty()) {
            if (const auto matched = matchUnambiguousProfileValue(panGamma, primariesHint);
                matched.has_value() && isLogColorProfile(*matched)) {
                return *matched;
            }
        }
    }

    return InputColorProfile::Rec709;
}

} // namespace cutpro::core
