#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform LayerUniforms {
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;
    vec4 colorParams;      // x=similarity, y=smoothness, z=spillSuppression, w=feather
    vec4 opacityAndOrient; // x=opacity, y=unused, z=flipSampleY, w=hasEffectMask(0/1)
    vec4 solidColor;       // rgb=keyColor, a=1.0
    vec4 extraParams0;     // xy=texelStep (1/w, 1/h), zw=unused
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
layout(binding = 2) uniform sampler2D uTexUnusedUV;
layout(binding = 3) uniform sampler2D uTexEffectMask;

vec3 rgbToYCbCr709(vec3 rgb) {
    float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    float cb = 0.538909 * (rgb.b - y);
    float cr = 0.635001 * (rgb.r - y);
    return vec3(y, cb, cr);
}

vec3 yCbCr709ToRgb(vec3 ycc) {
    float r = ycc.x + 1.5748 * ycc.z;
    float b = ycc.x + 1.8556 * ycc.y;
    float g = (ycc.x - 0.2126 * r - 0.0722 * b) / 0.7152;
    return clamp(vec3(r, g, b), 0.0, 1.0);
}

float evalChromaKeyMaskAt(vec2 uv, vec3 keyYcc, float lowEdge, float highEdge) {
    vec4 p = texture(uTexSrc, clamp(uv, 0.0, 1.0));
    if (p.a <= 1e-5) {
        return 0.0;
    }
    vec3 straight = clamp(p.rgb / p.a, 0.0, 1.0);
    vec3 srcYcc = rgbToYCbCr709(straight);
    vec2 dChroma = srcYcc.yz - keyYcc.yz;
    float dLuma = abs(srcYcc.x - keyYcc.x) * 0.18;
    float dist = sqrt(dot(dChroma, dChroma) + dLuma * dLuma);
    return smoothstep(lowEdge, highEdge, dist);
}

void main() {
    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 premul = texture(uTexSrc, uv);
    if (premul.a <= 1e-5) {
        fragColor = vec4(0.0);
        return;
    }

    vec3 straightRgb = clamp(premul.rgb / premul.a, 0.0, 1.0);
    vec3 keyRgb = clamp(ubo.solidColor.rgb, 0.0, 1.0);
    vec3 srcYcc = rgbToYCbCr709(straightRgb);
    vec3 keyYcc = rgbToYCbCr709(keyRgb);

    float similarity = clamp(ubo.colorParams.x, 0.0, 1.0);
    float smoothness = clamp(ubo.colorParams.y, 0.0, 1.0);
    float spill = clamp(ubo.colorParams.z, 0.0, 1.0);
    float feather = clamp(ubo.colorParams.w, 0.0, 1.0);

    float lowEdge = similarity * 0.78;
    float highEdge = lowEdge + max(0.003, smoothness * 0.45);

    float keyAlpha;
    if (feather <= 0.001) {
        keyAlpha = evalChromaKeyMaskAt(uv, keyYcc, lowEdge, highEdge);
    } else {
        vec2 stepUv = max(ubo.extraParams0.xy, vec2(1.0 / 4096.0)) * (feather * 4.5);
        const float kw[3] = float[3](1.0, 2.0, 1.0);
        float acc = 0.0;
        float wSum = 0.0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                float w = kw[dx + 1] * kw[dy + 1];
                acc += evalChromaKeyMaskAt(
                           uv + vec2(float(dx), float(dy)) * stepUv,
                           keyYcc,
                           lowEdge,
                           highEdge) * w;
                wSum += w;
            }
        }
        keyAlpha = acc / wSum;
    }

    // Directional CbCr projection + bounce-luma spill suppression
    float outY = srcYcc.x;
    vec2 outCbCr = srcYcc.yz;
    float keyMag = length(keyYcc.yz);
    if (keyMag > 0.02 && spill > 0.001) {
        vec2 keyDir = keyYcc.yz / keyMag;
        float proj = dot(outCbCr, keyDir);
        if (proj > 0.0) {
            float removeAmt = proj * spill;
            outCbCr -= keyDir * removeAmt;
            outY = clamp(outY - removeAmt * 0.42, 0.0, 1.0);
        }
    }
    vec3 despilledRgb = yCbCr709ToRgb(vec3(outY, outCbCr));

    float fxWeight = 1.0;
    if (ubo.opacityAndOrient.w > 0.5) {
        fxWeight = clamp(texture(uTexEffectMask, clamp(vOrientedUV, 0.0, 1.0)).r, 0.0, 1.0);
    }

    vec3 finalStraight = mix(straightRgb, despilledRgb, fxWeight);
    float effKeyAlpha = mix(1.0, keyAlpha, fxWeight);
    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    float outAlpha = clamp(premul.a * effKeyAlpha * op, 0.0, 1.0);
    fragColor = vec4(finalStraight * outAlpha, outAlpha);
}
