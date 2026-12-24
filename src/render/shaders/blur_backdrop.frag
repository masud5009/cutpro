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
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuad, z=flipSampleY, w=unused
    vec4 solidColor;
    vec4 extraParams0;     // xy=stepUv (1D blur axis step), z=darkenFactor(0..0.85), w=unused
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
layout(binding = 3) uniform sampler2D uTexUnusedMatte;

void main() {
    vec2 baseUv = clamp(vSampleUV, 0.0, 1.0);
    vec2 stepUv = ubo.extraParams0.xy;

    vec4 blurred;
    if (dot(stepUv, stepUv) <= 1e-12) {
        blurred = texture(uTexSrc, baseUv);
    } else {
        const float kWeights[7] = float[7](
            0.153388, 0.142765, 0.114976, 0.079948, 0.048009, 0.024894, 0.011145
        );
        vec4 acc = texture(uTexSrc, baseUv) * kWeights[0];
        float wSum = kWeights[0];
        for (int i = 1; i <= 6; ++i) {
            float w = kWeights[i];
            vec2 delta = stepUv * float(i);
            acc += texture(uTexSrc, clamp(baseUv + delta, 0.0, 1.0)) * w;
            acc += texture(uTexSrc, clamp(baseUv - delta, 0.0, 1.0)) * w;
            wSum += 2.0 * w;
        }
        blurred = acc / wSum;
    }

    float darken = clamp(ubo.extraParams0.z, 0.0, 0.85);
    float keep = 1.0 - darken;
    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = vec4(clamp(blurred.rgb * keep, 0.0, 1.0) * op, clamp(blurred.a * op, 0.0, 1.0));
}
