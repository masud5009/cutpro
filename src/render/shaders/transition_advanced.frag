#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

// Heavier transitions split out of `transition.frag` (modes 22..32). Uniform mapping is identical:
// - colorParams:  x=mode, y=progress(0..1), z=softness, w=blurRadius / intensity
// - solidColor:   x=zoomFactor / perspective, y=hasOutgoing(0/1), z=hasIncoming(0/1)
// - opacityAndOrient: x=trackOpacity, z=flipSampleY(0/1)
// - extraParams0: rgb=tint, a=tint strength
// - extraParams1: x=direction angle in radians, y=invert matte(0/1), z=has matte(0/1)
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
layout(binding = 3) uniform sampler2D uTexMatte;

const float kPi = 3.14159265358979;

// `p` is oriented space: (0,0) = top-left, y down, on every backend.
vec4 fetchScene(bool isIncoming, vec2 p) {
    vec2 suv = clamp(p, 0.0, 1.0);
    if (ubo.opacityAndOrient.z > 0.5) {
        suv.y = 1.0 - suv.y;
    }
    if (isIncoming) {
        return (ubo.solidColor.z > 0.5) ? textureLod(uTexIn, suv, 0.0) : vec4(0.0);
    }
    return (ubo.solidColor.y > 0.5) ? textureLod(uTexOut, suv, 0.0) : vec4(0.0);
}

vec4 fetchMirrored(bool isIncoming, vec2 p) {
    return fetchScene(isIncoming, vec2(1.0) - abs(mod(p, 2.0) - vec2(1.0)));
}

bool insideUnit(vec2 p) {
    return p.x >= 0.0 && p.x <= 1.0 && p.y >= 0.0 && p.y <= 1.0;
}

// Integer hash: the same bits on every GPU, so preview and export always match.
float hash21(uint a, uint b) {
    uint x = a * 0x9E3779B9u + b * 0x85EBCA6Bu + 0x3C6EF372u;
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return float(x & 0xFFFFFFu) / 16777216.0;
}

vec4 radialBlur(bool isIncoming, vec2 d, float scale, float strength) {
    vec4 acc = vec4(0.0);
    for (int i = 0; i < 12; ++i) {
        float k = 1.0 + strength * (float(i) / 11.0 - 0.5);
        acc += fetchMirrored(isIncoming, vec2(0.5) + d * k / scale);
    }
    return acc / 12.0;
}

// Outgoing and incoming laid edge to edge along `d` and moved by `t` picture lengths, with a box
// blur of `len` along the travel. Oblique angles fill the leftover corners with mirrored outgoing.
vec4 pushBlur(vec2 p, vec2 d, float t, float len) {
    vec4 acc = vec4(0.0);
    for (int i = 0; i < 9; ++i) {
        vec2 a = p + d * (len * (float(i) / 8.0 - 0.5) - t);
        vec2 b = a + d;
        bool inB = insideUnit(b);
        acc += fetchMirrored(inB, inB ? b : a);
    }
    return acc / 9.0;
}

// Ray/plane hit for a picture turned by `phi` around the vertical axis, `h` in front of the pivot.
// Viewer distance is `camD`; the pivot sits `pivotZ` behind the viewer. Premultiplied result with
// anti-aliased edges, transparent outside the face.
vec4 face3D(bool isIncoming, vec2 q, float aspect, float phi, float h, float camD, float pivotZ) {
    float c = cos(phi);
    float s = sin(phi);
    float num = c * pivotZ - h;
    float den = camD * c + q.x * s;
    if (c <= 1e-3 || num <= 1e-3 || den <= 1e-3) {
        return vec4(0.0); // Facing away, edge-on or behind the viewer
    }
    float k = num / den;
    vec2 local = vec2(q.x * k * c - (camD * k - pivotZ) * s, q.y * k);
    vec2 fuv = vec2(local.x / aspect, local.y) + vec2(0.5);
    vec2 d = min(fuv, vec2(1.0) - fuv);
    float pixel = k / max(ubo.canvasAndBase.y, 1.0);
    float cover = clamp(min(d.x * aspect * c, d.y) / pixel + 0.5, 0.0, 1.0);
    if (cover <= 0.0) {
        return vec4(0.0);
    }
    vec4 col = fetchScene(isIncoming, fuv);
    col.rgb *= 0.4 + 0.6 * c;
    return col * cover;
}

