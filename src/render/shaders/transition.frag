#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Transition uniform mapping inside shared `LayerUniforms`:
// - colorParams:  x=mode(0..10), y=progress(0..1), z=softness, w=blurRadius
// - solidColor:   x=zoomFactor, y=hasOutgoing(0/1), z=hasIncoming(0/1), w=unused
// - opacityAndOrient.x = trackOpacity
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

layout(binding = 1) uniform sampler2D uTexOut;
layout(binding = 2) uniform sampler2D uTexIn;

vec4 sampleOut(vec2 uv) {
    if (ubo.solidColor.y < 0.5) {
        return vec4(0.0);
    }
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return vec4(0.0);
    }
    return texture(uTexOut, uv);
}

vec4 sampleIn(vec2 uv) {
    if (ubo.solidColor.z < 0.5) {
        return vec4(0.0);
    }
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return vec4(0.0);
    }
    return texture(uTexIn, uv);
}

vec4 sampleBlurred9Tap(bool isIncoming, vec2 uv, vec2 radius) {
    const float w[9] = float[9](
        1.0 / 16.0, 2.0 / 16.0, 1.0 / 16.0,
        2.0 / 16.0, 4.0 / 16.0, 2.0 / 16.0,
        1.0 / 16.0, 2.0 / 16.0, 1.0 / 16.0
    );
    vec2 offsets[9] = vec2[9](
        vec2(-radius.x, -radius.y), vec2(0.0, -radius.y), vec2(radius.x, -radius.y),
        vec2(-radius.x,  0.0),      vec2(0.0,  0.0),      vec2(radius.x,  0.0),
        vec2(-radius.x,  radius.y), vec2(0.0,  radius.y), vec2(radius.x,  radius.y)
    );
    vec4 acc = vec4(0.0);
    for (int i = 0; i < 9; ++i) {
        vec2 suv = clamp(uv + offsets[i], 0.0, 1.0);
        acc += (isIncoming ? sampleIn(suv) : sampleOut(suv)) * w[i];
    }
    return acc;
}

void main() {
    int mode = int(ubo.colorParams.x + 0.5);
    float u = clamp(ubo.colorParams.y, 0.0, 1.0);
    // Symmetric cubic smoothstep: exact 0 at u=0, exact 0.5 at u=0.5, exact 1 at u=1
    float t = u * u * (3.0 - 2.0 * u);

    float softness = clamp(ubo.colorParams.z, 0.0, 0.5);
    float blurRadius = clamp(ubo.colorParams.w, 0.0, 0.25);
    float zoomFactor = max(1.1, ubo.solidColor.x);
    bool isCrossClip = (ubo.solidColor.y > 0.5) && (ubo.solidColor.z > 0.5);

    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 colA = sampleOut(uv);
    vec4 colB = sampleIn(uv);
    vec4 outPremul = vec4(0.0);

    if (mode == 0) {
        // 0: cross_dissolve
        outPremul = mix(colA, colB, t);
    } else if (mode == 1) {
        // 1: dip_to_black
        float dipAlpha = isCrossClip ? 1.0 : mix(colA.a, colB.a, t);
        vec4 blackPremul = vec4(0.0, 0.0, 0.0, dipAlpha);
        if (u <= 0.5) {
            outPremul = mix(colA, blackPremul, smoothstep(0.0, 0.5, u));
        } else {
            outPremul = mix(blackPremul, colB, smoothstep(0.5, 1.0, u));
        }
    } else if (mode == 2) {
        // 2: dip_to_white
        float dipAlpha = isCrossClip ? 1.0 : mix(colA.a, colB.a, t);
        vec4 whitePremul = vec4(dipAlpha, dipAlpha, dipAlpha, dipAlpha);
        if (u <= 0.5) {
            outPremul = mix(colA, whitePremul, smoothstep(0.0, 0.5, u));
        } else {
            outPremul = mix(whitePremul, colB, smoothstep(0.5, 1.0, u));
        }
    } else if (mode >= 3 && mode <= 6) {
        // 3: wipe_left (right->left), 4: wipe_right (left->right),
        // 5: wipe_up (bottom->top),   6: wipe_down (top->bottom)
        float coord = vOrientedUV.x;
        if (mode == 3) {
            coord = 1.0 - vOrientedUV.x;
        } else if (mode == 4) {
            coord = vOrientedUV.x;
        } else if (mode == 5) {
            coord = 1.0 - vOrientedUV.y;
        } else {
            coord = vOrientedUV.y;
        }
        float halfF = max(0.001, softness * 0.5);
        float edge = mix(-halfF, 1.0 + halfF, u);
        float maskB = 1.0 - smoothstep(edge - halfF, edge + halfF, coord);
        outPremul = mix(colA, colB, maskB);
    } else if (mode == 7) {
        // 7: slide_left (outgoing shifts left, incoming enters from right)
        float splitX = 1.0 - t;
        if (vOrientedUV.x < splitX) {
            vec2 sUv = vec2(vOrientedUV.x + t, vSampleUV.y);
            outPremul = sampleOut(sUv);
        } else {
            vec2 sUv = vec2(vOrientedUV.x - splitX, vSampleUV.y);
            outPremul = sampleIn(sUv);
        }
    } else if (mode == 8) {
        // 8: slide_right (outgoing shifts right, incoming enters from left)
        if (vOrientedUV.x < t) {
            vec2 sUv = vec2(vOrientedUV.x + (1.0 - t), vSampleUV.y);
            outPremul = sampleIn(sUv);
        } else {
            vec2 sUv = vec2(vOrientedUV.x - t, vSampleUV.y);
            outPremul = sampleOut(sUv);
        }
    } else if (mode == 9) {
        // 9: zoom_in
        float scaleA = mix(1.0, zoomFactor, t);
        float scaleB = mix(1.0 / zoomFactor, 1.0, t);
        vec2 uvA = clamp(vec2(0.5) + (uv - vec2(0.5)) / scaleA, 0.0, 1.0);
        vec2 uvB = clamp(vec2(0.5) + (uv - vec2(0.5)) / scaleB, 0.0, 1.0);
        outPremul = mix(sampleOut(uvA), sampleIn(uvB), t);
    } else {
        // 10: blur_dissolve
        float env = 4.0 * t * (1.0 - t);
        vec2 rad = vec2(max(0.002, blurRadius) * env);
        vec4 bA = sampleBlurred9Tap(false, uv, rad);
        vec4 bB = sampleBlurred9Tap(true, uv, rad);
        outPremul = mix(bA, bB, t);
    }

    float trackOp = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = clamp(outPremul * trackOp, 0.0, 1.0);
}
