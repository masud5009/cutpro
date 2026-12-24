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
    vec4 colorParams;      // x=alpha01, y=mode(0=FrameBlend,1=OpticalFlow), z=invTexW, w=invTexH
    vec4 opacityAndOrient; // x=opacity, y=unused, z=flipSampleY, w=unused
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

layout(binding = 1) uniform sampler2D uTexFrameA;
layout(binding = 2) uniform sampler2D uTexFrameB;
layout(binding = 3) uniform sampler2D uTexUnusedMatte;

float lumaA(vec2 uv) {
    vec4 c = texture(uTexFrameA, clamp(uv, 0.0, 1.0));
    return dot(c.rgb, vec3(0.299, 0.587, 0.114));
}

float lumaB(vec2 uv) {
    vec4 c = texture(uTexFrameB, clamp(uv, 0.0, 1.0));
    return dot(c.rgb, vec3(0.299, 0.587, 0.114));
}

float bidirectionalPatchCost(vec2 centerUv, vec2 flowUv, float alpha, vec2 patchStep, vec2 texel) {
    vec2 pA = centerUv - alpha * flowUv;
    vec2 pB = centerUv + (1.0 - alpha) * flowUv;

    float sad = abs(lumaA(pA) - lumaB(pB)) * 1.5;
    sad += abs(lumaA(pA + vec2(patchStep.x, 0.0)) - lumaB(pB + vec2(patchStep.x, 0.0)));
    sad += abs(lumaA(pA - vec2(patchStep.x, 0.0)) - lumaB(pB - vec2(patchStep.x, 0.0)));
    sad += abs(lumaA(pA + vec2(0.0, patchStep.y)) - lumaB(pB + vec2(0.0, patchStep.y)));
    sad += abs(lumaA(pA - vec2(0.0, patchStep.y)) - lumaB(pB - vec2(0.0, patchStep.y)));

    // Gentle smoothness / zero-motion tie-breaker on flat untextured areas
    vec2 pxFlow = flowUv / texel;
    return sad + 0.0025 * length(pxFlow);
}

void main() {
    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    float alpha = clamp(ubo.colorParams.x, 0.0, 1.0);
    int mode = int(ubo.colorParams.y + 0.5);
    float op = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);

    vec4 rawA = texture(uTexFrameA, uv);
    vec4 rawB = texture(uTexFrameB, uv);
    vec4 linearMix = mix(rawA, rawB, alpha);

    if (mode == 0 || alpha <= 0.005 || alpha >= 0.995) {
        fragColor = clamp(linearMix * op, 0.0, 1.0);
        return;
    }

    vec2 texel = max(ubo.colorParams.zw, vec2(1.0 / 4096.0));
    vec2 bestFlow = vec2(0.0);
    float bestCost = bidirectionalPatchCost(uv, bestFlow, alpha, texel * 4.0, texel);

    // 4-stage hierarchical logarithmic search (8px -> 4px -> 2px -> 1px, +/-15px range)
    const float kRadii[4] = float[4](8.0, 4.0, 2.0, 1.0);
    for (int stage = 0; stage < 4; ++stage) {
        float rPx = kRadii[stage];
        vec2 stepVec = texel * rPx;
        vec2 patchSpan = texel * max(2.0, rPx);
        vec2 centerFlow = bestFlow;

        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (stage > 0 && dx == 0 && dy == 0) {
                    continue;
                }
                vec2 candFlow = centerFlow + vec2(float(dx), float(dy)) * stepVec;
                float c = bidirectionalPatchCost(uv, candFlow, alpha, patchSpan, texel);
                if (c < bestCost) {
                    bestCost = c;
                    bestFlow = candFlow;
                }
            }
        }
    }

    // Continuous Lucas-Kanade sub-pixel gradient refinement around best integer flow
    vec2 pA = uv - alpha * bestFlow;
    vec2 pB = uv + (1.0 - alpha) * bestFlow;
    float gxA = 0.5 * (lumaA(pA + vec2(texel.x, 0.0)) - lumaA(pA - vec2(texel.x, 0.0)));
    float gyA = 0.5 * (lumaA(pA + vec2(0.0, texel.y)) - lumaA(pA - vec2(0.0, texel.y)));
    float gxB = 0.5 * (lumaB(pB + vec2(texel.x, 0.0)) - lumaB(pB - vec2(texel.x, 0.0)));
    float gyB = 0.5 * (lumaB(pB + vec2(0.0, texel.y)) - lumaB(pB - vec2(0.0, texel.y)));
    vec2 grad = 0.5 * vec2(gxA + gxB, gyA + gyB);
    float it = lumaB(pB) - lumaA(pA);
    // d/df [lumaB(uv + (1-a)f) - lumaA(uv - a*f)] = grad ! So Newton step df = -it * grad / (|grad|^2 + reg)
    vec2 subPxStep = clamp((-it * grad) / (dot(grad, grad) + 0.012), vec2(-0.9), vec2(0.9));
    bestFlow += subPxStep * texel;

    vec4 warpA = texture(uTexFrameA, clamp(uv - alpha * bestFlow, 0.0, 1.0));
    vec4 warpB = texture(uTexFrameB, clamp(uv + (1.0 - alpha) * bestFlow, 0.0, 1.0));
    vec4 warpedMix = mix(warpA, warpB, alpha);

    // Photometric disocclusion confidence: blend smoothly to linearMix only on severe occlusion mismatch
    float residual = length(warpA.rgb - warpB.rgb);
    float flowConfidence = 1.0 - smoothstep(0.22, 0.62, residual);
    fragColor = clamp(mix(linearMix, warpedMix, flowConfidence) * op, 0.0, 1.0);
}
