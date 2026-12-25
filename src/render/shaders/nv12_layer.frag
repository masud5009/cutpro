#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform LayerUniforms {
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;         // x=left, y=top, z=right, w=bottom
    vec4 colorParams;      // x=layerMode(0=YUV,1=Solid), y=isP010(0/1), z=matrixId(0=601,1=709,2=2020), w=isFullRange(0/1)
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuadrant, z=flipSampleY, w=hasAlphaMatte(0/1)
    vec4 solidColor;
    vec4 extraParams0;     // x=matteFeather(0..1), y=matteEdgeExpand(-1..+1), z=matteInvW, w=matteInvH
    vec4 extraParams1;     // x=matteInvert(0/1), y=isPreRasterizedUserMask(0/1), zw=unused
    vec4 gradeWheelLift;   // xyz = gamutToRec709 row 0 when gradeDetail.x >= 0.5
    vec4 gradeWheelGamma;  // xyz = gamutToRec709 row 1 when gradeDetail.x >= 0.5
    vec4 gradeWheelGain;   // xyz = gamutToRec709 row 2 when gradeDetail.x >= 0.5
    vec4 gradeWheelOffset;
    vec4 gradeLutMin;
    vec4 gradeLutMax;
    vec4 perspective3D;
    vec4 gradeHsl[8];
    vec4 gradeDetail;      // x = logCurveId (0=Rec.709 bypass, 1..10=camera log), y = exp2(exposureEv)
} ubo;

layout(binding = 1) uniform sampler2D uTexY;
layout(binding = 2) uniform sampler2D uTexUV;
layout(binding = 3) uniform sampler2D uTexMatte;

const vec3 kLuma709 = vec3(0.2126, 0.7152, 0.0722);

float evaluateAlphaMatte(vec2 uv) {
    float feather = clamp(ubo.extraParams0.x, 0.0, 1.0);
    float edgeExpand = clamp(ubo.extraParams0.y, -1.0, 1.0);
    vec2 texelStep = max(ubo.extraParams0.zw, vec2(1.0 / 4096.0));
    bool invertMatte = (ubo.extraParams1.x > 0.5);

    float matteA;
    if (feather <= 0.0005 && abs(edgeExpand) <= 0.0005) {
        matteA = texture(uTexMatte, uv).r;
    } else {
        // Spatial 5x5 tent-weighted neighborhood across `±spatialSpanPx` texels so both
        // `edgeExpand` (choke/expand) and `feather` produce smooth multi-pixel edge ramps.
        float spatialSpanPx = max(feather * 12.0, abs(edgeExpand) * 6.0);
        vec2 stepUv = texelStep * (spatialSpanPx * 0.5);

        const float w1d[5] = float[5](1.0, 2.0, 3.0, 2.0, 1.0);
        float acc = 0.0;
        float wSum = 0.0;
        for (int dy = -2; dy <= 2; ++dy) {
            float wy = w1d[dy + 2];
            for (int dx = -2; dx <= 2; ++dx) {
                float w = wy * w1d[dx + 2];
                vec2 suv = clamp(uv + vec2(float(dx), float(dy)) * stepUv, 0.0, 1.0);
                acc += texture(uTexMatte, suv).r * w;
                wSum += w;
            }
        }
        matteA = acc / wSum;

        if (feather > 0.0005) {
            float center = clamp(0.5 - 0.35 * edgeExpand, 0.08, 0.92);
            float halfW = clamp(0.06 + 0.88 * feather, 0.06, 0.50);
            matteA = smoothstep(max(0.0, center - halfW), min(1.0, center + halfW), matteA);
        } else {
            float center = clamp(0.5 - 0.40 * edgeExpand, 0.05, 0.95);
            matteA = smoothstep(max(0.0, center - 0.08), min(1.0, center + 0.08), matteA);
        }
    }

    if (invertMatte) {
        matteA = 1.0 - matteA;
    }
    return clamp(matteA, 0.0, 1.0);
}

