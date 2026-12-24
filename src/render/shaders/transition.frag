#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Transition uniform mapping inside shared `LayerUniforms`:
// - colorParams:  x=mode(0..21), y=progress(0..1), z=softness, w=blurRadius
// - solidColor:   x=zoomFactor, y=hasOutgoing(0/1), z=hasIncoming(0/1), w=unused
// - opacityAndOrient: x=trackOpacity, z=flipSampleY(0/1)
// - extraParams0: rgb=tint, a=tint strength
// - extraParams1: x=direction angle in radians (0 = right, +pi/2 = down)
// Modes 22+ live in `transition_advanced.frag` to keep both programs small on integrated GPUs.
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

layout(binding = 1) uniform sampler2D uTexOut;
layout(binding = 2) uniform sampler2D uTexIn;

const float kPi = 3.14159265358979;

vec4 sampleOut(vec2 uv) {
    if (ubo.solidColor.y < 0.5) {
        return vec4(0.0);
    }
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return vec4(0.0);
    }
    return textureLod(uTexOut, uv, 0.0);
}

vec4 sampleIn(vec2 uv) {
    if (ubo.solidColor.z < 0.5) {
        return vec4(0.0);
    }
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        return vec4(0.0);
    }
    return textureLod(uTexIn, uv, 0.0);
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

// Modes 11+ work in oriented space: (0,0) = top-left, y down, on every backend.
vec4 fetchScene(bool isIncoming, vec2 p) {
    vec2 suv = clamp(p, 0.0, 1.0);
    if (ubo.opacityAndOrient.z > 0.5) {
        suv.y = 1.0 - suv.y;
    }
    return isIncoming ? sampleIn(suv) : sampleOut(suv);
}

// Mirrored repeat, so zoomed-out or rotated pictures never show an empty border.
vec4 fetchMirrored(bool isIncoming, vec2 p) {
    return fetchScene(isIncoming, vec2(1.0) - abs(mod(p, 2.0) - vec2(1.0)));
}

// Soft moving edge over a 0..1 coordinate: exactly 0 everywhere at u=0, exactly 1 at u=1.
float wipeMask(float coord, float softness, float u) {
    float halfF = max(0.001, softness * 0.5);
    float edge = mix(-halfF, 1.0 + halfF, u);
    return 1.0 - smoothstep(edge - halfF, edge + halfF, coord);
}

