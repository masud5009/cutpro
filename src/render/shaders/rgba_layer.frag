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
    vec4 opacityAndOrient;
    vec4 solidColor;
    vec4 extraParams0;
    vec4 extraParams1;
} ubo;

layout(binding = 1) uniform sampler2D uTexRgba;
layout(binding = 2) uniform sampler2D uTexUnusedUV;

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

    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 premul = texture(uTexRgba, uv);

    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = clamp(premul * op, 0.0, 1.0);
}