vec3 yuvToRgbUnclamped(float y, float cb, float cr, int matrixId) {
    vec3 rgb;
    if (matrixId == 0) {
        rgb.r = y + 1.402 * cr;
        rgb.g = y - 0.344136286 * cb - 0.714136286 * cr;
        rgb.b = y + 1.772 * cb;
    } else if (matrixId == 2) {
        rgb.r = y + 1.4746 * cr;
        rgb.g = y - 0.164553127 * cb - 0.571353127 * cr;
        rgb.b = y + 1.8814 * cb;
    } else {
        rgb.r = y + 1.5748 * cr;
        rgb.g = y - 0.187324273 * cb - 0.468124273 * cr;
        rgb.b = y + 1.8556 * cb;
    }
    return rgb;
}

vec3 yuvToRgb(float y, float cb, float cr, int matrixId) {
    return clamp(yuvToRgbUnclamped(y, cb, cr, matrixId), 0.0, 1.0);
}

// Official camera log-to-scene-linear inverse curves (matching `core::decodeLogCurveToLinear`):
// 1 = Sony S-Log3 ("Technical Summary for S-Gamut3.Cine/S-Log3 and S-Gamut3/S-Log3", Ver. 1.00)
// 2 = Panasonic V-Log ("VARICAM V-Log/V-Gamut" Reference Manual, Rev. 1.0)
// 3 = Canon Log 2 ("White Paper: Canon Log Gamma Curves")
// 4 = Canon Log 3 ("White Paper: Canon Log Gamma Curves")
// 5 = ARRI LogC3 EI 800 ("ALEXA Log C Curve - Usage in VFX", 09-Mar-2017)
// 6 = ARRI LogC4 ("ARRI LogC4 Logarithmic Color Space Specification", D5000013)
// 7 = Fujifilm F-Log ("F-Log Data Sheet Ver.1.0")
// 8 = Fujifilm F-Log2 ("F-Log2 Data Sheet Ver.1.0")
// 9 = Nikon N-Log ("N-Log Specification Document Version 1.0.0", J35304R01)
// 10 = DJI D-Log ("White Paper on D-Log and D-Gamut", Ver. 1.0)
float decodeLogChannel(int curveId, float v) {
    if (curveId == 1) {
        const float kCut = 171.2102947 / 1023.0;
        if (v >= kCut) {
            return pow(10.0, (v * 1023.0 - 420.0) / 261.5) * 0.19 - 0.01;
        }
        return (v * 1023.0 - 95.0) * 0.01125 / (171.2102947 - 95.0);
    }
    if (curveId == 2) {
        if (v < 0.181) {
            return (v - 0.125) / 5.6;
        }
        return pow(10.0, (v - 0.598206) / 0.241514) - 0.00873;
    }
    if (curveId == 3) {
        float x = (v < 0.092864125)
                      ? -(pow(10.0, (0.092864125 - v) / 0.24136077) - 1.0) / 87.099375
                      : (pow(10.0, (v - 0.092864125) / 0.24136077) - 1.0) / 87.099375;
        return 0.9 * x;
    }
    if (curveId == 4) {
        float x;
        if (v < 0.097465473) {
            x = -(pow(10.0, (0.12783901 - v) / 0.36726845) - 1.0) / 14.98325;
        } else if (v <= 0.15277891) {
            x = (v - 0.12512219) / 1.9754798;
        } else {
            x = (pow(10.0, (v - 0.12240537) / 0.36726845) - 1.0) / 14.98325;
        }
        return 0.9 * x;
    }
    if (curveId == 5) {
        if (v > 0.1496582) {
            return (pow(10.0, (v - 0.385537) / 0.247190) - 0.052272) / 5.555556;
        }
        return (v - 0.092809) / 5.367655;
    }
    if (curveId == 6) {
        const float kA = 2231.826309;
        const float kB = 928.0 / 1023.0;
        const float kC = 95.0 / 1023.0;
        if (v >= 0.0) {
            return (exp2(14.0 * (v - kC) / kB + 6.0) - 64.0) / kA;
        }
        return v * 0.1135972086 - 0.0180569961;
    }
    if (curveId == 7) {
        if (v >= 0.100537775) {
            return (pow(10.0, (v - 0.790453) / 0.344676) - 0.009468) / 0.555556;
        }
        return (v - 0.092864) / 8.735631;
    }
    if (curveId == 8) {
        if (v >= 0.100686685) {
            return (pow(10.0, (v - 0.384316) / 0.245281) - 0.064829) / 5.555556;
        }
        return (v - 0.092864) / 8.799461;
    }
    if (curveId == 9) {
        float x = v * 1023.0;
        if (x < 452.0) {
            float u = x / 650.0;
            return u * u * u - 0.0075;
        }
        return exp((x - 619.0) / 150.0);
    }
    if (curveId == 10) {
        if (v <= 0.14) {
            return (v - 0.0929) / 6.025;
        }
        return (pow(10.0, (v - 0.584555) / 0.256663) - 0.0108) / 0.9892;
    }
    return v;
}

