#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Consolidated single-pass GPU Color Grading (`color_grade.frag`):
// - colorParams:      x=exposure, y=contrast, z=highlights, w=shadows
// - solidColor:       x=whites, y=blacks, z=temperature, w=tint
// - extraParams0:     x=vibrance, y=saturation, z=wheelLumaMix, w=wheelsActive(0/1)
// - extraParams1:     x=primaryCurvesActive(0/1), y=secondaryCurvesActive(0/1), z=lutSize(0 or 2..65), w=lutIntensity(0..1)
// - opacityAndOrient: x=finalLayerOpacity, z=flipSampleY(0/1)
// - gradeWheelLift:   rgba = lift.{r,g,b,luma}
// - gradeWheelGamma:  rgba = gamma.{r,g,b,luma}
// - gradeWheelGain:   rgba = gain.{r,g,b,luma}
// - gradeWheelOffset: rgba = offset.{r,g,b,luma}
// - gradeLutMin:      xyz=domainMin, w=curveLutWidth (256.0)
// - gradeLutMax:      xyz=domainMax, w=gradeEnabled(0/1)
// - gradeHsl[8]:      xyz=hueShift, saturationShift, lightnessShift (Red .. Magenta)
// - gradeDetail:      x=sharpen(0..1), y=hslSecondaryActive(0/1)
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
layout(binding = 2) uniform sampler2D uTexCurveLut;
layout(binding = 3) uniform sampler2D uTexLut3D;

const vec3 kLuma709 = vec3(0.2126, 0.7152, 0.0722);
const float kSharpenGain = 2.0; // Same value as `core::kSharpenGain`

float curveCoordU(float val01, float lutWidth) {
    float w = max(2.0, lutWidth);
    return (clamp(val01, 0.0, 1.0) * (w - 1.0) + 0.5) / w;
}

vec3 rgbToHsv(vec3 rgb) {
    float maxC = max(rgb.r, max(rgb.g, rgb.b));
    float minC = min(rgb.r, min(rgb.g, rgb.b));
    float delta = maxC - minC;

    float h = 0.0;
    if (delta > 0.000001) {
        if (maxC == rgb.r) {
            h = (rgb.g - rgb.b) / delta;
            if (h < 0.0) {
                h += 6.0;
            }
        } else if (maxC == rgb.g) {
            h = ((rgb.b - rgb.r) / delta) + 2.0;
        } else {
            h = ((rgb.r - rgb.g) / delta) + 4.0;
        }
        h /= 6.0;
    }
    float s = (maxC > 0.000001) ? (delta / maxC) : 0.0;
    return vec3(clamp(h, 0.0, 1.0), clamp(s, 0.0, 1.0), maxC);
}

vec3 hsvToRgb(vec3 hsv) {
    float h = fract(hsv.x);
    float s = clamp(hsv.y, 0.0, 1.0);
    float v = max(0.0, hsv.z);
    if (s <= 0.000001) {
        return vec3(v);
    }

    float sector = h * 6.0;
    int idx = int(floor(sector)) % 6;
    float f = sector - floor(sector);
    float p = v * (1.0 - s);
    float q = v * (1.0 - s * f);
    float t = v * (1.0 - s * (1.0 - f));

    if (idx == 0) return vec3(v, t, p);
    if (idx == 1) return vec3(q, v, p);
    if (idx == 2) return vec3(p, v, t);
    if (idx == 3) return vec3(p, q, v);
    if (idx == 4) return vec3(t, p, v);
    return vec3(v, p, q);
}

vec3 fetchLutVertex(int lutSize, int ir, int ig, int ib) {
    // Packed 2D strip atlas (`width = N * N`, `height = N`): `x = ib * N + ir`, `y = ig`
    return texelFetch(uTexLut3D, ivec2(ib * lutSize + ir, ig), 0).rgb;
}

