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
    vec4 colorParams;      // xy=transVelUv, zw=pivotUv
    vec4 opacityAndOrient; // x=opacity, y=unused, z=flipSampleY, w=hasEffectMask(0/1)
    vec4 solidColor;       // x=radialZoomDelta, y=rotationDeltaRad, z=sampleCount, w=aspectWOverH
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
layout(binding = 2) uniform sampler2D uTexUnusedUV;
layout(binding = 3) uniform sampler2D uTexEffectMask;

void main() {
    vec2 baseSampleUv = clamp(vSampleUV, 0.0, 1.0);
    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);

    vec2 transVel = ubo.colorParams.xy;
    vec2 pivotUv = ubo.colorParams.zw;
    float dZoom = ubo.solidColor.x;
    float dTheta = ubo.solidColor.y;
    int numSamples = clamp(int(ubo.solidColor.z + 0.5), 2, 16);
    float aspect = max(0.1, ubo.solidColor.w);

    vec2 rel = vOrientedUV - pivotUv;
    vec2 relAspect = vec2(rel.x * aspect, rel.y);
    vec2 rotVel = vec2(-relAspect.y * dTheta / aspect, relAspect.x * dTheta);
    vec2 zoomVel = rel * dZoom;
    vec2 totalVelOriented = clamp(transVel + rotVel + zoomVel, vec2(-0.30), vec2(0.30));

    if (dot(totalVelOriented, totalVelOriented) <= 1e-8) {
        fragColor = clamp(texture(uTexSrc, baseSampleUv) * op, 0.0, 1.0);
        return;
    }

    vec2 velSample = totalVelOriented;
    if (ubo.opacityAndOrient.z > 0.5) {
        velSample.y = -velSample.y;
    }

    vec4 acc = vec4(0.0);
    float wSum = 0.0;
    float denom = float(max(1, numSamples - 1));
    for (int i = 0; i < 16; ++i) {
        if (i >= numSamples) {
            break;
        }
        float u = (float(i) / denom) - 0.5; // [-0.5 .. +0.5]
        float w = 1.0 - 0.30 * abs(u * 2.0);
        vec2 sampleUv = clamp(baseSampleUv + velSample * u, 0.0, 1.0);
        acc += texture(uTexSrc, sampleUv) * w;
        wSum += w;
    }

    vec4 blurred = acc / max(wSum, 1e-5);
    if (ubo.opacityAndOrient.w > 0.5) {
        float fxMask = clamp(texture(uTexEffectMask, clamp(vOrientedUV, 0.0, 1.0)).r, 0.0, 1.0);
        vec4 unblurred = texture(uTexSrc, baseSampleUv);
        blurred = mix(unblurred, blurred, fxMask);
    }

    fragColor = clamp(blurred * op, 0.0, 1.0);
}
