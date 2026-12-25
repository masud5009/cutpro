#version 440

// GPU face retouch, body retouch, and makeup shader (up to 4 tracked faces per frame).
// Runs in source texture space using `sourceRotQuad` to operate in upright `[0..1]^2` coordinates
// matching `IFaceFinder` and `TrackedFaceSample`. When no active face has confidence > 0, returns
// the source sample unchanged.

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

struct GpuFace {
    vec4 box;     // upright x, y, width, height
    vec4 eyes;    // leftEye.xy, rightEye.xy (upright)
    vec4 mouth;   // mouth.xy, confidence, headTiltRad
    vec4 pad;     // reserved
};

layout(std140, binding = 0) uniform BeautyUniforms {
    // Header layout MUST match `compositor.vert` `LayerUniforms` through offset 320 (`perspective3D`).
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;
    vec4 colorParams;
    vec4 opacityAndOrient; // z = flipSampleY, w = unused
    vec4 solidColor;
    vec4 extraParams0;
    vec4 extraParams1;
    vec4 gradeWheelLift;
    vec4 gradeWheelGamma;
    vec4 gradeWheelGain;
    vec4 gradeWheelOffset;
    vec4 gradeLutMin;
    vec4 gradeLutMax;
    vec4 perspective3D;    // kept zero for exact 2D orthographic fast-path
    vec4 frameInfo;        // x = texelX, y = texelY, z = faceCount, w = sourceRotQuad (0..3)
    vec4 faceParams0;      // smooth, evenTone, brighten, darkCircles
    vec4 faceParams1;      // brightenEyes, whitenTeeth, slimFace, enlargeEyes
    vec4 faceParams2;      // noseSize, bodySlim, bodyWaist, bodyLegs
    vec4 bodyParams;       // bodyShoulders, bodyEnabled, uprightAspect (w/h), reserved
    vec4 lipColor;         // r, g, b, strength
    vec4 blushColor;       // r, g, b, strength
    vec4 shadowColor;      // r, g, b, strength
    vec4 browColor;        // r, g, b, strength
    GpuFace faces[4];
} ubo;

layout(binding = 1) uniform sampler2D uTexFrame;

vec2 storedToUpright(vec2 p, int rotQuad) {
    if (rotQuad == 1) return vec2(1.0 - p.y, p.x);
    if (rotQuad == 2) return vec2(1.0 - p.x, 1.0 - p.y);
    if (rotQuad == 3) return vec2(p.y, 1.0 - p.x);
    return p;
}

vec2 uprightToStored(vec2 p, int rotQuad) {
    if (rotQuad == 1) return vec2(p.y, 1.0 - p.x);
    if (rotQuad == 2) return vec2(1.0 - p.x, 1.0 - p.y);
    if (rotQuad == 3) return vec2(1.0 - p.y, p.x);
    return p;
}

