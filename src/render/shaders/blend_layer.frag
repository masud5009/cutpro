#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Premiere Pro / W3C / ISO 32000-1 26-Mode Blend Compositor (`blend_layer.frag`):
// - colorParams.x:      `BlendMode` enum integer `0..25`
// - colorParams.y:      `1.0` for Adjustment Layer backdrop replacement, `0.0` for normal Porter-Duff + W3C blend
// - opacityAndOrient.x: `extraOpacity` (`[0.0 .. 1.0]`)
// - opacityAndOrient.z: `flipSampleY` (`0.0` or `1.0`)
// Executed with hardware blending disabled (`One / Zero` overwrite) into `nextAccumTex`.
layout(std140, binding = 0) uniform LayerUniforms {
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;
    vec4 colorParams;
    vec4 opacityAndOrient;
    vec4 solidColor;
    vec4 extraParams0;
    vec4 extraParams1;
    vec4 gradeWheelLift;
    vec4 gradeWheelGamma;
    vec4 gradeWheelGain;
    vec4 gradeWheelOffset;
    vec4 gradeLutMin;
    vec4 gradeLutMax;
    vec4 perspective3D;
    vec4 gradeHsl[8];
    vec4 gradeDetail;
} ubo;

layout(binding = 1) uniform sampler2D uTexSrc;
layout(binding = 2) uniform sampler2D uTexBackdrop;
layout(binding = 3) uniform sampler2D uTexUnused;

float sepColorBurn(float cb, float cs) {
    if (cb >= 0.999999) {
        return 1.0;
    }
    if (cs <= 0.000001) {
        return 0.0;
    }
    return 1.0 - min(1.0, (1.0 - cb) / cs);
}

float sepColorDodge(float cb, float cs) {
    if (cb <= 0.000001) {
        return 0.0;
    }
    if (cs >= 0.999999) {
        return 1.0;
    }
    return min(1.0, cb / (1.0 - cs));
}

float sepScreen(float cb, float cs) {
    return cb + cs - cb * cs;
}

float sepHardLight(float cb, float cs) {
    if (cs <= 0.5) {
        return 2.0 * cb * cs;
    }
    return sepScreen(cb, 2.0 * cs - 1.0);
}

float sepSoftLight(float cb, float cs) {
    if (cs <= 0.5) {
        return cb - (1.0 - 2.0 * cs) * cb * (1.0 - cb);
    }
    float d = (cb <= 0.25) ? (((16.0 * cb - 12.0) * cb + 4.0) * cb) : sqrt(max(0.0, cb));
    return cb + (2.0 * cs - 1.0) * (d - cb);
}

float sepVividLight(float cb, float cs) {
    if (cs <= 0.5) {
        return sepColorBurn(cb, 2.0 * cs);
    }
    return sepColorDodge(cb, 2.0 * cs - 1.0);
}

float sepPinLight(float cb, float cs) {
    if (cs <= 0.5) {
        return min(cb, 2.0 * cs);
    }
    return max(cb, 2.0 * cs - 1.0);
}

float sepDivide(float cb, float cs) {
    if (cb <= 0.000001) {
        return 0.0;
    }
    if (cs <= 0.000001) {
        return 1.0;
    }
    return min(1.0, cb / cs);
}

float pdfLum(vec3 c) {
    return 0.30 * c.r + 0.59 * c.g + 0.11 * c.b;
}

vec3 pdfClipColor(vec3 c) {
    float l = pdfLum(c);
    float n = min(c.r, min(c.g, c.b));
    float x = max(c.r, max(c.g, c.b));

    if (n < 0.0) {
        float denom = max(0.000001, l - n);
        c = vec3(l) + ((c - vec3(l)) * l) / denom;
    }
    if (x > 1.0) {
        float denom = max(0.000001, x - l);
        c = vec3(l) + ((c - vec3(l)) * (1.0 - l)) / denom;
    }
    return clamp(c, 0.0, 1.0);
}

vec3 pdfSetLum(vec3 c, float targetLum) {
    float d = targetLum - pdfLum(c);
    return pdfClipColor(c + vec3(d));
}

float pdfSat(vec3 c) {
    return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
}

vec3 pdfSetSat(vec3 c, float s) {
    float cMin = min(c.r, min(c.g, c.b));
    float cMax = max(c.r, max(c.g, c.b));
    if (cMax <= cMin + 0.000001) {
        return vec3(0.0);
    }
    return clamp(((c - vec3(cMin)) * s) / (cMax - cMin), 0.0, s);
}

