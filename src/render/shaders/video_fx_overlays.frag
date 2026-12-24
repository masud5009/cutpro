#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Procedural GPU Video FX — Light, Film, Fire/Smoke & Cinematic Overlays (`modes 0..11`):
//  0: light_leak            6: lightning_bolt
//  1: lens_flare            7: ember_glow
//  2: film_grain_scratches  8: fire_flames
//  3: cinematic_halation    9: smoke_mist
//  4: snow_dust_bokeh      10: anamorphic_flare
//  5: sparks               11: dreamy_halation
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

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

float valueNoise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm2D(vec2 p) {
    float sum = 0.0;
    float amp = 0.5;
    for (int i = 0; i < 4; ++i) {
        sum += amp * valueNoise2D(p);
        p = p * 2.03 + vec2(7.13, 3.71);
        amp *= 0.5;
    }
    return sum;
}

vec3 hsvToRgb(float h, float s, float v) {
    vec3 k = fract(vec3(h) + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0;
    vec3 p = clamp(abs(k) - 1.0, 0.0, 1.0);
    return v * mix(vec3(1.0), p, s);
}

vec3 screenBlend(vec3 base, vec3 addCol) {
    vec3 cAdd = clamp(addCol, 0.0, 1.0);
    return 1.0 - (1.0 - clamp(base, 0.0, 1.0)) * (1.0 - cAdd);
}

void main() {
    vec2 uv = clamp(vOrientedUV, 0.0, 1.0);
    vec4 origPremul = fetchPremul(uv);
    float passOp = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    float alpha = clamp(origPremul.a, 0.0, 1.0);
    if (alpha <= 0.0001) {
        fragColor = vec4(0.0);
        return;
    }

    float rawIntensity = clamp(ubo.colorParams.y, 0.0, 1.0);
    float maskWeight = 1.0;
    if (ubo.opacityAndOrient.w > 0.5) {
        maskWeight = clamp(textureLod(uTexEffectMask, uv, 0.0).r, 0.0, 1.0);
    }

    // Strict identity fast-path
    if (rawIntensity <= 0.0001 || maskWeight <= 0.0001) {
        fragColor = clamp(origPremul, 0.0, 1.0) * passOp;
        return;
    }
    float effInt = rawIntensity;

    vec3 origRgb = clamp(origPremul.rgb / alpha, 0.0, 1.0);
    int mode = int(floor(ubo.colorParams.x + 0.5));
    float timeSec = max(0.0, ubo.colorParams.z);
    float speed = clamp(ubo.colorParams.w, 0.0, 3.0);
    float animT = timeSec * speed;
    float paramA = clamp(ubo.solidColor.x, 0.0, 1.0);
    float paramB = clamp(ubo.solidColor.y, 0.0, 1.0);
    vec2 texel = max(ubo.solidColor.zw, vec2(1.0 / 8192.0));
    vec3 tintCol = clamp(ubo.extraParams0.xyz, 0.0, 1.0);
    float aspect = clamp(ubo.extraParams0.w, 0.2, 5.0);

    vec3 outRgb = origRgb;

    if (mode == 0) {
        // 0: light_leak
        float scale = 1.4 + 2.4 * paramB;
        vec2 c1 = vec2(0.15 + 0.22 * sin(animT * 0.9 + 0.4), 0.22 + 0.25 * cos(animT * 0.7 + 1.1));
        vec2 c2 = vec2(0.84 + 0.18 * cos(animT * 0.8 + 2.2), 0.76 + 0.20 * sin(animT * 1.1 + 0.6));
        float d1 = length(vec2((uv.x - c1.x) * aspect, uv.y - c1.y));
        float d2 = length(vec2((uv.x - c2.x) * aspect, uv.y - c2.y));
        float n = fbm2D(uv * scale + vec2(animT * 0.32, -animT * 0.21));

        float lobe1 = exp(-d1 * (2.2 / max(0.35, 0.5 + 0.7 * paramB))) * (0.65 + 0.65 * n);
        float lobe2 = exp(-d2 * (2.6 / max(0.35, 0.5 + 0.7 * paramB))) * (0.55 + 0.60 * n);
        vec3 warmCol = mix(vec3(0.95, 0.24, 0.56), vec3(1.0, 0.58, 0.14), paramA);
        vec3 goldCol = mix(vec3(0.45, 0.55, 1.0), vec3(1.0, 0.84, 0.36), paramA);
        vec3 leak = (warmCol * lobe1 + goldCol * lobe2) * (0.95 * effInt);
        outRgb = screenBlend(origRgb, leak);
    } else if (mode == 1) {
        // 1: lens_flare (cinema anamorphic streak + core + optical iris ghosts)
        vec2 drift = (speed > 0.001) ? vec2(sin(animT * 1.3), cos(animT * 0.95)) * 0.035 : vec2(0.0);
        vec2 src = clamp(vec2(paramA, paramB) + drift, vec2(0.02), vec2(0.98));
        vec2 delta = vec2((uv.x - src.x) * aspect, uv.y - src.y);
        float dist = length(delta);

        float core = exp(-dist * 11.0) * 1.15 + exp(-dist * 3.2) * 0.28;
        float streak = exp(-abs(uv.y - src.y) * 48.0) * exp(-abs(uv.x - src.x) * 2.1) * 0.85;

        vec2 axisToCenter = vec2(0.5) - src;
        vec2 g1Pos = src + axisToCenter * 1.45;
        vec2 g2Pos = src + axisToCenter * 2.05;
        float g1 = smoothstep(0.11, 0.0, length(vec2((uv.x - g1Pos.x) * aspect, uv.y - g1Pos.y))) * 0.32;
        float g2d = length(vec2((uv.x - g2Pos.x) * aspect, uv.y - g2Pos.y));
        float g2 = smoothstep(0.18, 0.08, g2d) * smoothstep(0.02, 0.09, g2d) * 0.28;

        vec3 flareRgb = vec3(1.0, 0.94, 0.86) * core +
                        vec3(0.36, 0.72, 1.0) * streak +
                        vec3(0.95, 0.55, 0.30) * g1 +
                        vec3(0.45, 0.90, 0.78) * g2;
        outRgb = screenBlend(origRgb, flareRgb * effInt);
    } else if (mode == 2) {
        // 2: film_grain_scratches
        float filmTick = floor(animT * 24.0 + 0.001);
        float grainScale = mix(520.0, 180.0, paramA);
        vec2 grainCell = floor(uv * vec2(grainScale * aspect, grainScale));
        float gNoise = hash21(grainCell + vec2(filmTick * 17.3, filmTick * 5.9)) - 0.5;
        float luma = dot(origRgb, vec3(0.2126, 0.7152, 0.0722));
        float midtoneMask = 0.35 + 0.65 * (1.0 - abs(luma * 2.0 - 1.0) * 0.65);
        vec3 grained = origRgb + vec3(gNoise * 0.24 * midtoneMask * effInt);

        // Vertical cellulose scratches + subtle gate flicker
        float scratchAcc = 0.0;
        for (int s = 0; s < 2; ++s) {
            float seed = filmTick * 3.1 + float(s) * 19.7;
            float scratchOn = step(0.35, hash11(seed + 0.4));
            float sx = hash11(seed + 2.9);
            float lineMask = smoothstep(0.0022, 0.0, abs(uv.x - sx));
            float yBreak = step(0.22, valueNoise2D(vec2(uv.y * 14.0, seed)));
            scratchAcc += scratchOn * lineMask * yBreak * paramB;
        }
        float flicker = 1.0 + (hash11(filmTick * 7.13) - 0.5) * 0.05 * effInt;
        outRgb = clamp(grained * flicker + vec3(0.85, 0.82, 0.75) * (scratchAcc * 0.55 * effInt), 0.0, 1.0);
    } else if (mode == 3) {
        // 3: cinematic_halation (warm red-orange emulsion scatter around bright highlights)
        float thresh = 0.22 + 0.55 * paramA;
        vec2 spread = texel * (2.5 + 11.0 * paramB);
        float hiSum = 0.0;
        float wSum = 0.0;
        for (int iy = -2; iy <= 2; ++iy) {
            for (int ix = -2; ix <= 2; ++ix) {
                float r2 = float(ix * ix + iy * iy);
                float w = exp(-r2 * 0.32);
                vec4 sp = fetchPremul(uv + vec2(float(ix), float(iy)) * spread);
                vec3 sRgb = (sp.a > 0.0001) ? clamp(sp.rgb / sp.a, 0.0, 1.0) : vec3(0.0);
                float lum = dot(sRgb, vec3(0.2126, 0.7152, 0.0722));
                hiSum += smoothstep(thresh, min(1.0, thresh + 0.32), lum) * sp.a * w;
                wSum += w;
            }
        }
        float halo = (hiSum / max(wSum, 0.0001)) * effInt;
        vec3 halationCol = vec3(1.0, 0.26, 0.07) * (halo * 0.78);
        vec3 warmed = origRgb + vec3(0.025, 0.008, -0.010) * effInt;
        outRgb = screenBlend(clamp(warmed, 0.0, 1.0), halationCol);
    } else if (mode == 4) {
        // 4: snow_dust_bokeh (3 depth layers of drifting soft bokeh & dust particles)
        vec3 bokehAcc = vec3(0.0);
        for (int layer = 0; layer < 3; ++layer) {
            float fl = float(layer);
            float gridFreq = mix(7.0, 18.0, fl / 2.0) * (0.75 + 0.65 * paramA);
            vec2 p = vec2(uv.x * aspect, uv.y) * gridFreq;
            p.y -= animT * (0.55 + 0.30 * fl);
            p.x += sin(animT * (0.7 + 0.2 * fl) + uv.y * 3.5 + fl * 2.1) * 0.45;

            vec2 cell = floor(p);
            vec2 local = fract(p) - vec2(0.5);
            vec2 rnd = hash22(cell + vec2(fl * 31.7, fl * 13.3));
            float spawn = step(0.45 - 0.32 * paramA, rnd.x);
            vec2 center = (rnd - vec2(0.5)) * 0.52;
            float rad = (0.08 + 0.20 * paramB) * mix(1.25, 0.65, fl / 2.0);
            float d = length(local - center);
            float disc = smoothstep(rad, rad * 0.25, d);
            float rim = smoothstep(rad * 1.05, rad * 0.72, d) * 0.35;
            bokehAcc += tintCol * spawn * (disc * 0.65 + rim) * mix(0.55, 0.95, 1.0 - fl / 3.0);
        }
        outRgb = screenBlend(origRgb, bokehAcc * (0.85 * effInt));
    } else if (mode == 5) {
        // 5: sparks (rising glowing fire sparks + warm bottom hearth glow)
        vec3 sparkAcc = vec3(0.0);
        for (int layer = 0; layer < 3; ++layer) {
            float fl = float(layer);
            float gridFreq = (10.0 + 7.0 * fl) * (0.75 + 0.65 * paramA);
            vec2 p = vec2(uv.x * aspect, uv.y) * gridFreq;
            p.y += animT * (1.35 + 0.55 * fl);
            p.x += sin(uv.y * 6.0 - animT * 2.6 + fl * 4.0) * (0.25 + 0.85 * paramB);

            vec2 cell = floor(p);
            vec2 local = fract(p) - vec2(0.5);
            vec2 rnd = hash22(cell + vec2(fl * 17.1, 53.9));
            float spawn = step(0.52 - 0.32 * paramA, rnd.x);
            vec2 off = local - (rnd - vec2(0.5)) * 0.48;
            off.y *= 0.52; // Vertical motion streak
            float d = length(off);
            float core = exp(-d * 18.0);
            float halo = exp(-d * 6.5) * 0.45;
            vec3 col = mix(vec3(1.0, 0.36, 0.05), vec3(1.0, 0.92, 0.62), clamp(core, 0.0, 1.0));
            sparkAcc += col * spawn * (core + halo);
        }
        vec3 hearth = vec3(0.95, 0.30, 0.05) * pow(clamp(uv.y, 0.0, 1.0), 2.4) * 0.22;
        outRgb = screenBlend(origRgb, (sparkAcc + hearth) * effInt);
    } else if (mode == 6) {
        // 6: lightning_bolt (procedural jagged electric bolt + secondary fork + storm glow)
        float stormStep = floor(animT * 6.0 + 0.001);
        float baseCenterX = 0.32 + 0.36 * hash11(stormStep * 5.7 + 1.2);
        float jag = (fbm2D(vec2(uv.y * 6.5, animT * 5.2 + stormStep * 3.1)) - 0.5) * 0.34;
        float mainX = baseCenterX + jag;
        float dMain = abs(uv.x - mainX) * aspect;

        float boltCore = 0.0055 / (0.0045 + dMain * dMain * 14.0);
        float boltGlow = exp(-dMain * 7.5) * 0.55;

        // Secondary fork branching from mid-height
        float forkMask = smoothstep(0.22, 0.35, uv.y) * smoothstep(0.92, 0.72, uv.y) * paramA;
        float forkX = mainX + (uv.y - 0.25) * 0.38 +
                      (fbm2D(vec2(uv.y * 11.0 + 4.3, animT * 6.5 + stormStep)) - 0.5) * 0.18;
        float dFork = abs(uv.x - forkX) * aspect;
        float forkBolt = forkMask * (0.0030 / (0.0040 + dFork * dFork * 22.0));

        vec3 arcTint = hsvToRgb(paramB, 0.68, 1.0);
        float flicker = 0.72 + 0.28 * hash11(floor(animT * 24.0 + 0.001) * 9.3);
        vec3 electric = (vec3(1.0) * clamp(boltCore + forkBolt, 0.0, 1.2) * 0.75 +
                         arcTint * (boltGlow + clamp(boltCore + forkBolt, 0.0, 1.0) * 0.65)) *
                        flicker;
        outRgb = screenBlend(origRgb, electric * effInt);
    } else if (mode == 7) {
        // 7: ember_glow (domain-warped rising smoke wisps + warm ember under-glow)
        vec2 flowUv = vec2(uv.x * aspect, uv.y) * 2.8;
        flowUv.y += animT * 0.52;
        flowUv.x += sin(uv.y * 3.2 - animT * 0.8) * 0.28;
        float warp = fbm2D(flowUv);
        float smoke = fbm2D(flowUv * 1.65 + vec2(warp * 1.4, -animT * 0.35));

        float wispMask = smoothstep(0.32, 0.85, smoke) * (0.35 + 0.65 * paramA);
        float emberGrad = pow(clamp(uv.y * 0.85 + 0.15, 0.0, 1.0), 1.8) * (0.45 + 0.75 * smoke);
        vec3 smokeRgb = vec3(0.42, 0.44, 0.50) * wispMask * 0.38;
        vec3 emberRgb = vec3(1.0, 0.34, 0.08) * emberGrad * (0.35 + 0.75 * paramB) * 0.65;
        outRgb = screenBlend(origRgb, (smokeRgb + emberRgb) * effInt);
    } else if (mode == 8) {
        // 8: fire_flames (procedural rising flame tongue turbulence parameterized by density & warmth)
        float heightSpan = 0.36 + 0.52 * paramA;
        float heightNorm = clamp((uv.y - (1.0 - heightSpan)) / max(heightSpan, 0.05), 0.0, 1.0);
        vec2 baseCoord = vec2(uv.x * aspect * 4.4, uv.y * 3.6);
        float sway = sin(uv.y * 5.2 - animT * 3.4) * 0.24;
        float warp = fbm2D(baseCoord + vec2(sway, animT * 2.1));
        float tongues = fbm2D(vec2(baseCoord.x * 1.85 + (warp - 0.5) * 1.9,
                                   baseCoord.y * 1.65 + animT * 3.25));
        float detail = valueNoise2D(vec2(baseCoord.x * 4.2 - warp * 2.0,
                                         baseCoord.y * 4.0 + animT * 5.4));

        float flameField = (tongues * 0.72 + detail * 0.28) * pow(heightNorm, 0.85) +
                           pow(heightNorm, 2.3) * (0.35 + 0.30 * paramA);
        float outerFlame = smoothstep(0.34, 0.68, flameField);
        float midFlame = smoothstep(0.54, 0.84, flameField);
        float hotCore = smoothstep(0.76, 0.98, flameField);

        vec3 deepFire = mix(vec3(0.82, 0.14, 0.28), vec3(0.95, 0.22, 0.03), paramB);
        vec3 midOrange = mix(vec3(0.98, 0.45, 0.12), vec3(1.0, 0.58, 0.08), paramB);
        vec3 whiteHot = vec3(1.0, 0.96, 0.74);

        vec3 fireRgb = deepFire * outerFlame * 0.85 +
                       midOrange * midFlame * 0.75 +
                       whiteHot * hotCore * 0.65;
        outRgb = screenBlend(origRgb, clamp(fireRgb, 0.0, 1.4) * effInt);
    } else if (mode == 9) {
        // 9: smoke_mist (volumetric rolling multi-octave smoke & mist drift)
        vec2 p1 = vec2(uv.x * aspect * 2.1 - animT * 0.36, uv.y * 1.9 + animT * 0.18);
        vec2 p2 = vec2(uv.x * aspect * 3.7 + animT * 0.22, uv.y * 3.2 + animT * 0.31);
        float curl = fbm2D(p1);
        float plumeA = fbm2D(p1 * 1.35 + vec2(curl * 1.25, -curl * 0.85));
        float plumeB = fbm2D(p2 + vec2(-curl * 0.95, animT * 0.14));

        float rawMist = plumeA * 0.64 + plumeB * 0.36;
        float floorLift = mix(0.72, 1.0, smoothstep(0.10, 0.95, uv.y));
        float mistMask = smoothstep(0.52 - 0.30 * paramA, 0.90, rawMist * floorLift) *
                         (0.38 + 0.62 * paramA);

        vec3 coolMist = vec3(0.62, 0.71, 0.84);
        vec3 warmMist = vec3(0.93, 0.78, 0.60);
        vec3 mistCol = mix(coolMist, warmMist, paramB);

        float fogAlpha = clamp(mistMask * 0.62 * effInt, 0.0, 0.85);
        vec3 scattered = mix(origRgb, mistCol, fogAlpha);
        outRgb = screenBlend(scattered, mistCol * (mistMask * 0.22 * effInt));
    } else if (mode == 10) {
        // 10: anamorphic_flare (resolution-independent wide horizontal highlight streak + cinema beam)
        float halfSpanUv = 0.04 + 0.26 * paramA;
        float stepUvX = halfSpanUv / 8.0;
        float streakAcc = 0.0;
        float wSum = 0.0;
        for (int i = -8; i <= 8; ++i) {
            float fi = float(i);
            float dist01 = abs(fi) / 8.0;
            float w = exp(-dist01 * 1.85);
            vec4 sp = fetchPremul(uv + vec2(fi * stepUvX, 0.0));
            vec3 sRgb = (sp.a > 0.0001) ? clamp(sp.rgb / sp.a, 0.0, 1.0) : vec3(0.0);
            float lum = dot(sRgb, vec3(0.2126, 0.7152, 0.0722));
            streakAcc += smoothstep(0.42, 0.90, lum) * sp.a * w;
            wSum += w;
        }
        float sceneStreak = streakAcc / max(wSum, 0.0001);

        // Subtle animated horizontal optical beam so even dark/flat shots exhibit anamorphic character
        float beamY = 0.46 + ((speed > 0.001) ? sin(animT * 1.35) * 0.08 : 0.0);
        float beamX = 0.50 + ((speed > 0.001) ? cos(animT * 1.05) * 0.16 : 0.0);
        float beamLine = exp(-abs(uv.y - beamY) * 44.0) *
                         exp(-abs(uv.x - beamX) * (2.6 - 1.6 * paramA)) * 0.68;
        float beamCore = exp(-length(vec2((uv.x - beamX) * aspect * 0.65, (uv.y - beamY) * 2.4)) * 15.0) * 0.42;

        vec3 cyanAnamorphic = vec3(0.14, 0.72, 1.0);
        vec3 amberAnamorphic = vec3(1.0, 0.70, 0.24);
        vec3 streakTint = mix(cyanAnamorphic, amberAnamorphic, paramB);

        vec3 flareAdd = streakTint * (sceneStreak * (1.75 + 0.90 * paramA) + beamLine) +
                        vec3(1.0, 0.96, 0.90) * beamCore;
        outRgb = screenBlend(origRgb, clamp(flareAdd, 0.0, 1.25) * effInt);
    } else {
        // 11: dreamy_halation (cinematic red/orange film highlight bleed + soft pro-mist diffusion)
        float breath = 1.0 + ((speed > 0.001) ? 0.10 * sin(animT * 2.4) : 0.0);
        vec2 innerStep = texel * (1.6 + 5.5 * paramA) * breath;
        vec2 outerStep = texel * (4.0 + 15.0 * paramA) * breath;

        vec3 mistAcc = vec3(0.0);
        float redBleedAcc = 0.0;
        float wSum = 0.0;
        for (int iy = -2; iy <= 2; ++iy) {
            for (int ix = -2; ix <= 2; ++ix) {
                float r2 = float(ix * ix + iy * iy);
                float w = exp(-r2 * 0.28);
                vec2 dir = vec2(float(ix), float(iy));

                vec4 spIn = fetchPremul(uv + dir * innerStep);
                vec3 rgbIn = (spIn.a > 0.0001) ? clamp(spIn.rgb / spIn.a, 0.0, 1.0) : vec3(0.0);
                float lumIn = dot(rgbIn, vec3(0.2126, 0.7152, 0.0722));
                mistAcc += rgbIn * smoothstep(0.32, 0.88, lumIn) * spIn.a * w;

                vec4 spOut = fetchPremul(uv + dir * outerStep);
                vec3 rgbOut = (spOut.a > 0.0001) ? clamp(spOut.rgb / spOut.a, 0.0, 1.0) : vec3(0.0);
                float lumOut = dot(rgbOut, vec3(0.2126, 0.7152, 0.0722));
                redBleedAcc += smoothstep(0.38, 0.85, lumOut) * spOut.a * w;

                wSum += w;
            }
        }
        vec3 proMist = (mistAcc / max(wSum, 0.0001)) * vec3(1.0, 0.93, 0.86) * 0.52;
        float halationHalo = redBleedAcc / max(wSum, 0.0001);
        vec3 halationRgb = vec3(1.0, 0.28 + 0.18 * paramB, 0.06) *
                           (halationHalo * (0.45 + 0.65 * paramB));
        vec3 filmBase = clamp(origRgb * (1.0 - 0.04 * effInt) +
                                  vec3(0.028, 0.014, 0.018) * effInt * breath,
                              0.0,
                              1.0);
        outRgb = screenBlend(filmBase, (proMist + halationRgb) * effInt);
    }

    vec3 finalStraight = mix(origRgb, clamp(outRgb, 0.0, 1.0), maskWeight);
    float outAlpha = clamp(alpha * passOp, 0.0, 1.0);
    fragColor = vec4(finalStraight * outAlpha, outAlpha);
}
