#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Filter uniform mapping inside shared `LayerUniforms`:
// - colorParams:      x=exposure, y=contrast, z=saturation, w=vibrance
// - solidColor:       x=temperature, y=tint, z=fadeLift, w=vignette
// - extraParams0:     xyz=shadowTint.rgb, w=intensity (0..1; 0.0 = exact identity!)
// - extraParams1:     xyz=highlightTint.rgb, w=unused (Phase 4 3D LUT / ColorGrade seam)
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

void main() {
    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 premul = texture(uTexInput, uv);
    float alpha = clamp(premul.a, 0.0, 1.0);
    if (alpha <= 0.00001) {
        fragColor = vec4(0.0);
        return;
    }

    float intensity = clamp(ubo.extraParams0.w, 0.0, 1.0);
    if (ubo.opacityAndOrient.w > 0.5) {
        intensity *= clamp(texture(uTexEffectMask, clamp(vOrientedUV, 0.0, 1.0)).r, 0.0, 1.0);
    }
    vec3 origRgb = clamp(premul.rgb / alpha, 0.0, 1.0);

    // Exact identity fast-path when intensity == 0.0
    if (intensity <= 0.00001) {
        float outAlpha0 = clamp(alpha * ubo.opacityAndOrient.x, 0.0, 1.0);
        fragColor = vec4(origRgb * outAlpha0, outAlpha0);
        return;
    }

    float exposure = ubo.colorParams.x;
    float contrast = ubo.colorParams.y;
    float saturation = ubo.colorParams.z;
    float vibrance = ubo.colorParams.w;

    float temperature = ubo.solidColor.x;
    float tint = ubo.solidColor.y;
    float fadeLift = clamp(ubo.solidColor.z, 0.0, 0.5);
    float vignette = clamp(ubo.solidColor.w, 0.0, 1.0);

    vec3 shadowTint = ubo.extraParams0.xyz;
    vec3 highlightTint = ubo.extraParams1.xyz;

    // 1. Exposure (stops)
    vec3 rgb = origRgb * exp2(exposure);

    // 2. Temperature (Warm/Cool) & Tint (Green/Magenta)
    rgb.r += temperature * 0.20;
    rgb.g += temperature * 0.03 - tint * 0.12;
    rgb.b -= temperature * 0.20 - tint * 0.06;
    rgb = clamp(rgb, 0.0, 1.0);

    // 3. Contrast around midpoint 0.5 & Matte Black Fade Lift
    rgb = (rgb - 0.5) * contrast + 0.5;
    rgb = clamp(rgb, 0.0, 1.0);
    rgb = vec3(fadeLift) + rgb * (1.0 - fadeLift);

    // 4. Shadow / Highlight Split-Toning
    const vec3 kLumaWeights = vec3(0.2126, 0.7152, 0.0722);
    float luma = dot(rgb, kLumaWeights);
    rgb += shadowTint * (1.0 - luma) + highlightTint * luma;
    rgb = clamp(rgb, 0.0, 1.0);

    // 5. Selective Vibrance & Global Saturation
    luma = dot(rgb, kLumaWeights);
    float maxCh = max(rgb.r, max(rgb.g, rgb.b));
    float minCh = min(rgb.r, min(rgb.g, rgb.b));
    float curSat = maxCh - minCh;
    float vibGain = 1.0 + vibrance * (1.0 - curSat);
    rgb = mix(vec3(luma), rgb, max(0.0, saturation * vibGain));
    if (saturation <= 0.0) {
        // Black-and-white looks are toned after the color is gone (sepia, silver blue)
        rgb += shadowTint * (1.0 - luma) + highlightTint * luma;
    }
    rgb = clamp(rgb, 0.0, 1.0);

    // 6. Smooth Radial Vignette
    if (vignette > 0.001) {
        vec2 centered = (vOrientedUV - vec2(0.5)) * vec2(1.25, 1.25);
        float dist = length(centered);
        float vigMask = 1.0 - vignette * smoothstep(0.35, 1.05, dist);
        rgb *= clamp(vigMask, 0.0, 1.0);
    }

    vec3 blendedRgb = mix(origRgb, clamp(rgb, 0.0, 1.0), intensity);
    float outAlpha = clamp(alpha * ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = vec4(blendedRgb * outAlpha, outAlpha);
}