vec3 evaluateBlendMode(int mode, vec3 cs, vec3 cb) {
    if (mode == 0) {
        return cs; // Normal
    } else if (mode == 1) {
        return cb * cs; // Multiply
    } else if (mode == 2) {
        return cb + cs - cb * cs; // Screen
    } else if (mode == 3) {
        return vec3(
            sepHardLight(cs.r, cb.r),
            sepHardLight(cs.g, cb.g),
            sepHardLight(cs.b, cb.b)); // Overlay = HardLight(s, b)
    } else if (mode == 4) {
        return vec3(
            sepSoftLight(cb.r, cs.r),
            sepSoftLight(cb.g, cs.g),
            sepSoftLight(cb.b, cs.b)); // SoftLight
    } else if (mode == 5) {
        return vec3(
            sepHardLight(cb.r, cs.r),
            sepHardLight(cb.g, cs.g),
            sepHardLight(cb.b, cs.b)); // HardLight
    } else if (mode == 6) {
        return vec3(
            sepColorDodge(cb.r, cs.r),
            sepColorDodge(cb.g, cs.g),
            sepColorDodge(cb.b, cs.b)); // ColorDodge
    } else if (mode == 7) {
        return vec3(
            sepColorBurn(cb.r, cs.r),
            sepColorBurn(cb.g, cs.g),
            sepColorBurn(cb.b, cs.b)); // ColorBurn
    } else if (mode == 8) {
        return min(vec3(1.0), cb + cs); // LinearDodge (Add)
    } else if (mode == 9) {
        return min(cb, cs); // Darken
    } else if (mode == 10) {
        return max(cb, cs); // Lighten
    } else if (mode == 11) {
        return abs(cb - cs); // Difference
    } else if (mode == 12) {
        return cb + cs - 2.0 * cb * cs; // Exclusion
    } else if (mode == 13) {
        return pdfSetLum(cb, pdfLum(cs)); // Luminosity
    } else if (mode == 14) {
        return max(vec3(0.0), cb + cs - vec3(1.0)); // LinearBurn
    } else if (mode == 15) {
        return (pdfLum(cs) < pdfLum(cb)) ? cs : cb; // DarkerColor
    } else if (mode == 16) {
        return (pdfLum(cs) > pdfLum(cb)) ? cs : cb; // LighterColor
    } else if (mode == 17) {
        return vec3(
            sepVividLight(cb.r, cs.r),
            sepVividLight(cb.g, cs.g),
            sepVividLight(cb.b, cs.b)); // VividLight
    } else if (mode == 18) {
        return clamp(cb + 2.0 * cs - vec3(1.0), 0.0, 1.0); // LinearLight
    } else if (mode == 19) {
        return vec3(
            sepPinLight(cb.r, cs.r),
            sepPinLight(cb.g, cs.g),
            sepPinLight(cb.b, cs.b)); // PinLight
    } else if (mode == 20) {
        return vec3(
            (cb.r + cs.r >= 1.0) ? 1.0 : 0.0,
            (cb.g + cs.g >= 1.0) ? 1.0 : 0.0,
            (cb.b + cs.b >= 1.0) ? 1.0 : 0.0); // HardMix
    } else if (mode == 21) {
        return max(vec3(0.0), cb - cs); // Subtract
    } else if (mode == 22) {
        return vec3(
            sepDivide(cb.r, cs.r),
            sepDivide(cb.g, cs.g),
            sepDivide(cb.b, cs.b)); // Divide
    } else if (mode == 23) {
        return pdfSetLum(pdfSetSat(cs, pdfSat(cb)), pdfLum(cb)); // Hue
    } else if (mode == 24) {
        return pdfSetLum(pdfSetSat(cb, pdfSat(cs)), pdfLum(cb)); // Saturation
    } else if (mode == 25) {
        return pdfSetLum(cs, pdfLum(cb)); // Color
    }
    return cs;
}

void main() {
    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 srcPremul = clamp(texture(uTexSrc, uv), 0.0, 1.0);
    vec4 dstPremul = clamp(texture(uTexBackdrop, uv), 0.0, 1.0);

    int mode = int(ubo.colorParams.x + 0.5);
    bool isAdjustment = (ubo.colorParams.y > 0.5);
    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);

    float rawAs = srcPremul.a;
    float ab = dstPremul.a;

    if (isAdjustment) {
        if (rawAs <= 0.000001 || op <= 0.000001) {
            fragColor = dstPremul;
            return;
        }
        vec3 cs = clamp(srcPremul.rgb / rawAs, 0.0, 1.0);
        if (ab <= 0.000001) {
            float outA = clamp(rawAs * op, 0.0, 1.0);
            fragColor = vec4(cs * outA, outA);
            return;
        }
        vec3 cb = clamp(dstPremul.rgb / ab, 0.0, 1.0);
        vec3 blended = clamp(evaluateBlendMode(mode, cs, cb), 0.0, 1.0);
        float effWeight = clamp((rawAs / ab) * op, 0.0, 1.0);
        vec3 finalRgb = mix(cb, blended, effWeight);
        fragColor = clamp(vec4(finalRgb * ab, ab), 0.0, 1.0);
        return;
    }

    float as = rawAs * op;
    if (as <= 0.000001) {
        fragColor = dstPremul;
        return;
    }

    vec3 cs = (rawAs > 0.00001) ? clamp(srcPremul.rgb / rawAs, 0.0, 1.0) : vec3(0.0);
    if (ab <= 0.000001) {
        fragColor = vec4(cs * as, as);
        return;
    }

    vec3 cb = clamp(dstPremul.rgb / ab, 0.0, 1.0);
    vec3 blended = clamp(evaluateBlendMode(mode, cs, cb), 0.0, 1.0);

    float wSrcOnly = (1.0 - ab) * as;
    float wDstOnly = (1.0 - as) * ab;
    float wBoth = as * ab;

    vec3 outPremul = wSrcOnly * cs + wDstOnly * cb + wBoth * blended;
    float outAlpha = as + ab * (1.0 - as);
    fragColor = clamp(vec4(outPremul, outAlpha), 0.0, 1.0);
}