vec3 sampleLut3DTetrahedral(vec3 rgb, int lutSize, vec3 domMin, vec3 domMax) {
    vec3 safeSpan = max(domMax - domMin, vec3(0.000001));
    vec3 normPos = clamp((rgb - domMin) / safeSpan, 0.0, 1.0) * float(lutSize - 1);

    ivec3 maxBase = ivec3(lutSize - 2);
    ivec3 i0 = clamp(ivec3(floor(normPos)), ivec3(0), maxBase);
    ivec3 i1 = i0 + ivec3(1);
    vec3 d = clamp(normPos - vec3(i0), 0.0, 1.0);

    float dr = d.r;
    float dg = d.g;
    float db = d.b;

    vec3 c000 = fetchLutVertex(lutSize, i0.x, i0.y, i0.z);
    vec3 c111 = fetchLutVertex(lutSize, i1.x, i1.y, i1.z);

    if (dr >= dg) {
        if (dg >= db) {
            vec3 c100 = fetchLutVertex(lutSize, i1.x, i0.y, i0.z);
            vec3 c110 = fetchLutVertex(lutSize, i1.x, i1.y, i0.z);
            return (1.0 - dr) * c000 + (dr - dg) * c100 + (dg - db) * c110 + db * c111;
        }
        if (dr >= db) {
            vec3 c100 = fetchLutVertex(lutSize, i1.x, i0.y, i0.z);
            vec3 c101 = fetchLutVertex(lutSize, i1.x, i0.y, i1.z);
            return (1.0 - dr) * c000 + (dr - db) * c100 + (db - dg) * c101 + dg * c111;
        }
        vec3 c001 = fetchLutVertex(lutSize, i0.x, i0.y, i1.z);
        vec3 c101 = fetchLutVertex(lutSize, i1.x, i0.y, i1.z);
        return (1.0 - db) * c000 + (db - dr) * c001 + (dr - dg) * c101 + dg * c111;
    }

    if (db > dg) {
        vec3 c001 = fetchLutVertex(lutSize, i0.x, i0.y, i1.z);
        vec3 c011 = fetchLutVertex(lutSize, i0.x, i1.y, i1.z);
        return (1.0 - db) * c000 + (db - dg) * c001 + (dg - dr) * c011 + dr * c111;
    }
    if (db > dr) {
        vec3 c010 = fetchLutVertex(lutSize, i0.x, i1.y, i0.z);
        vec3 c011 = fetchLutVertex(lutSize, i0.x, i1.y, i1.z);
        return (1.0 - dg) * c000 + (dg - db) * c010 + (db - dr) * c011 + dr * c111;
    }
    vec3 c010 = fetchLutVertex(lutSize, i0.x, i1.y, i0.z);
    vec3 c110 = fetchLutVertex(lutSize, i1.x, i1.y, i0.z);
    return (1.0 - dg) * c000 + (dg - dr) * c010 + (dr - db) * c110 + db * c111;
}

// Unsharp mask on the ungraded source: difference to a 3x3 Gaussian, luma only so edges gain no
// colour fringes. Neighbours are alpha-weighted, so a clip's own border is not seen as an edge.
vec3 sharpenRgb(vec3 rgb, vec2 uv, float alpha, float amount) {
    vec2 texel = 1.0 / vec2(textureSize(uTexInput, 0));
    float lumaSum = dot(rgb, kLuma709) * alpha * 4.0;
    float alphaSum = alpha * 4.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            float w = (x == 0 || y == 0) ? 2.0 : 1.0;
            vec4 s = textureLod(uTexInput, clamp(uv + vec2(float(x), float(y)) * texel, 0.0, 1.0), 0.0);
            lumaSum += dot(s.rgb, kLuma709) * w;
            alphaSum += s.a * w;
        }
    }
    float detail = dot(rgb, kLuma709) - lumaSum / max(alphaSum, 0.00001);
    return clamp(rgb + vec3(detail * amount * kSharpenGain), 0.0, 1.0);
}