void main() {
    int mode = int(ubo.colorParams.x + 0.5);
    float u = clamp(ubo.colorParams.y, 0.0, 1.0);
    float t = u * u * (3.0 - 2.0 * u);
    float env = 4.0 * u * (1.0 - u); // 0 at both ends, 1 in the middle

    float softness = clamp(ubo.colorParams.z, 0.0, 0.5);
    float amount = clamp(ubo.colorParams.w, 0.0, 0.25);
    float zoomFactor = max(1.01, ubo.solidColor.x);
    float aspect = max(ubo.canvasAndBase.x, 1.0) / max(ubo.canvasAndBase.y, 1.0);
    vec4 tint = clamp(ubo.extraParams0, 0.0, 1.0);

    vec2 p = vOrientedUV;
    vec2 travel = vec2(cos(ubo.extraParams1.x), sin(ubo.extraParams1.x));
    travel /= max(abs(travel.x), abs(travel.y)); // One full picture along the longer axis

    vec4 outPremul = vec4(0.0);

    if (u <= 0.0) {
        outPremul = fetchScene(false, p);
    } else if (u >= 1.0) {
        outPremul = fetchScene(true, p);
    } else if (mode == 22) {
        // 22: zoom_blur_through (one continuous zoom that passes from outgoing into incoming)
        vec2 d = p - vec2(0.5);
        float strength = 3.0 * amount * env;
        float cross = smoothstep(0.35, 0.65, u);
        if (cross < 1.0) {
            outPremul += radialBlur(false, d, pow(zoomFactor, t), strength) * (1.0 - cross);
        }
        if (cross > 0.0) {
            outPremul += radialBlur(true, d, pow(zoomFactor, t - 1.0), strength) * cross;
        }
    } else if (mode == 23) {
        // 23: glitch_rgb (band tears, channel split, band-by-band switch)
        uint frame = uint(floor(u * 14.0));
        uint band = uint(floor(clamp(p.y, 0.0, 0.9999) * 22.0));
        bool useB = hash21(band, 7u) < smoothstep(0.3, 0.7, u);
        float tear = (hash21(band, frame + 31u) > 0.55)
                         ? (hash21(band, frame + 97u) - 0.5) * 2.5 * amount * env
                         : 0.0;
        vec2 base = p + travel * tear;
        vec2 split = travel * amount * env;
        vec4 r = fetchMirrored(useB, base + split);
        vec4 g = fetchMirrored(useB, base);
        vec4 b = fetchMirrored(useB, base - split);
        outPremul = vec4(r.r, g.g, b.b, max(r.a, max(g.a, b.a)));
    } else if (mode == 24) {
        // 24: glitch_scanline (CRT lines, line jitter, a rolling tear, per-line switch)
        uint frame = uint(floor(u * 16.0));
        uint row = uint(floor(clamp(p.y, 0.0, 0.9999) * 120.0));
        bool useB = hash21(row, 11u) < smoothstep(0.25, 0.75, u);
        float jitter = (hash21(row, frame + 53u) - 0.5) * amount * env;
        float roll = fract(p.y + u * 1.5);
        float tear = smoothstep(0.82, 0.90, roll) * (1.0 - smoothstep(0.90, 0.98, roll));
        float shift = jitter + tear * 1.5 * amount * env;
        outPremul = fetchMirrored(useB, vec2(p.x + shift, p.y));
        float dark = ((row & 1u) == 1u) ? 0.35 : 0.0;
        float noise = (hash21(row, frame + 211u) - 0.5) * 0.3;
        outPremul.rgb = clamp(outPremul.rgb * (1.0 - (dark + noise) * env), vec3(0.0),
                              vec3(outPremul.a));
    } else if (mode == 25 || mode == 26) {
        // 25: whip_pan_left, 26: whip_pan_right (steep ease, blur follows the speed)
        float w = (u < 0.5) ? u : 1.0 - u;
        float eased = 8.0 * w * w * w * w;
        float speed = 8.0 * w * w * w;
        vec2 dir = vec2((mode == 25) ? -1.0 : 1.0, 0.0);
        outPremul = pushBlur(p, dir, (u < 0.5) ? eased : 1.0 - eased, 2.0 * amount * speed);
    } else if (mode == 27) {
        // 27: camera_shake_cut (hard cut hidden in a decaying jolt)
        vec2 offs = vec2(sin(u * 37.0 + 1.1), sin(u * 53.0 + 0.7)) * amount * env; // Peaks at the cut
        float ang = 0.8 * amount * env * sin(u * 41.0 + 0.7);
        float c = cos(ang);
        float s = sin(ang);
        vec2 q = (p - vec2(0.5)) * vec2(aspect, 1.0) / (1.0 + 2.0 * amount * env);
        vec2 r = vec2(q.x * c + q.y * s, q.y * c - q.x * s);
        vec2 center = vec2(r.x / aspect, r.y) + vec2(0.5) + offs;
        for (int i = 0; i < 5; ++i) {
            outPremul += fetchMirrored(u >= 0.5, center + offs * 0.35 * (float(i) / 4.0 - 0.5));
        }
        outPremul /= 5.0;
    } else if (mode == 28 || mode == 29) {
        // 28: flip_3d_y (two-sided card), 29: cube_rotate_3d (two neighbouring cube faces)
        bool cube = (mode == 29);
        vec2 q = (p - vec2(0.5)) * vec2(aspect, 1.0);
        float h = cube ? 0.5 * aspect : 0.0;
        float camD = max(1.1, 3.2 / zoomFactor);
        float pivotZ = camD + h + env * (cube ? 0.45 * aspect : 0.25);
        float turn = (cube ? 0.5 : 1.0) * kPi;
        vec4 a = face3D(false, q, aspect, turn * t, h, camD, pivotZ);
        vec4 b = face3D(true, q, aspect, turn * (t - 1.0), h, camD, pivotZ);
        outPremul = min(a + b, vec4(1.0)); // The two faces never overlap on screen
    } else if (mode == 30) {
        // 30: motion_pull_in (incoming is pulled over a dimming, slowly zooming outgoing)
        vec2 d = (p - vec2(0.5)) / mix(1.0, zoomFactor, t);
        vec4 back = fetchScene(false, vec2(0.5) + d);
        back.rgb *= 1.0 - 0.4 * t;
        vec4 acc = vec4(0.0);
        float cover = 0.0;
        for (int i = 0; i < 9; ++i) {
            vec2 b = p + travel * (2.0 * amount * env * (float(i) / 8.0 - 0.5) + 1.0 - t);
            if (insideUnit(b)) {
                acc += fetchScene(true, b);
                cover += 1.0;
            }
        }
        outPremul = acc / 9.0 + back * (1.0 - cover / 9.0);
    } else if (mode == 31) {
        // 31: motion_push_blur
        outPremul = pushBlur(p, travel, t, 2.0 * amount * env);
    } else {
        // 32: custom_luma_wipe (dark matte areas switch first; left-to-right ramp without a matte)
        float luma = (ubo.extraParams1.z > 0.5) ? textureLod(uTexMatte, p, 0.0).r : p.x;
        if (ubo.extraParams1.y > 0.5) {
            luma = 1.0 - luma;
        }
        float halfF = max(0.004, softness * 0.5);
        float edge = mix(-halfF, 1.0 + halfF, u);
        float reveal = 1.0 - smoothstep(edge - halfF, edge + halfF, luma);
        outPremul = mix(fetchScene(false, p), fetchScene(true, p), reveal);
    }

    outPremul.rgb = mix(outPremul.rgb, tint.rgb * outPremul.a, tint.a * env);

    float trackOp = clamp(ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = clamp(outPremul * trackOp, 0.0, 1.0);
}