vec4 spinScene(bool isIncoming, vec2 q, float aspect, float angle, float spread, float scale) {
    vec4 acc = vec4(0.0);
    for (int i = 0; i < 7; ++i) {
        float a = angle + spread * (float(i) / 6.0 - 0.5);
        float c = cos(a);
        float s = sin(a);
        vec2 r = vec2(q.x * c + q.y * s, q.y * c - q.x * s) / scale;
        acc += fetchMirrored(isIncoming, vec2(r.x / aspect, r.y) + vec2(0.5));
    }
    return acc / 7.0;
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

    float aspect = max(ubo.canvasAndBase.x, 1.0) / max(ubo.canvasAndBase.y, 1.0);
    vec4 tint = clamp(ubo.extraParams0, 0.0, 1.0);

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
    } else if (mode == 10) {
        // 10: blur_dissolve
        float env = 4.0 * t * (1.0 - t);
        vec2 rad = vec2(max(0.002, blurRadius) * env);
        vec4 bA = sampleBlurred9Tap(false, uv, rad);
        vec4 bB = sampleBlurred9Tap(true, uv, rad);
        outPremul = mix(bA, bB, t);
    } else if (u <= 0.0) {
        outPremul = colA;
    } else if (u >= 1.0) {
        outPremul = colB;
    } else if (mode == 11) {
        // 11: zoom_out
        float scaleA = mix(1.0, 1.0 / zoomFactor, t);
        float scaleB = mix(zoomFactor, 1.0, t);
        vec2 d = vOrientedUV - vec2(0.5);
        outPremul = mix(fetchMirrored(false, vec2(0.5) + d / scaleA),
                        fetchMirrored(true, vec2(0.5) + d / scaleB), t);
    } else if (mode == 12 || mode == 13) {
        // 12: slide_up, 13: slide_down
        float dirY = (mode == 12) ? -1.0 : 1.0;
        float yA = vOrientedUV.y - dirY * t;
        bool inA = (yA >= 0.0) && (yA <= 1.0);
        outPremul = fetchScene(!inA, vec2(vOrientedUV.x, inA ? yA : yA + dirY));
    } else if (mode == 14 || mode == 15) {
        // 14: spin_cw, 15: spin_ccw (outgoing leaves over a half turn, incoming completes it)
        float dir = (mode == 14) ? 1.0 : -1.0;
        float env = 4.0 * t * (1.0 - t);
        vec2 q = (vOrientedUV - vec2(0.5)) * vec2(aspect, 1.0);
        float spread = blurRadius * 6.0 * env;
        float scale = mix(1.0, zoomFactor, env);
        float cross = smoothstep(0.35, 0.65, u);
        vec4 a = vec4(0.0);
        vec4 b = vec4(0.0);
        if (cross < 1.0) {
            a = spinScene(false, q, aspect, dir * kPi * t, spread, scale);
        }
        if (cross > 0.0) {
            b = spinScene(true, q, aspect, dir * kPi * (t - 1.0), spread, scale);
        }
        outPremul = mix(a, b, cross);
    } else if (mode >= 16 && mode <= 18) {
        // 16: iris_circle, 17: wipe_diamond, 18: wipe_diagonal (any angle)
        vec2 q = (vOrientedUV - vec2(0.5)) * vec2(aspect, 1.0);
        float coord = 0.0;
        if (mode == 16) {
            coord = length(q) / (0.5 * length(vec2(aspect, 1.0)));
        } else if (mode == 17) {
            coord = (abs(q.x) + abs(q.y)) / (0.5 * (aspect + 1.0));
        } else {
            vec2 d = vec2(cos(ubo.extraParams1.x), sin(ubo.extraParams1.x));
            coord = dot(vOrientedUV - vec2(0.5), d) / (abs(d.x) + abs(d.y)) + 0.5;
        }
        outPremul = mix(colA, colB, wipeMask(coord, softness, u));
    } else if (mode == 19) {
        // 19: camera_flash (exposure lift + bloom around a cut hidden under a soft white peak)
        float env = 4.0 * u * (1.0 - u);
        float flash = env * env;
        float cross = smoothstep(0.42, 0.58, u);
        vec2 rad = vec2(max(0.002, blurRadius) * flash);
        vec4 base = mix(colA, colB, cross);
        vec4 bloom = vec4(0.0);
        if (cross < 1.0) {
            bloom += sampleBlurred9Tap(false, uv, rad) * (1.0 - cross);
        }
        if (cross > 0.0) {
            bloom += sampleBlurred9Tap(true, uv, rad) * cross;
        }
        vec3 flashColor = mix(vec3(1.0), tint.rgb, tint.a);
        float dipAlpha = isCrossClip ? 1.0 : mix(colA.a, colB.a, t);
        vec4 lit = mix(base, bloom, 0.6 * flash);
        lit.rgb = min(lit.rgb * (1.0 + 2.5 * flash), vec3(lit.a));
        outPremul = mix(lit, vec4(flashColor * dipAlpha, dipAlpha), 0.95 * flash * flash);
    } else {
        // 20: split_horizontal (left/right doors), 21: split_vertical (top/bottom doors)
        bool horizontal = (mode == 20);
        float along = horizontal ? vOrientedUV.x : vOrientedUV.y;
        float halfF = max(0.001, softness * 0.5);
        float gap = mix(-halfF, 0.5 + halfF, t);
        float shift = clamp(gap, 0.0, 0.5);
        float doorPos = (along < 0.5) ? min(along + shift, 0.5) : max(along - shift, 0.5);
        vec4 door = fetchScene(false, horizontal ? vec2(doorPos, vOrientedUV.y)
                                                 : vec2(vOrientedUV.x, doorPos));
        float reveal = 1.0 - smoothstep(gap - halfF, gap + halfF, abs(along - 0.5));
        outPremul = mix(door, colB, reveal);
    }

    // The flash uses the tint as its light colour; everything else gets a tint that peaks mid-way
    if (mode != 19) {
        outPremul.rgb = mix(outPremul.rgb, tint.rgb * outPremul.a, tint.a * 4.0 * u * (1.0 - u));
    }

    float trackOp = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = clamp(outPremul * trackOp, 0.0, 1.0);
}