// Every hue lies between two range centres and blends their shifts with a smoothstep, so the
// selection has no hard edges and the weights always add up to one.
vec3 applyHslSecondary(vec3 rgb) {
    const float centers[9] = float[9](0.0, 30.0, 60.0, 120.0, 180.0, 240.0, 270.0, 300.0, 360.0);

    float maxC = max(rgb.r, max(rgb.g, rgb.b));
    float minC = min(rgb.r, min(rgb.g, rgb.b));
    float chroma = maxC - minC;
    float gate = smoothstep(0.01, 0.12, chroma); // Near-grey pixels have no reliable hue
    if (gate <= 0.0) {
        return rgb;
    }

    float hue = rgbToHsv(rgb).x;
    float hueDeg = hue * 360.0;
    vec3 shift = vec3(0.0);
    for (int i = 0; i < 8; ++i) {
        if (hueDeg >= centers[i] && (hueDeg < centers[i + 1] || i == 7)) {
            float t = smoothstep(centers[i], centers[i + 1], hueDeg);
            shift = gate * mix(ubo.gradeHsl[i].xyz, ubo.gradeHsl[(i + 1) % 8].xyz, t);
        }
    }

    float light = 0.5 * (maxC + minC);
    float sat = clamp(chroma / max(1.0 - abs(2.0 * light - 1.0), 0.0001), 0.0, 1.0);
    hue += shift.x / 12.0; // 30 of 360 degrees
    sat = clamp(sat * (1.0 + shift.y), 0.0, 1.0);
    light += 0.5 * shift.z * (shift.z > 0.0 ? 1.0 - light : light);

    float newChroma = sat * (1.0 - abs(2.0 * light - 1.0));
    vec3 pure = clamp(abs(fract(vec3(hue) + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
    return clamp(vec3(light) + (pure - 0.5) * newChroma, 0.0, 1.0);
}

void main() {
    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 premul = texture(uTexInput, uv);
    float alpha = clamp(premul.a, 0.0, 1.0);
    if (alpha <= 0.00001) {
        fragColor = vec4(0.0);
        return;
    }

    vec3 rgb = clamp(premul.rgb / alpha, 0.0, 1.0);
    float outAlpha = clamp(alpha * ubo.opacityAndOrient.x, 0.0, 1.0);

    // Identity / Bypass fast-path
    if (ubo.gradeLutMax.w < 0.5) {
        fragColor = vec4(rgb * outAlpha, outAlpha);
        return;
    }

    // 0. Sharpen (the eight extra texture reads are skipped entirely at zero)
    if (ubo.gradeDetail.x > 0.00001) {
        rgb = sharpenRgb(rgb, uv, alpha, min(ubo.gradeDetail.x, 1.0));
    }

    float exposure = ubo.colorParams.x;
    float contrast = ubo.colorParams.y;
    float highlights = ubo.colorParams.z;
    float shadows = ubo.colorParams.w;

    float whites = ubo.solidColor.x;
    float blacks = ubo.solidColor.y;
    float temperature = ubo.solidColor.z;
    float tint = ubo.solidColor.w;

    float vibrance = ubo.extraParams0.x;
    float saturation = ubo.extraParams0.y;
    float wheelLumaMix = clamp(ubo.extraParams0.z, 0.0, 1.0);
    bool wheelsActive = (ubo.extraParams0.w > 0.5);

    bool primaryCurvesActive = (ubo.extraParams1.x > 0.5);
    bool secondaryCurvesActive = (ubo.extraParams1.y > 0.5);
    int lutSize = int(ubo.extraParams1.z + 0.5);
    float lutIntensity = clamp(ubo.extraParams1.w, 0.0, 1.0);
    float curveLutWidth = max(2.0, ubo.gradeLutMin.w);

    // 1. White Balance + Exposure + Contrast + Zone Tone Recovery
    rgb.r += temperature * 0.18;
    rgb.g += temperature * 0.02 - tint * 0.12;
    rgb.b -= temperature * 0.18 - tint * 0.06;
    rgb = max(rgb, vec3(0.0));

    rgb *= exp2(exposure);
    rgb = (rgb - 0.5) * contrast + 0.5;

    float yTone = clamp(dot(rgb, kLuma709), 0.0, 1.0);
    float invY = 1.0 - yTone;
    float shadowMask = invY * invY;
    float highlightMask = yTone * yTone;
    float blackMask = shadowMask * shadowMask;
    float whiteMask = highlightMask * highlightMask;
    float zoneDelta = (shadows * 0.25 * shadowMask) +
                      (highlights * 0.25 * highlightMask) +
                      (blacks * 0.20 * blackMask) +
                      (whites * 0.20 * whiteMask);
    rgb = clamp(rgb + vec3(zoneDelta), 0.0, 1.0);

    // 2. Lift / Gamma / Gain / Offset Color Wheels
    if (wheelsActive) {
        float preWheelLuma = dot(rgb, kLuma709);
        vec3 liftV = 0.5 * (ubo.gradeWheelLift.rgb + vec3(ubo.gradeWheelLift.w));
        vec3 gainV = max(vec3(0.01), vec3(1.0) + ubo.gradeWheelGain.rgb + vec3(ubo.gradeWheelGain.w));
        vec3 offV = ubo.gradeWheelOffset.rgb + vec3(ubo.gradeWheelOffset.w);
        vec3 invGamma = exp2(-(ubo.gradeWheelGamma.rgb + vec3(ubo.gradeWheelGamma.w)));

        vec3 wheeled = clamp(gainV * rgb + liftV * (1.0 - rgb) + offV, 0.0, 1.0);
        wheeled = pow(wheeled, invGamma);

        if (wheelLumaMix < 0.9999) {
            float postLuma = dot(wheeled, kLuma709);
            vec3 lumaPreserved = clamp(wheeled + vec3(preWheelLuma - postLuma), 0.0, 1.0);
            rgb = mix(lumaPreserved, wheeled, wheelLumaMix);
        } else {
            rgb = wheeled;
        }
    }

    // 3. Master + R/G/B Curves & Secondary Hue Curves (`256 x 2` LUT)
    if (primaryCurvesActive) {
        float mR = texture(uTexCurveLut, vec2(curveCoordU(rgb.r, curveLutWidth), 0.25)).a;
        float mG = texture(uTexCurveLut, vec2(curveCoordU(rgb.g, curveLutWidth), 0.25)).a;
        float mB = texture(uTexCurveLut, vec2(curveCoordU(rgb.b, curveLutWidth), 0.25)).a;
        rgb.r = texture(uTexCurveLut, vec2(curveCoordU(mR, curveLutWidth), 0.25)).r;
        rgb.g = texture(uTexCurveLut, vec2(curveCoordU(mG, curveLutWidth), 0.25)).g;
        rgb.b = texture(uTexCurveLut, vec2(curveCoordU(mB, curveLutWidth), 0.25)).b;
        rgb = clamp(rgb, 0.0, 1.0);
    }

    if (secondaryCurvesActive) {
        float curY = clamp(dot(rgb, kLuma709), 0.0, 1.0);
        vec3 hsv = rgbToHsv(rgb);
        vec3 hueMods = texture(uTexCurveLut, vec2(curveCoordU(hsv.x, curveLutWidth), 0.75)).rgb;
        float lumaSatMod = texture(uTexCurveLut, vec2(curveCoordU(curY, curveLutWidth), 0.75)).a;

        float hShift = hueMods.r - 0.5;
        float hSatScale = max(0.0, hueMods.g * 2.0);
        float lSatScale = max(0.0, lumaSatMod * 2.0);
        float hLumOffset = (hueMods.b - 0.5) * 0.5;

        hsv.x = fract(hsv.x + hShift);
        hsv.y = clamp(hsv.y * hSatScale * lSatScale, 0.0, 1.0);
        rgb = hsvToRgb(hsv);
        rgb = clamp(rgb + vec3(hLumOffset * hsv.y), 0.0, 1.0);
    }

    if (ubo.gradeDetail.y > 0.5) {
        rgb = applyHslSecondary(rgb);
    }

    // 4. Selective Vibrance & Global Saturation
    float luma = dot(rgb, kLuma709);
    float maxCh = max(rgb.r, max(rgb.g, rgb.b));
    float minCh = min(rgb.r, min(rgb.g, rgb.b));
    float curSat = maxCh - minCh;
    float vibGain = 1.0 + vibrance * (1.0 - curSat);
    rgb = clamp(mix(vec3(luma), rgb, max(0.0, saturation * vibGain)), 0.0, 1.0);

    // 5. `.cube` 3D LUT with Explicit 6-Tetrahedron Interpolation
    if (lutSize >= 2 && lutIntensity > 0.00001) {
        vec3 lutRgb = sampleLut3DTetrahedral(rgb, lutSize, ubo.gradeLutMin.xyz, ubo.gradeLutMax.xyz);
        rgb = clamp(mix(rgb, lutRgb, lutIntensity), 0.0, 1.0);
    }

    fragColor = vec4(rgb * outAlpha, outAlpha);
}
