#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Procedural GPU Video FX — Stylize, Blur, Edge Glow, Motion & Distortion (`modes 0..17`):
//  0: rgb_split             9: drop_shadow
//  1: chromatic_aberration 10: camera_shake
//  2: digital_glitch       11: bass_shake
//  3: vhs_tape             12: strobe_flash
//  4: gaussian_blur        13: wave_ripple
//  5: radial_zoom_blur     14: fisheye
//  6: tilt_shift_blur      15: swirl
//  7: soft_glow            16: analog_vhs_glitch
//  8: neon_edge            17: rgb_barrel_distortion
//
// Uniform layout inside shared `LayerUniforms`:
// - colorParams:      x=shaderMode, y=intensity(0..1), z=timeSeconds, w=speed(0..3)
// - solidColor:       x=paramA(0..1), y=paramB(0..1), z=invTargetW, w=invTargetH
// - extraParams0:     xyz=tintColor.rgb, w=aspect(targetW / targetH)
// - opacityAndOrient: x=passOpacity, y=unused, z=flipSampleY(0/1), w=hasEffectMask(0/1)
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

layout(binding = 1) uniform sampler2D uTexInput;
layout(binding = 2) uniform sampler2D uTexUnusedUV;
layout(binding = 3) uniform sampler2D uTexEffectMask;

vec2 toSampleUv(vec2 oUv) {
    vec2 c = clamp(oUv, 0.0, 1.0);
    if (ubo.opacityAndOrient.z > 0.5) {
        c.y = 1.0 - c.y;
    }
    return c;
}

vec4 fetchPremul(vec2 oUv) {
    return clamp(textureLod(uTexInput, toSampleUv(oUv), 0.0), 0.0, 1.0);
}

float lumaOfPremul(vec4 pm) {
    if (pm.a <= 0.0001) {
        return 0.0;
    }
    vec3 s = clamp(pm.rgb / pm.a, 0.0, 1.0);
    return dot(s, vec3(0.2126, 0.7152, 0.0722));
}