float rollOffScalar(float x) {
    float p = max(0.0, x);
    return (p <= 0.5) ? p : (1.0 - 0.25 / p);
}

vec3 convertInputLogToRec709(vec3 logRgb, int curveId, float exposureGain) {
    // 1. Log -> Scene-Linear (+ pre-conversion exposure adjustment)
    vec3 sceneLin = vec3(
        decodeLogChannel(curveId, logRgb.r),
        decodeLogChannel(curveId, logRgb.g),
        decodeLogChannel(curveId, logRgb.b)) * exposureGain;

    // 2. Camera Wide Gamut -> Linear ITU-R BT.709 + constant-luminance gamut compression
    vec3 lin709 = vec3(
        dot(ubo.gradeWheelLift.xyz, sceneLin),
        dot(ubo.gradeWheelGamma.xyz, sceneLin),
        dot(ubo.gradeWheelGain.xyz, sceneLin));
    float minC = min(min(lin709.r, lin709.g), lin709.b);
    if (minC < 0.0) {
        float y = dot(lin709, kLuma709);
        if (y > 0.00001) {
            lin709 = max(vec3(0.0), vec3(y) + (lin709 - vec3(y)) * (y / (y - minC)));
        } else {
            lin709 = max(lin709, vec3(0.0));
        }
    }

    // 3. Smooth C1 Highlight Roll-Off
    vec3 pos = max(lin709, vec3(0.0));
    float peak = max(max(pos.r, pos.g), pos.b);
    vec3 rolled = pos;
    if (peak > 0.5) {
        float rolledPeak = rollOffScalar(peak);
        vec3 huePreserved = pos * (rolledPeak / peak);
        vec3 perCh = vec3(rollOffScalar(pos.r), rollOffScalar(pos.g), rollOffScalar(pos.b));
        rolled = mix(huePreserved, perCh, 0.25);
    }

    // 4. ITU-R BT.709-6 OETF Curve
    vec3 out709;
    out709.r = (rolled.r < 0.018) ? (4.5 * rolled.r) : (1.099 * pow(rolled.r, 0.45) - 0.099);
    out709.g = (rolled.g < 0.018) ? (4.5 * rolled.g) : (1.099 * pow(rolled.g, 0.45) - 0.099);
    out709.b = (rolled.b < 0.018) ? (4.5 * rolled.b) : (1.099 * pow(rolled.b, 0.45) - 0.099);
    return clamp(out709, 0.0, 1.0);
}

vec2 mirrorReflectUv01(vec2 uv) {
    vec2 m = mod(abs(uv), 2.0);
    return clamp(1.0 - abs(1.0 - m), 0.0, 1.0);
}