vec2 rotVec(vec2 v, float angle) {
    float c = cos(angle);
    float s = sin(angle);
    return vec2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// Soft-edged rotated ellipse in upright normalized coordinates (aspect-corrected for circularity).
float softEllipse(vec2 p, vec2 center, vec2 radii, float angle, float aspect, float outer) {
    vec2 d = p - center;
    d.x *= aspect;
    vec2 r = vec2(max(radii.x * aspect, 1e-4), max(radii.y, 1e-4));
    vec2 dr = rotVec(d, -angle) / r;
    float dist = length(dr);
    return 1.0 - smoothstep(2.0 - outer, outer, dist);
}

vec3 rgbToYcc(vec3 rgb) {
    float y = dot(rgb, vec3(0.299, 0.587, 0.114));
    float cb = (rgb.b - y) / 1.772;
    float cr = (rgb.r - y) / 1.402;
    return vec3(y, cb, cr);
}

vec3 yccToRgb(vec3 ycc) {
    float r = ycc.x + 1.402 * ycc.z;
    float g = ycc.x - 0.344136 * ycc.y - 0.714136 * ycc.z;
    float b = ycc.x + 1.772 * ycc.y;
    return clamp(vec3(r, g, b), 0.0, 1.0);
}

vec2 sampleFrameUpright(vec2 uprightP, int rotQuad, out vec3 outRgb) {
    vec2 sp = clamp(uprightToStored(uprightP, rotQuad), 0.0, 1.0);
    outRgb = texture(uTexFrame, sp).rgb;
    return sp;
}

vec3 sampleLocalSkinYcc(GpuFace f, int rotQuad) {
    float fx = f.box.x;
    float fy = f.box.y;
    float fw = f.box.z;
    float fh = f.box.w;
    vec3 s0, s1, s2, s3;
    sampleFrameUpright(vec2(fx + 0.27 * fw, fy + 0.62 * fh), rotQuad, s0);
    sampleFrameUpright(vec2(fx + 0.73 * fw, fy + 0.62 * fh), rotQuad, s1);
    sampleFrameUpright(vec2(fx + 0.50 * fw, fy + 0.54 * fh), rotQuad, s2);
    sampleFrameUpright(vec2(fx + 0.50 * fw, fy + 0.16 * fh), rotQuad, s3);
    vec3 meanRgb = (s0 + s1 + s2 + s3) * 0.25;
    return rgbToYcc(meanRgb);
}

void main() {
    int faceCount = int(ubo.frameInfo.z + 0.5);
    int rotQuad = int(ubo.frameInfo.w + 0.5);
    vec2 texel = ubo.frameInfo.xy;
    float aspect = max(0.25, ubo.bodyParams.z);

    if (faceCount <= 0) {
        fragColor = texture(uTexFrame, clamp(vSampleUV, 0.0, 1.0));
        return;
    }

    vec2 p = storedToUpright(clamp(vSampleUV, 0.0, 1.0), rotQuad);
    vec2 warpedP = p;

    float slimFace = ubo.faceParams1.z;
    float enlargeEyes = ubo.faceParams1.w;
    float noseSize = ubo.faceParams2.x;
    float bodySlim = ubo.faceParams2.y;
    float bodyWaist = ubo.faceParams2.z;
    float bodyLegs = ubo.faceParams2.w;
    float bodyShoulders = ubo.bodyParams.x;
    bool bodyEnabled = ubo.bodyParams.y > 0.5;

    // ---- 1. Shape warping (face & optional body) ----
    for (int i = 0; i < 4; ++i) {
        if (i >= faceCount) break;
        GpuFace f = ubo.faces[i];
        float conf = f.mouth.z;
        if (conf <= 0.005) continue;

        float fw = max(f.box.z, 0.01);
        float fh = max(f.box.w, 0.01);
        vec2 fCenter = f.box.xy + vec2(fw * 0.5, fh * 0.5);
        vec2 eyeL = f.eyes.xy;
        vec2 eyeR = f.eyes.zw;
        vec2 eyeMid = (eyeL + eyeR) * 0.5;
        vec2 mouth = f.mouth.xy;
        vec2 nose = mix(eyeMid, mouth, 0.54);
        float tilt = f.mouth.w;

        // Slim face: pull cheeks & jaw gently inward along head axis; leave forehead/eyes/bg alone
        if (slimFace > 0.001) {
            vec2 rel = rotVec(p - fCenter, -tilt);
            float u = rel.x / (0.5 * fw);
            float v = (rel.y + 0.5 * fh) / fh;
            float down = smoothstep(0.30, 0.72, v) * (1.0 - smoothstep(0.98, 1.28, v));
            float across = smoothstep(0.0, 0.75, abs(u)) * (1.0 - smoothstep(1.05, 1.95, abs(u)));
            float shift = 0.12 * slimFace * conf * down * across * 0.5 * fw;
            vec2 offsetLocal = vec2(sign(rel.x) * shift, 0.0);
            warpedP += rotVec(offsetLocal, tilt);
        }

        // Enlarge eyes: radial smooth magnification centered on each eye
        if (enlargeEyes > 0.001) {
            float eyeRadius = 0.18 * fw * aspect;
            for (int e = 0; e < 2; ++e) {
                vec2 ec = (e == 0) ? eyeL : eyeR;
                vec2 d = p - ec;
                vec2 dAsp = vec2(d.x * aspect, d.y);
                float dn = length(dAsp) / max(eyeRadius, 1e-4);
                if (dn < 1.0) {
                    float pull = 0.28 * enlargeEyes * conf * (1.0 - dn) * (1.0 - dn) * (1.0 + 2.0 * dn);
                    warpedP -= d * pull;
                }
            }
        }

        // Nose size: gentle radial pinch (negative) or expand (positive) centered on nose tip/bridge
        if (abs(noseSize) > 0.001) {
            float noseRadius = 0.22 * fw * aspect;
            vec2 d = p - nose;
            vec2 dAsp = vec2(d.x * aspect, d.y);
            float dn = length(dAsp) / max(noseRadius, 1e-4);
            if (dn < 1.0) {
                float s = -0.22 * noseSize * conf * (1.0 - dn) * (1.0 - dn) * (1.0 + 1.5 * dn);
                warpedP -= d * s;
            }
        }
    }

    // Body warping uses the primary (largest/highest-confidence) face when full torso fits in frame
    if (bodyEnabled && (abs(bodySlim) > 0.001 || abs(bodyWaist) > 0.001 ||
                        abs(bodyLegs) > 0.001 || abs(bodyShoulders) > 0.001)) {
        GpuFace pf = ubo.faces[0];
        float conf = pf.mouth.z;
        if (conf > 0.005) {
            float head = 1.35 * pf.box.w;
            float crown = pf.box.y - 0.28 * pf.box.w;
            float cx = pf.box.x + 0.5 * pf.box.z;
            float neck = crown + 1.2 * head;
            float shoulders = crown + 1.75 * head;
            float waist = crown + 3.1 * head;
            float hips = crown + 4.1 * head;

            // Horizontal torso/waist/shoulder shaping with tight lateral falloff to minimize bg bending
            if (abs(bodySlim) > 0.001 || abs(bodyWaist) > 0.001 || abs(bodyShoulders) > 0.001) {
                float edge = 0.85 * head / aspect;
                float reach = 2.15 * edge;
                float below = smoothstep(neck, shoulders, p.y);
                float waistBump = exp(-pow((p.y - waist) / max(0.02, 0.58 * head), 2.0) * 0.5);
                float shoulderBump = exp(-pow((p.y - shoulders) / max(0.02, 0.44 * head), 2.0) * 0.5);
                float shift = (0.13 * bodySlim * below +
                               0.17 * bodyWaist * waistBump -
                               0.13 * bodyShoulders * shoulderBump * below) * conf;
                float u = abs(p.x - cx) / max(edge, 1e-4);
                float across = smoothstep(0.0, 0.85, u) * (1.0 - smoothstep(1.05, reach / max(edge, 1e-4), u));
                // Fade out smoothly at bottom/left/right frame borders
                float borderFade = smoothstep(0.0, 0.04, p.x) * smoothstep(0.0, 0.04, 1.0 - p.x) *
                                   smoothstep(0.0, 0.04, 1.0 - p.y);
                warpedP.x += (p.x < cx ? -shift : shift) * across * edge * borderFade;
            }

            // Leg lengthening: gentle vertical stretch starting smoothly at the hips
            if (abs(bodyLegs) > 0.001 && p.y > hips && hips < 0.96) {
                float t = clamp((p.y - hips) / max(0.02, 1.0 - hips), 0.0, 1.0);
                float ease = t * t * (3.0 - 2.0 * t);
                float lateral = 1.0 - smoothstep(0.95 * head / aspect, 2.2 * head / aspect, abs(p.x - cx));
                float stretch = 0.14 * bodyLegs * conf * ease * (1.0 - t * 0.45) * lateral;
                warpedP.y -= stretch * (1.0 - hips);
            }
        }
    }

    vec2 sampleUV = clamp(uprightToStored(clamp(warpedP, 0.0, 1.0), rotQuad), 0.0, 1.0);
    vec4 srcTexel = texture(uTexFrame, sampleUV);
    vec3 rgb = srcTexel.rgb;
    vec3 ycc = rgbToYcc(rgb);

    float smoothAmt = ubo.faceParams0.x;
    float evenToneAmt = ubo.faceParams0.y;
    float brightenAmt = ubo.faceParams0.z;
    float darkCirclesAmt = ubo.faceParams0.w;
    float brightenEyesAmt = ubo.faceParams1.x;
    float whitenTeethAmt = ubo.faceParams1.y;

    float lipAmt = ubo.lipColor.a;
    float blushAmt = ubo.blushColor.a;
    float shadowAmt = ubo.shadowColor.a;
    float browAmt = ubo.browColor.a;

    bool needColorPass = (smoothAmt > 0.001 || evenToneAmt > 0.001 || brightenAmt > 0.001 ||
                          darkCirclesAmt > 0.001 || brightenEyesAmt > 0.001 || whitenTeethAmt > 0.001 ||
                          lipAmt > 0.001 || blushAmt > 0.001 || shadowAmt > 0.001 || browAmt > 0.001);
    if (!needColorPass) {
        fragColor = vec4(rgb, srcTexel.a);
        return;
    }

    // ---- 2. Multi-scale texture-preserving bilateral filter (computed once if skin smoothing active) ----
    vec3 smoothYcc = ycc;
    vec3 wideYcc = ycc;
    if (smoothAmt > 0.001 || evenToneAmt > 0.001) {
        float sigmaRange = mix(0.032, 0.075, max(smoothAmt, evenToneAmt));
        float fineStep = max(1.0, 2.2);
        vec3 sumFine = ycc;
        float wFine = 1.0;
        vec3 sumWide = ycc;
        float wWide = 1.0;

        for (int k = 0; k < 8; ++k) {
            float ang = float(k) * 0.78539816;
            vec2 dir = vec2(cos(ang), sin(ang));

            vec3 s1 = rgbToYcc(texture(uTexFrame, clamp(sampleUV + dir * texel * fineStep, 0.0, 1.0)).rgb);
            float d1 = abs(s1.x - ycc.x) / sigmaRange;
            float w1 = exp(-0.5 * d1 * d1);
            sumFine += s1 * w1;
            wFine += w1;

            vec3 s2 = rgbToYcc(texture(uTexFrame, clamp(sampleUV + dir * texel * 5.5, 0.0, 1.0)).rgb);
            float d2 = abs(s2.x - ycc.x) / (sigmaRange * 1.45);
            float w2 = exp(-0.5 * d2 * d2);
            sumWide += s2 * w2;
            wWide += w2;
        }
        vec3 avgFine = sumFine / wFine;
        wideYcc = sumWide / wWide;
        // Retain ~40% of high-frequency pore detail so smoothed skin stays natural, never plastic!
        float poreDetail = (ycc.x - avgFine.x) * 0.40;
        smoothYcc = vec3(clamp(wideYcc.x + poreDetail, 0.0, 1.0),
                         mix(ycc.y, wideYcc.y, 0.55),
                         mix(ycc.z, wideYcc.z, 0.55));
    }

    // ---- 3. Per-face retouch and makeup ----
    for (int i = 0; i < 4; ++i) {
        if (i >= faceCount) break;
        GpuFace f = ubo.faces[i];
        float conf = f.mouth.z;
        if (conf <= 0.005) continue;

        float fw = max(f.box.z, 0.01);
        float fh = max(f.box.w, 0.01);
        vec2 fCenter = f.box.xy + vec2(fw * 0.5, fh * 0.5);
        vec2 eyeL = f.eyes.xy;
        vec2 eyeR = f.eyes.zw;
        vec2 mouth = f.mouth.xy;
        float tilt = f.mouth.w;

        // Early bounding reject for speed on integrated GPUs
        if (abs(warpedP.x - fCenter.x) > 0.95 * fw || abs(warpedP.y - fCenter.y) > 1.05 * fh) {
            continue;
        }

        vec3 skinTone = sampleLocalSkinYcc(f, rotQuad);
        float dcb = ycc.y - skinTone.y;
        float dcr = ycc.z - skinTone.z;
        float dy = ycc.x - skinTone.x;
        float skinLike = smoothstep(0.12, 0.58,
            exp(-(dcb * dcb + dcr * dcr) / (2.0 * 0.055 * 0.055) - dy * dy / (2.0 * 0.30 * 0.30)));

        float faceOval = softEllipse(warpedP, fCenter, vec2(0.56 * fw, 0.72 * fh), tilt, aspect, 1.25);
        float keepEyes = max(
            softEllipse(warpedP, eyeL, vec2(0.15 * fw, 0.08 * fh), tilt, aspect, 1.35),
            softEllipse(warpedP, eyeR, vec2(0.15 * fw, 0.08 * fh), tilt, aspect, 1.35));
        float keepMouth = softEllipse(warpedP, mouth, vec2(0.20 * fw, 0.09 * fh), tilt, aspect, 1.35);
        float skinMask = faceOval * skinLike * (1.0 - max(keepEyes, keepMouth)) * conf;

        // Even skin tone (chroma & dark-spot leveling)
        if (evenToneAmt > 0.001 && skinMask > 0.001) {
            float m = 0.65 * evenToneAmt * skinMask;
            ycc.y = mix(ycc.y, mix(wideYcc.y, skinTone.y, 0.35), m);
            ycc.z = mix(ycc.z, mix(wideYcc.z, skinTone.z, 0.35), m);
            float darker = max(0.0, skinTone.x - ycc.x);
            float spot = smoothstep(0.02, 0.08, darker) * (1.0 - smoothstep(0.20, 0.34, darker));
            ycc.x += darker * spot * 0.45 * evenToneAmt * skinMask;
        }

        // Skin smoothing (preserving natural pore detail)
        if (smoothAmt > 0.001 && skinMask > 0.001) {
            ycc = mix(ycc, smoothYcc, smoothAmt * skinMask * 0.90);
        }

        // Skin brightening (gentle natural lift)
        if (brightenAmt > 0.001 && skinMask > 0.001) {
            float luma = clamp(ycc.x, 0.0, 1.0);
            ycc.x = mix(luma, pow(max(luma, 1e-4), 0.78), brightenAmt * skinMask * 0.75);
        }

        // Dark circles reduction under both eyes
        if (darkCirclesAmt > 0.001) {
            vec2 offDown = rotVec(vec2(0.0, 0.068 * fh), tilt);
            float under = max(
                softEllipse(warpedP, eyeL + offDown, vec2(0.13 * fw, 0.052 * fh), tilt, aspect, 1.45),
                softEllipse(warpedP, eyeR + offDown, vec2(0.13 * fw, 0.052 * fh), tilt, aspect, 1.45));
            float uMask = under * skinLike * conf * darkCirclesAmt;
            if (uMask > 0.001) {
                float lift = max(0.0, skinTone.x - ycc.x);
                ycc.x += lift * 0.65 * uMask + 0.03 * uMask;
                ycc.y = mix(ycc.y, skinTone.y, 0.45 * uMask);
                ycc.z = mix(ycc.z, skinTone.z, 0.45 * uMask);
            }
        }

        // Brighter eyes (sclera brightness & slight desaturation of redness; pupil stays dark)
        if (brightenEyesAmt > 0.001) {
            float eMask = max(
                softEllipse(warpedP, eyeL, vec2(0.105 * fw, 0.048 * fh), tilt, aspect, 1.4),
                softEllipse(warpedP, eyeR, vec2(0.105 * fw, 0.048 * fh), tilt, aspect, 1.4)) * conf;
            float a = eMask * brightenEyesAmt;
            if (a > 0.001) {
                float t = clamp(ycc.x, 0.0, 1.0);
                ycc.x += (t * t * (3.0 - 2.0 * t) - t) * 0.42 * a +
                         (1.0 - t) * 0.20 * a * smoothstep(0.22, 0.60, t);
                ycc.z *= 1.0 - 0.35 * a * t;
            }
        }

        // Whiter teeth (bright, low-redness pixels inside the mouth opening)
        if (whitenTeethAmt > 0.001) {
            float mMask = softEllipse(warpedP, mouth, vec2(0.16 * fw, 0.068 * fh), tilt, aspect, 1.35) * conf;
            float teethLike = smoothstep(0.82, 1.04, ycc.x / max(0.10, skinTone.x)) *
                              (1.0 - smoothstep(0.55, 0.92, ycc.z / max(0.02, skinTone.z)));
            float a = mMask * teethLike * whitenTeethAmt;
            if (a > 0.001) {
                ycc.y *= 1.0 - 0.72 * a;
                ycc.z *= 1.0 - 0.58 * a;
                ycc.x += (1.0 - ycc.x) * 0.26 * a;
            }
        }

        // Convert to RGB for soft natural makeup blending
        vec3 col = yccToRgb(ycc);

        // Lipstick (soft lip ellipse biased toward lip chroma, avoiding teeth)
        if (lipAmt > 0.001) {
            float lipShape = softEllipse(warpedP, mouth, vec2(0.185 * fw, 0.068 * fh), tilt, aspect, 1.35);
            // Exclude bright white teeth pixels
            float notTeeth = 1.0 - smoothstep(0.88, 1.10, ycc.x / max(0.12, skinTone.x)) *
                                   (1.0 - smoothstep(0.02, 0.06, max(0.0, ycc.z)));
            // Favor pixels warmer/redder than surrounding cheek skin
            float lipChroma = smoothstep(-0.025, 0.045, ycc.z - skinTone.z);
            float lm = lipShape * notTeeth * mix(0.45, 1.0, lipChroma) * lipAmt * conf * 0.85;
            if (lm > 0.001) {
                vec3 tinted = mix(col, ubo.lipColor.rgb * (0.45 + 0.95 * ycc.x), 0.78);
                col = mix(col, clamp(tinted, 0.0, 1.0), lm);
            }
        }

        // Blush (soft tilted cheek ovals below the eyes)
        if (blushAmt > 0.001) {
            vec2 offCheekL = rotVec(vec2(-0.04 * fw, 0.20 * fh), tilt);
            vec2 offCheekR = rotVec(vec2(0.04 * fw, 0.20 * fh), tilt);
            float bl = max(
                softEllipse(warpedP, eyeL + offCheekL, vec2(0.18 * fw, 0.11 * fh), tilt - 0.18, aspect, 1.55),
                softEllipse(warpedP, eyeR + offCheekR, vec2(0.18 * fw, 0.11 * fh), tilt + 0.18, aspect, 1.55));
            float bm = bl * skinLike * blushAmt * conf * 0.42;
            if (bm > 0.001) {
                vec3 blushTint = col * mix(vec3(1.0), ubo.blushColor.rgb * 1.15, 0.75);
                col = mix(col, clamp(blushTint, 0.0, 1.0), bm);
            }
        }

        // Eye shadow (arched soft band just above both upper eyelids)
        if (shadowAmt > 0.001) {
            vec2 offShadow = rotVec(vec2(0.0, -0.048 * fh), tilt);
            float sh = max(
                softEllipse(warpedP, eyeL + offShadow, vec2(0.135 * fw, 0.045 * fh), tilt - 0.10, aspect, 1.5),
                softEllipse(warpedP, eyeR + offShadow, vec2(0.135 * fw, 0.045 * fh), tilt + 0.10, aspect, 1.5));
            float eyeCut = max(
                softEllipse(warpedP, eyeL, vec2(0.088 * fw, 0.036 * fh), tilt, aspect, 1.25),
                softEllipse(warpedP, eyeR, vec2(0.088 * fw, 0.036 * fh), tilt, aspect, 1.25));
            float sm = sh * (1.0 - eyeCut) * shadowAmt * conf * 0.52;
            if (sm > 0.001) {
                vec3 shadowBlend = col * mix(vec3(1.0), ubo.shadowColor.rgb * 1.25, 0.80);
                col = mix(col, clamp(shadowBlend, 0.0, 1.0), sm);
            }
        }

        // Eyebrows (soft arch above eye shadow, pigment-preserving)
        if (browAmt > 0.001) {
            vec2 offBrow = rotVec(vec2(0.0, -0.115 * fh), tilt);
            float br = max(
                softEllipse(warpedP, eyeL + offBrow, vec2(0.155 * fw, 0.028 * fh), tilt - 0.12, aspect, 1.45),
                softEllipse(warpedP, eyeR + offBrow, vec2(0.155 * fw, 0.028 * fh), tilt + 0.12, aspect, 1.45));
            float hairBias = smoothstep(0.08, -0.10, ycc.x - skinTone.x);
            float brm = br * mix(0.32, 1.0, hairBias) * browAmt * conf * 0.62;
            if (brm > 0.001) {
                col = mix(col, ubo.browColor.rgb * (0.65 + 0.55 * ycc.x), brm);
            }
        }

        ycc = rgbToYcc(col);
    }

    fragColor = vec4(yccToRgb(ycc), srcTexel.a);
}
