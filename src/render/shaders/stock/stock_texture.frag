#version 440
#extension GL_GOOGLE_include_directive : enable
#include "stock_common.glsl"

// 0 paper, 1 wood, 2 marble, 3 concrete, 4 linen, 5 brushed metal, 6 terrazzo, 7 watercolor, 8 chalkboard

vec3 paper() {
    vec2 p = centered() * sceneScale();
    float grain = fbm(p * 210.0 + seed(), 3);
    float fibre = fbm(vec2(p.x * 40.0, p.y * 150.0) + seed(), 3) + fbm(vec2(p.x * 140.0, p.y * 35.0) - seed(), 3);
    float blotch = fbm(p * 3.0 + seed(), 4);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, 0.7 * blotch);
    c *= 0.93 + 0.13 * grain + 0.05 * (fibre - 1.0);
    float fleck = smoothstep(0.86, 0.90, valueNoise(p * vec2(90.0, 260.0) + 31.0));
    return mix(c, ubo.color[2].rgb, fleck * amount());
}

vec3 wood() {
    vec2 p = centered() * sceneScale();
    float planks = 5.0;
    float row = floor(p.y * planks + 40.0);
    float edge = abs(fract(p.y * planks) - 0.5);
    float shift = hash1(row + seed()) * 9.0;
    vec2 q = vec2(p.x * 1.3 + shift, p.y * planks * 1.7 + shift * 3.0);
    float knot = fbm(q * vec2(0.8, 1.4), 4);
    float rings = sin((q.y * 5.5 + knot * 9.0) * 2.4);
    float fine = fbm(vec2(p.x * 9.0 + shift, p.y * 330.0), 4);
    vec3 c = palette(clamp(0.35 + 0.16 * rings + 0.55 * (fine - 0.5) + 0.35 * (hash1(row * 3.1 + seed()) - 0.5), 0.0, 1.0));
    float pores = smoothstep(0.62, 0.78, fbm(vec2(p.x * 26.0 + shift, p.y * 620.0), 2));
    c *= 1.0 - 0.18 * pores;
    float joint = step(abs(fract(p.x * 0.75 + shift) - 0.5), 0.5 - 0.0016) ;
    c *= mix(0.45, 1.0, joint);
    return c * mix(0.40, 1.0, smoothstep(0.5, 0.488, edge));
}

vec3 marble() {
    vec2 p = rot(0.5) * centered() * 1.5 * sceneScale() + seed();
    vec2 w = vec2(fbm(p * 1.6, 6), fbm(p * 1.6 + 7.7, 6)) - 0.5;
    float cloud = fbm(p * 1.2 + 1.8 * w, 6);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, smoothstep(0.25, 0.8, cloud));
    float vein = 0.0;
    for (int i = 0; i < 3; ++i) {
        float f = float(i);
        float line = abs(fbm(p * (1.1 + 1.1 * f) + (1.9 - 0.3 * f) * w + f * 11.0, 5) - 0.5);
        float thick = 0.004 + 0.030 * pow(fbm(p * 2.2 + f * 5.0, 3), 3.0);
        vein += (1.0 - 0.28 * f) * smoothstep(thick * 3.6, 0.0, line);
    }
    c = mix(c, ubo.color[2].rgb, clamp(vein, 0.0, 1.0) * 0.72);
    float shimmer = smoothstep(0.012, 0.0, abs(fbm(p * 0.9 + 2.2 * w + 23.0, 5) - 0.52));
    return mix(c, ubo.color[3].rgb, shimmer * amount());
}

vec3 concrete() {
    vec2 p = centered() * sceneScale();
    float big = fbm(p * 2.4 + seed(), 6);
    float mid = fbm(p * 11.0 - seed(), 5);
    float fine = hash21(floor((p + 9.0) * 700.0));
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, 0.65 * big + 0.35 * mid);
    c *= 0.94 + 0.09 * fine;
    vec2 q = p * 34.0 + seed();
    vec2 rnd = hash22(floor(q));
    float d = length(fract(q) - 0.25 - 0.5 * rnd);
    float hole = step(0.90, hash21(floor(q) + 2.0)) * smoothstep(0.17, 0.09, d / (0.4 + rnd.x));
    c *= 1.0 - 0.45 * hole;
    float crack = smoothstep(0.0055, 0.0, abs(fbm(p * 1.7 + 0.6 * fbm(p * 7.0, 4) + seed() * 2.0, 5) - 0.47));
    return c * (1.0 - 0.32 * crack * amount());
}

vec3 linen() {
    vec2 p = centered() * 92.0 * sceneScale();
    p += 0.35 * vec2(fbm(p * 0.07 + seed(), 3), fbm(p * 0.07 - seed(), 3));
    vec2 id = floor(p);
    vec2 f = fract(p) - 0.5;
    float over = mod(id.x + id.y, 2.0);
    float along = over > 0.5 ? f.x : f.y;
    float across = over > 0.5 ? f.y : f.x;
    float tone = over > 0.5 ? hash1(id.y * 1.7 + seed()) : hash1(id.x * 2.3 - seed());
    float slub = over > 0.5 ? valueNoise(vec2(p.x * 0.15, id.y)) : valueNoise(vec2(id.x, p.y * 0.15));
    float round_ = sqrt(max(0.0, 1.0 - across * across * 3.4)) * (1.0 - 0.6 * along * along);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, 0.5 * tone + 0.5 * slub);
    c *= 0.52 + 0.52 * round_;
    return c * (0.97 + 0.06 * valueNoise(p * vec2(6.0, 6.0)));
}

