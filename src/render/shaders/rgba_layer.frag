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
    vec4 colorParams;
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuad, z=flipSampleY, w=hasUserMask(0/1)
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

layout(binding = 1) uniform sampler2D uTexRgba;
layout(binding = 2) uniform sampler2D uTexUnusedUV;
layout(binding = 3) uniform sampler2D uTexMask;

vec2 mirrored(vec2 uv) {
    return clamp(1.0 - abs(1.0 - mod(abs(uv), 2.0)), 0.0, 1.0);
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

    // Mirrored borders of a stabilized clip, as in nv12_layer.frag
    vec2 uv = (ubo.extraParams1.z > 1.0005)
                  ? mirrored(vec2(0.5) + (vSampleUV - vec2(0.5)) * ubo.extraParams1.z)
                  : clamp(vSampleUV, 0.0, 1.0);
    vec4 premul = texture(uTexRgba, uv);

    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    if (ubo.opacityAndOrient.w > 0.5) {
        float maskAlpha = clamp(texture(uTexMask, clamp(vOrientedUV, 0.0, 1.0)).r, 0.0, 1.0);
        op *= maskAlpha;
    }
    fragColor = clamp(premul * op, 0.0, 1.0);
}