float hash11(float p) {
    p = fract(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return fract(p);
}

float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 hsvToRgb(float h, float s, float v) {
    vec3 k = fract(vec3(h) + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0;
    vec3 p = clamp(abs(k) - 1.0, 0.0, 1.0);
    return v * mix(vec3(1.0), p, s);
}

vec4 sanitizePremul(vec4 pm) {
    float a = clamp(pm.a, 0.0, 1.0);
    vec3 rgb = clamp(pm.rgb, vec3(0.0), vec3(a));
    return vec4(rgb, a);
}

void main() {
    vec2 uv = clamp(vOrientedUV, 0.0, 1.0);
    vec4 origPremul = fetchPremul(uv);
    float passOp = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);

    float rawIntensity = clamp(ubo.colorParams.y, 0.0, 1.0);
    float maskWeight = 1.0;
    if (ubo.opacityAndOrient.w > 0.5) {
        maskWeight = clamp(textureLod(uTexEffectMask, uv, 0.0).r, 0.0, 1.0);
    }

    // Strict identity fast-path
    if (rawIntensity <= 0.0001 || maskWeight <= 0.0001) {
        fragColor = sanitizePremul(origPremul) * passOp;
        return;
    }
    float effInt = rawIntensity;

    int mode = int(floor(ubo.colorParams.x + 0.5));
    float timeSec = max(0.0, ubo.colorParams.z);
    float speed = clamp(ubo.colorParams.w, 0.0, 3.0);
    float animT = timeSec * speed;
    float paramA = clamp(ubo.solidColor.x, 0.0, 1.0);
    float paramB = clamp(ubo.solidColor.y, 0.0, 1.0);
    vec2 texel = max(ubo.solidColor.zw, vec2(1.0 / 8192.0));
    vec3 tintCol = clamp(ubo.extraParams0.xyz, 0.0, 1.0);
    float aspect = clamp(ubo.extraParams0.w, 0.2, 5.0);

    vec4 fxPremul = origPremul;

    if (mode == 0) {
        // 0: rgb_split
        float ang = paramA * 6.2831853 + ((speed > 0.001) ? sin(animT * 3.2) * 0.14 : 0.0);
        vec2 dir = vec2(cos(ang), sin(ang) * aspect);
        vec2 shift = dir * (0.006 + 0.038 * paramB) * effInt;
        vec4 sR = fetchPremul(uv - shift);
        vec4 sG = origPremul;
        vec4 sB = fetchPremul(uv + shift);
        float outA = max(sG.a, max(sR.a, sB.a));
        fxPremul = sanitizePremul(vec4(sR.r, sG.g, sB.b, outA));
    } else if (mode == 1) {
        // 1: chromatic_aberration
        vec2 d = uv - vec2(0.5);
        float r = length(vec2(d.x * aspect, d.y));
        float pulse = 1.0 + ((speed > 0.001) ? 0.12 * sin(animT * 2.8) : 0.0);
        float falloff = mix(0.25 + r, r * r * 1.65 + 0.08, paramA) * pulse;
        vec2 off = d * (0.020 + 0.075 * paramB) * falloff * effInt;
        vec4 sR = fetchPremul(uv - off);
        vec4 sG = origPremul;
        vec4 sB = fetchPremul(uv + off);
        float outA = max(sG.a, max(sR.a, sB.a));
        fxPremul = sanitizePremul(vec4(sR.r, sG.g, sB.b, outA));
    } else if (mode == 2) {
        // 2: digital_glitch
        float tick = floor(animT * 12.0 + 0.001);
        float bandCount = 14.0 + 26.0 * paramA;
        float band = floor(uv.y * bandCount);
        float hBand = hash21(vec2(band + 1.3, tick * 1.71 + 0.5));
        float thresh = 0.72 - 0.38 * paramA;
        float sliceShift = (hBand > thresh)
                               ? ((hash21(vec2(band * 2.3, tick + 9.1)) - 0.5) * 0.15 * effInt)
                               : 0.0;
        vec2 cell = vec2(floor(uv.x * 10.0), floor(uv.y * 10.0));
        float hBlock = hash21(cell + vec2(tick * 3.1, tick * 0.7));
        if (hBlock > 0.90) {
            sliceShift += (hash11(hBlock * 91.7) - 0.5) * 0.09 * effInt;
        }
        vec2 baseUv = vec2(uv.x + sliceShift, uv.y);
        float rgbOff = (0.004 + 0.020 * paramB) * effInt * (0.5 + hBand);
        vec4 sR = fetchPremul(baseUv - vec2(rgbOff, 0.0));
        vec4 sG = fetchPremul(baseUv);
        vec4 sB = fetchPremul(baseUv + vec2(rgbOff, 0.0));
        float scan = 1.0 - 0.08 * effInt * step(0.5, fract(uv.y * 180.0 + tick * 0.33));
        float outA = max(sG.a, max(sR.a, sB.a));
        fxPremul = sanitizePremul(vec4(vec3(sR.r, sG.g, sB.b) * scan, outA));
    } else if (mode == 3) {
        // 3: vhs_tape
        float frameStep = floor(animT * 24.0 + 0.001);
        float lineIdx = floor(uv.y * 240.0);
        float lineJitter = (hash21(vec2(lineIdx, frameStep * 1.13)) - 0.5) * 0.009 * (0.4 + paramA) * effInt;
        float barPos = fract(animT * 0.38 + 0.22);
        float barDist = abs(uv.y - barPos);
        float barMask = exp(-barDist * 26.0);
        float trackingTear = barMask * (hash11(lineIdx + frameStep) - 0.35) * 0.055 * (0.3 + paramA) * effInt;

        vec2 warpedUv = vec2(uv.x + lineJitter + trackingTear, uv.y);
        vec4 centerSample = fetchPremul(warpedUv);
        float bleed = (0.006 + 0.012 * paramA) * effInt;
        vec4 leftChroma = fetchPremul(warpedUv - vec2(bleed, 0.0));
        vec4 rightChroma = fetchPremul(warpedUv + vec2(bleed, 0.0));

        float outA = max(centerSample.a, max(leftChroma.a, rightChroma.a));
        if (outA > 0.0001) {
            vec3 cRgb = vec3(leftChroma.r, centerSample.g, rightChroma.b) / max(outA, 0.0001);
            cRgb = clamp(cRgb, 0.0, 1.0);
            float scanline = 1.0 - (0.18 * (0.25 + paramB) * effInt) * (0.5 + 0.5 * sin(uv.y * 620.0));
            float staticSnow = barMask * hash21(vec2(uv.x * 320.0, lineIdx + frameStep * 7.0)) * 0.28 * effInt;
            cRgb = clamp(cRgb * scanline + vec3(0.03, 0.015, 0.04) * effInt + vec3(staticSnow), 0.0, 1.0);
            fxPremul = vec4(cRgb * outA, outA);
        }
    } else if (mode == 4) {
        // 4: gaussian_blur (25-tap 5x5 hardware-bilinear Gaussian kernel — fractional tap spacing
        //    leverages linear texture filtering for smooth alias-free defocus!)
        const float kw[5] = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);
        vec2 stepUv = texel * (0.85 + 2.65 * paramA) * (0.75 + 0.50 * paramB) * effInt;
        vec4 acc = vec4(0.0);
        for (int iy = -2; iy <= 2; ++iy) {
            float wy = kw[iy + 2];
            for (int ix = -2; ix <= 2; ++ix) {
                float w = wy * kw[ix + 2];
                acc += fetchPremul(uv + vec2(float(ix), float(iy)) * stepUv) * w;
            }
        }
        fxPremul = sanitizePremul(acc);
    } else if (mode == 5) {
        // 5: radial_zoom_blur
        vec2 center = vec2(paramA, paramB);
        vec2 ray = center - uv;
        float maxZoom = (0.04 + 0.22 * effInt);
        vec4 acc = vec4(0.0);
        float wSum = 0.0;
        for (int i = 0; i < 12; ++i) {
            float t = float(i) / 11.0;
            float w = 1.0 - 0.45 * t;
            acc += fetchPremul(uv + ray * (t * maxZoom)) * w;
            wSum += w;
        }
        fxPremul = sanitizePremul(acc / max(wSum, 0.0001));
    } else if (mode == 6) {
        // 6: tilt_shift_blur
        float focusY = paramA;
        float bandHalf = 0.04 + 0.26 * paramB;
        float distY = abs(uv.y - focusY);
        float coc = smoothstep(bandHalf * 0.45, bandHalf * 1.55 + 0.08, distY) * effInt;
        if (coc <= 0.001) {
            fxPremul = origPremul;
        } else {
            vec2 rStep = texel * (0.85 + 3.25 * coc);
            const float kw[5] = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);
            vec4 acc = vec4(0.0);
            for (int iy = -2; iy <= 2; ++iy) {
                float wy = kw[iy + 2];
                for (int ix = -2; ix <= 2; ++ix) {
                    acc += fetchPremul(uv + vec2(float(ix), float(iy)) * rStep) * (wy * kw[ix + 2]);
                }
            }
            fxPremul = sanitizePremul(acc);
        }
    } else if (mode == 7) {
        // 7: soft_glow
        float thresh = 0.12 + 0.62 * paramA;
        vec2 spreadUv = texel * (2.5 + 13.0 * paramB) * (1.0 + ((speed > 0.001) ? 0.08 * sin(animT * 3.0) : 0.0));
        vec3 bloomAcc = vec3(0.0);
        float bloomA = 0.0;
        float wSum = 0.0;
        for (int iy = -2; iy <= 2; ++iy) {
            for (int ix = -2; ix <= 2; ++ix) {
                float w = 1.0 / (1.0 + float(ix * ix + iy * iy) * 0.45);
                vec4 sp = fetchPremul(uv + vec2(float(ix), float(iy)) * spreadUv);
                float lum = lumaOfPremul(sp);
                float hi = smoothstep(thresh, min(1.0, thresh + 0.35), lum);
                vec3 sRgb = (sp.a > 0.0001) ? clamp(sp.rgb / sp.a, 0.0, 1.0) : vec3(0.0);
                bloomAcc += sRgb * hi * sp.a * w;
                bloomA += hi * sp.a * w;
                wSum += w;
            }
        }
        vec3 glowPremul = (bloomAcc / max(wSum, 0.0001)) * mix(vec3(1.0), tintCol + vec3(0.25), 0.25) * (1.35 * effInt);
        float glowAlpha = clamp((bloomA / max(wSum, 0.0001)) * 0.65 * effInt, 0.0, 1.0);
        float outA = clamp(origPremul.a + glowAlpha * (1.0 - origPremul.a), 0.0, 1.0);
        vec3 screenRgb = 1.0 - (1.0 - origPremul.rgb) * (1.0 - clamp(glowPremul, 0.0, 1.0));
        fxPremul = sanitizePremul(vec4(min(screenRgb, vec3(outA)), outA));
    } else if (mode == 8) {
        // 8: neon_edge (3x3 Sobel luminance edge glow)
        vec2 st = texel * 1.5;
        float tl = lumaOfPremul(fetchPremul(uv + vec2(-st.x, -st.y)));
        float tc = lumaOfPremul(fetchPremul(uv + vec2( 0.0,  -st.y)));
        float tr = lumaOfPremul(fetchPremul(uv + vec2( st.x, -st.y)));
        float ml = lumaOfPremul(fetchPremul(uv + vec2(-st.x,  0.0)));
        float mr = lumaOfPremul(fetchPremul(uv + vec2( st.x,  0.0)));
        float bl = lumaOfPremul(fetchPremul(uv + vec2(-st.x,  st.y)));
        float bc = lumaOfPremul(fetchPremul(uv + vec2( 0.0,   st.y)));
        float br = lumaOfPremul(fetchPremul(uv + vec2( st.x,  st.y)));

        float gx = -tl - 2.0 * ml - bl + tr + 2.0 * mr + br;
        float gy = -tl - 2.0 * tc - tr + bl + 2.0 * bc + br;
        float edgeMag = clamp(length(vec2(gx, gy)) * (1.6 + 4.8 * paramB), 0.0, 1.0);

        float hue = fract(paramA + ((speed > 0.001) ? animT * 0.18 : 0.0));
        vec3 neonCol = hsvToRgb(hue, 0.82, 1.0);
        vec3 baseDark = origPremul.rgb * (1.0 - 0.85 * effInt);
        float outA = max(origPremul.a, edgeMag * effInt);
        vec3 combined = clamp(baseDark + neonCol * edgeMag * (1.25 * effInt), 0.0, 1.0);
        fxPremul = sanitizePremul(vec4(min(combined, vec3(outA)), outA));
    } else if (mode == 9) {
        // 9: drop_shadow (soft alpha silhouette shadow behind masked/cutout/text foregrounds
        //    + subtle depth contour shadow on opaque frames)
        vec2 shadowOff = texel * (5.0 + 30.0 * paramA) * vec2(0.75, 0.75) * effInt;
        vec2 blurStep = texel * (1.0 + 9.0 * paramB);
        float shAlphaAcc = 0.0;
        float shLumaAcc = 0.0;
        float wSum = 0.0;
        for (int iy = -1; iy <= 1; ++iy) {
            for (int ix = -1; ix <= 1; ++ix) {
                float w = (ix == 0 && iy == 0) ? 2.0 : 1.0;
                vec4 sp = fetchPremul(uv - shadowOff + vec2(float(ix), float(iy)) * blurStep);
                shAlphaAcc += sp.a * w;
                shLumaAcc += lumaOfPremul(sp) * w;
                wSum += w;
            }
        }
        float shAlpha = clamp((shAlphaAcc / wSum) * (0.88 * effInt), 0.0, 1.0);
        vec3 shStraight = tintCol * 0.05;
        vec4 shadowPremul = vec4(shStraight * shAlpha, shAlpha);

        // Composite original foreground OVER soft drop shadow
        vec4 overShadow = origPremul + shadowPremul * (1.0 - origPremul.a);
        if (origPremul.a > 0.99) {
            float curLum = lumaOfPremul(origPremul);
            float relief = clamp((shLumaAcc / wSum) - curLum, 0.0, 1.0);
            float borderFade = smoothstep(0.0, 0.06, min(uv.x, uv.y));
            overShadow.rgb *= (1.0 - relief * 0.22 * effInt) * mix(1.0 - 0.18 * effInt, 1.0, borderFade);
        }
        fxPremul = sanitizePremul(overShadow);
    } else if (mode == 10) {
        // 10: camera_shake
        float freq = 5.5 + 15.0 * paramA;
        float phase = animT * freq;
        float dx = (sin(phase * 1.7 + 0.35) * 0.62 + cos(phase * 2.9 + 1.4) * 0.38) * 0.036 * effInt;
        float dy = (cos(phase * 1.9 + 0.85) * 0.60 + sin(phase * 3.3 + 2.1) * 0.40) * 0.036 * effInt;
        float roll = sin(phase * 1.35 + 0.6) * 0.055 * paramB * effInt;
        float zoom = 1.0 + 0.085 * effInt;

        vec2 p = (uv - vec2(0.5)) / zoom;
        vec2 pa = vec2(p.x * aspect, p.y);
        float c = cos(roll);
        float s = sin(roll);
        vec2 pr = vec2(pa.x * c - pa.y * s, pa.x * s + pa.y * c);
        vec2 shakenUv = vec2(0.5) + vec2(pr.x / aspect, pr.y) + vec2(dx, dy);
        fxPremul = fetchPremul(shakenUv);
    } else if (mode == 11) {
        // 11: bass_shake
        float beatPhase = fract(animT * 2.0);
        float env = exp(-beatPhase * (3.2 + 6.5 * paramB));
        float punchZoom = 1.0 + (0.045 + 0.16 * paramA) * env * effInt;
        float tremor = sin(animT * 42.0 + 0.4) * 0.010 * env * effInt;
        vec2 centerOff = (uv - vec2(0.5)) / punchZoom + vec2(tremor, -tremor * 0.7);
        vec2 pUv = vec2(0.5) + centerOff;
        vec2 chromaOff = centerOff * (0.035 * env * effInt);
        vec4 sR = fetchPremul(pUv - chromaOff);
        vec4 sG = fetchPremul(pUv);
        vec4 sB = fetchPremul(pUv + chromaOff);
        float outA = max(sG.a, max(sR.a, sB.a));
        fxPremul = sanitizePremul(vec4(sR.r, sG.g, sB.b, outA));
    } else if (mode == 12) {
        // 12: strobe_flash
        float duty = clamp(0.18 + 0.65 * paramA, 0.15, 0.85);
        float cyc = fract(animT * 4.0);
        float pulse = smoothstep(1.0 - duty, 1.0, 1.0 - cyc);
        vec3 flashRgb = mix(vec3(1.0), vec3(1.0, 0.88, 0.68), paramB);
        if (origPremul.a > 0.0001) {
            vec3 sRgb = clamp(origPremul.rgb / origPremul.a, 0.0, 1.0);
            float boost = pulse * effInt;
            vec3 lit = clamp(sRgb * (1.0 + 0.55 * boost) + flashRgb * (0.58 * boost), 0.0, 1.0);
            fxPremul = vec4(lit * origPremul.a, origPremul.a);
        }
    } else if (mode == 13) {
        // 13: wave_ripple
        float freq = 9.0 + 28.0 * paramA;
        float ang = paramB * 3.14159265;
        vec2 axis = vec2(cos(ang), sin(ang));
        vec2 perp = vec2(-axis.y, axis.x);
        float w1 = sin(dot(uv, axis) * freq - animT * 6.0 + 0.5) * 0.025 * effInt;
        float w2 = cos(dot(uv, perp) * (freq * 0.65) + animT * 4.2 + 0.3) * 0.009 * effInt;
        fxPremul = fetchPremul(uv + perp * w1 + axis * w2);
    } else if (mode == 14) {
        // 14: fisheye
        vec2 p = (uv - vec2(0.5)) * 2.0;
        vec2 pAspect = vec2(p.x * aspect, p.y);
        float r2 = dot(pAspect, pAspect) / max(1.0, aspect * aspect);
        float k = (0.30 + 0.95 * paramA) * effInt;
        vec2 warped = vec2(0.5) + (p * (1.0 + k * r2) / (1.0 + k * 0.72)) * 0.5;
        vec4 sampled = fetchPremul(warped);
        float vig = 1.0 - paramB * effInt * smoothstep(0.55, 1.45, length(p));
        fxPremul = sanitizePremul(vec4(sampled.rgb * clamp(vig, 0.0, 1.0), sampled.a));
    } else if (mode == 15) {
        // 15: swirl
        vec2 d = uv - vec2(0.5);
        vec2 dA = vec2(d.x * aspect, d.y);
        float dist = length(dA);
        float radius = 0.22 + 0.58 * paramA;
        float falloff = clamp(1.0 - dist / radius, 0.0, 1.0);
        float angle = falloff * falloff * (1.4 + 4.4 * paramB) * effInt +
                      ((speed > 0.001) ? sin(animT * 1.8) * 0.28 * falloff * effInt : 0.0);
        float c = cos(angle);
        float s = sin(angle);
        vec2 rotA = vec2(dA.x * c - dA.y * s, dA.x * s + dA.y * c);
        fxPremul = fetchPremul(vec2(0.5) + vec2(rotA.x / aspect, rotA.y));
    } else if (mode == 16) {
        // 16: analog_vhs_glitch (heavy tracking error bars + tape sync jitter + chroma tearing)
        float frameStep = floor(animT * 24.0 + 0.001);
        float lineIdx = floor(uv.y * 270.0);
        float vHop = (step(0.84, hash11(frameStep * 3.17)) * (hash11(frameStep * 7.9) - 0.5)) *
                     0.028 * paramA * effInt;
        float yUv = clamp(uv.y + vHop, 0.0, 1.0);

        float barA = exp(-abs(yUv - fract(animT * 0.46 + 0.14)) * (18.0 - 8.0 * paramA));
        float barB = exp(-abs(yUv - fract(0.73 - animT * 0.31)) * 28.0) * 0.75;
        float barEnv = clamp(barA + barB, 0.0, 1.0);

        float syncWave = sin(yUv * 38.0 + animT * 11.0) * 0.004 * (0.4 + paramA) * effInt;
        float lineTear = (hash21(vec2(lineIdx, frameStep * 1.37)) - 0.5) *
                         (0.012 + 0.095 * barEnv * (0.35 + paramA)) * effInt;
        float headSwitch = smoothstep(0.91, 0.99, yUv) *
                           (hash11(lineIdx * 3.1 + frameStep) - 0.25) * 0.08 * effInt;

        vec2 baseUv = vec2(uv.x + syncWave + lineTear + headSwitch, yUv);
        float chromaTear = (0.008 + 0.028 * paramB + 0.022 * barEnv * paramB) * effInt;

        vec4 sR = fetchPremul(baseUv - vec2(chromaTear, 0.0));
        vec4 sG = fetchPremul(baseUv);
        vec4 sB1 = fetchPremul(baseUv + vec2(chromaTear * 0.75, 0.0));
        vec4 sB2 = fetchPremul(baseUv + vec2(chromaTear * 1.35, 0.0));
        vec4 sB = 0.5 * (sB1 + sB2);

        float outA = max(sG.a, max(sR.a, sB.a));
        if (outA > 0.0001) {
            vec3 cRgb = vec3(sR.r, sG.g, sB.b) / max(outA, 0.0001);
            cRgb = clamp(cRgb, 0.0, 1.0);
            float scanline = 1.0 - (0.20 * effInt) * (0.5 + 0.5 * sin(yUv * 640.0));
            float dropout = step(0.965 - 0.04 * paramA,
                                 hash21(vec2(floor(uv.x * 28.0), lineIdx + frameStep * 5.0))) *
                            barEnv;
            float snow = barEnv * hash21(vec2(uv.x * 360.0, lineIdx + frameStep * 11.0)) * 0.34 * effInt;
            cRgb = clamp(cRgb * scanline + vec3(0.04, 0.01, 0.05) * effInt +
                             vec3(snow + dropout * 0.45 * effInt),
                         0.0,
                         1.0);
            fxPremul = vec4(cRgb * outA, outA);
        }
    } else {
        // 17: rgb_barrel_distortion (radial lens barrel warp paired with RGB refractive split)
        vec2 p = (uv - vec2(0.5)) * 2.0;
        vec2 pA = vec2(p.x * aspect, p.y);
        float r2 = dot(pA, pA) / max(1.0, aspect * aspect);
        float pulse = 1.0 + ((speed > 0.001) ? 0.28 * sin(animT * 4.2) : 0.0);

        float kBase = (0.20 + 0.90 * paramA) * effInt * pulse;
        float disp = (0.04 + 0.28 * paramB) * effInt * pulse;
        float kR = max(0.0, kBase - disp);
        float kG = kBase;
        float kB = kBase + disp;

        vec2 uvR = vec2(0.5) + (p * (1.0 + kR * r2) / (1.0 + kR * 0.68)) * 0.5;
        vec2 uvG = vec2(0.5) + (p * (1.0 + kG * r2) / (1.0 + kG * 0.68)) * 0.5;
        vec2 uvB = vec2(0.5) + (p * (1.0 + kB * r2) / (1.0 + kB * 0.68)) * 0.5;

        vec4 sR = fetchPremul(uvR);
        vec4 sG = fetchPremul(uvG);
        vec4 sB = fetchPremul(uvB);
        float outA = max(sG.a, max(sR.a, sB.a));
        float vig = clamp(1.0 - 0.24 * effInt * smoothstep(0.60, 1.45, length(p)), 0.0, 1.0);
        fxPremul = sanitizePremul(vec4(vec3(sR.r, sG.g, sB.b) * vig, outA));
    }

    vec4 blended = mix(origPremul, fxPremul, maskWeight);
    fragColor = sanitizePremul(blended) * passOp;
}