void main() {
    float minU = clamp(ubo.cropRect.x, 0.0, 1.0);
    float minV = clamp(ubo.cropRect.y, 0.0, 1.0);
    float maxU = clamp(1.0 - ubo.cropRect.z, 0.0, 1.0);
    float maxV = clamp(1.0 - ubo.cropRect.w, 0.0, 1.0);

    if (vOrientedUV.x < minU || vOrientedUV.x > maxU ||
        vOrientedUV.y < minV || vOrientedUV.y > maxV) {
        fragColor = vec4(0.0);
        return;
    }

    int layerMode = int(ubo.colorParams.x + 0.5);
    vec3 rgb;
    float baseAlpha = 1.0;

    if (layerMode == 1) {
        rgb = clamp(ubo.solidColor.rgb, 0.0, 1.0);
        baseAlpha = clamp(ubo.solidColor.a, 0.0, 1.0);
    } else {
        vec2 uv = (ubo.extraParams1.z > 1.0005)
                      ? mirrorReflectUv01(vec2(0.5) + (vSampleUV - vec2(0.5)) * ubo.extraParams1.z)
                      : clamp(vSampleUV, 0.0, 1.0);
        float rawY = texture(uTexY, uv).r;
        vec2 rawUV = texture(uTexUV, uv).rg;

        bool isP010 = (ubo.colorParams.y > 0.5);
        bool isFullRange = (ubo.colorParams.w > 0.5);
        int matrixId = int(ubo.colorParams.z + 0.5);
        int logCurveId = int(ubo.gradeDetail.x + 0.5);

        float yNorm;
        float cbNorm;
        float crNorm;

        if (isP010) {
            float y16 = rawY * 65535.0;
            vec2 uv16 = rawUV * 65535.0;
            if (isFullRange) {
                yNorm = (logCurveId > 0) ? (y16 / 65472.0) : clamp(y16 / 65472.0, 0.0, 1.0);
                cbNorm = (uv16.x - 32768.0) / 65472.0;
                crNorm = (uv16.y - 32768.0) / 65472.0;
            } else {
                float yScaled = (y16 - 4096.0) / 56064.0;
                yNorm = (logCurveId > 0) ? yScaled : clamp(yScaled, 0.0, 1.0);
                cbNorm = (uv16.x - 32768.0) / 57344.0;
                crNorm = (uv16.y - 32768.0) / 57344.0;
            }
        } else {
            if (isFullRange) {
                yNorm = (logCurveId > 0) ? rawY : clamp(rawY, 0.0, 1.0);
                cbNorm = rawUV.x - (128.0 / 255.0);
                crNorm = rawUV.y - (128.0 / 255.0);
            } else {
                float yScaled = (rawY - (16.0 / 255.0)) * (255.0 / 219.0);
                yNorm = (logCurveId > 0) ? yScaled : clamp(yScaled, 0.0, 1.0);
                cbNorm = (rawUV.x - (128.0 / 255.0)) * (255.0 / 224.0);
                crNorm = (rawUV.y - (128.0 / 255.0)) * (255.0 / 224.0);
            }
        }

        if (logCurveId > 0) {
            vec3 rawLogRgb = yuvToRgbUnclamped(yNorm, cbNorm, crNorm, matrixId);
            rgb = convertInputLogToRec709(rawLogRgb, logCurveId, ubo.gradeDetail.y);
        } else {
            rgb = yuvToRgb(yNorm, cbNorm, crNorm, matrixId);
        }
        if (ubo.opacityAndOrient.w > 0.5 && ubo.extraParams1.y < 0.5) {
            baseAlpha *= evaluateAlphaMatte(uv);
        }
    }

    if (ubo.opacityAndOrient.w > 0.5 && ubo.extraParams1.y > 0.5) {
        baseAlpha *= clamp(texture(uTexMatte, clamp(vOrientedUV, 0.0, 1.0)).r, 0.0, 1.0);
    }

    float outAlpha = clamp(baseAlpha * ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = vec4(rgb * outAlpha, outAlpha);
}