vec3 metal() {
    vec2 p = centered() * sceneScale();
    float line = 0.55 * valueNoise(vec2(p.x * 2.5, p.y * 700.0) + seed()) + 0.45 * valueNoise(vec2(p.x * 7.0, p.y * 1500.0));
    float sheen = 0.5 + 0.5 * sin((vUv.x * 1.3 + vUv.y * 0.55 + seed()) * TAU * 1.1);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, sheen);
    c = mix(c, ubo.color[2].rgb, pow(sheen, 5.0) * 0.75);
    return c * (0.84 + 0.30 * line);
}

vec3 terrazzo() {
    vec2 p = centered() * sceneScale();
    vec3 c = ubo.color[0].rgb * (0.97 + 0.05 * fbm(p * 60.0, 3));
    for (int layer = 0; layer < 3; ++layer) {
        float f = float(layer);
        float cells = 7.0 + 8.0 * f;
        vec2 q = p * cells + f * 19.0 + seed();
        for (int k = 0; k < 9; ++k) {
            vec2 id = floor(q) + vec2(float(k % 3) - 1.0, float(k / 3) - 1.0);
            vec2 rnd = hash22(id);
            if (hash21(id + 4.0) < 0.42) continue;
            vec2 d = q - id - 0.2 - 0.6 * rnd;
            float a = atan(d.y, d.x);
            float edge = 0.0;                      // Straight sides like broken stone
            for (int s = 0; s < 5; ++s) {
                float dir = TAU * (float(s) + 0.55 * hash1(rnd.x * 90.0 + float(s))) / 5.0;
                edge = max(edge, dot(d, vec2(cos(dir), sin(dir))) / (0.62 + 0.38 * hash1(rnd.y * 70.0 + float(s))));
            }
            float size = 0.22 + 0.22 * rnd.x + 0.0 * a;
            vec3 stone = ubo.color[1 + int(floor(hash21(id + 9.0) * 2.999))].rgb;
            stone *= 0.92 + 0.16 * fbm(q * 5.0 + rnd * 9.0, 3);
            float w = cells * pixel();
            c = mix(c, stone, smoothstep(size + w, size - w, edge));
        }
    }
    return c;
}

vec3 watercolor() {
    vec2 p = centered() * sceneScale();
    float grain = fbm(p * 170.0, 3);
    vec3 c = vec3(0.985, 0.98, 0.965) * (0.96 + 0.06 * grain);
    vec2 w = vec2(fbm(p * 3.2 + seed(), 5), fbm(p * 3.2 + seed() + 6.0, 5)) - 0.5;
    for (int i = 0; i < 6; ++i) {
        float f = float(i);
        vec2 at = (hash22(vec2(f, seed() + 1.0)) - 0.5) * 1.9 * halfSize();
        float edge = length((p - at) * vec2(0.9, 1.15) + 0.62 * w) + 0.05 * fbm(p * 22.0 + f, 3);
        float r = 0.26 + 0.16 * hash1(f + seed());
        float wash = smoothstep(r, r - 0.045, edge);
        float rim = wash * smoothstep(r - 0.075, r - 0.012, edge);      // Pigment settles at the edge
        float flow = 0.38 + 0.55 * fbm(p * 5.0 + f * 4.0 + w, 5);
        vec3 tint = ubo.color[i % 4].rgb;
        c *= mix(vec3(1.0), tint, wash * flow * 0.72 + rim * 0.30);
    }
    return c * (0.98 + 0.05 * grain);
}

vec3 chalkboard() {
    vec2 p = centered() * sceneScale();
    float smear = fbm(rot(0.5) * p * vec2(2.4, 9.0) + seed(), 6);
    float cloud = fbm(p * 1.9 - seed(), 5);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, 0.5 * cloud);
    float dust = smoothstep(0.40, 0.85, smear) * (0.55 + 0.45 * cloud);
    c = mix(c, vec3(0.86, 0.88, 0.86), 0.24 * dust);
    c += 0.035 * (hash21(floor((p + 7.0) * 900.0)) - 0.5);
    float streak = smoothstep(0.74, 0.92, valueNoise(rot(0.52) * p * vec2(5.0, 210.0)));
    return c + 0.045 * streak * dust;
}

void main() {
    int scene = int(ubo.params.x + 0.5);
    vec3 c;
    if (scene == 0) c = paper();
    else if (scene == 1) c = wood();
    else if (scene == 2) c = marble();
    else if (scene == 3) c = concrete();
    else if (scene == 4) c = linen();
    else if (scene == 5) c = metal();
    else if (scene == 6) c = terrazzo();
    else if (scene == 7) c = watercolor();
    else c = chalkboard();
    vec2 e = centered();
    emit(c * (1.03 - 0.16 * dot(e, e)));
}
