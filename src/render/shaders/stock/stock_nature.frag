#version 440
#extension GL_GOOGLE_include_directive : enable
#include "stock_common.glsl"

// 0 clouds, 1 stars, 2 aurora, 3 ocean, 4 mountains, 5 snowfall, 6 under water

vec3 starField(vec2 p, float density) {
    vec3 sum = vec3(0.0);
    for (int layer = 0; layer < 3; ++layer) {
        float cells = 14.0 + 16.0 * float(layer);
        vec2 q = p * cells + seed() * 7.0 + float(layer) * 31.7;
        vec2 id = floor(q);
        vec2 rnd = hash22(id);
        float keep = step(1.0 - density, hash21(id + 5.5));
        vec2 d = fract(q) - 0.2 - 0.6 * rnd;
        float size = mix(0.03, 0.11, pow(rnd.x, 6.0));
        float beat = floor(1.0 + 3.0 * rnd.y);
        float twinkle = 0.65 + 0.35 * sin(TAU * (beat * phase() + rnd.x));
        float core = smoothstep(size, 0.0, length(d));
        vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.88, 0.74), rnd.y);
        sum += keep * core * twinkle * tint * mix(1.0, 0.45, float(layer) / 2.0);
    }
    return sum;
}

vec3 clouds() {
    vec2 p = centered();
    float down = vUv.y;
    vec3 sky = palette(down * 0.95);
    vec2 sunAt = vec2(halfSize().x * 0.35, halfSize().y * 0.25);
    float sun = length(p - sunAt);
    float glow = amount();
    sky += glow * (ubo.color[3].rgb * 0.55 * exp(-sun * 5.0) + vec3(1.0, 0.95, 0.85) * smoothstep(0.075, 0.065, sun));
    // Two cloud layers on slow circles
    vec2 q = p * vec2(1.6, 3.4) * sceneScale() + seed();
    vec2 drift = turn();
    float warp = fbm(q * 1.4 + 0.35 * drift.yx, 4);
    float high = fbm(q + vec2(1.1, 0.25) * drift + warp * 0.9, 6);
    float light = fbm(q + vec2(1.1, 0.25) * drift + warp * 0.9 + vec2(0.10, 0.16), 5);
    float cover = smoothstep(0.42, 0.74, high);
    float lit = clamp(0.6 + (high - light) * 4.0, 0.0, 1.0);
    vec3 shade = mix(ubo.color[1].rgb * 0.75, vec3(1.0), 0.12 + 0.12 * (1.0 - glow));
    vec3 bright = mix(vec3(1.0), ubo.color[3].rgb, 0.65 * glow);
    return mix(sky, mix(shade, bright, lit), cover * 0.86);
}

vec3 stars() {
    vec2 p = centered();
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y);
    // Band of dust across the sky
    vec2 q = rot(0.62) * p;
    float band = exp(-pow(q.y * 3.1, 2.0));
    float dust = fbm(q * vec2(2.2, 4.5) + seed(), 6);
    float dark = fbm(q * vec2(3.0, 7.0) - seed(), 5);
    c += band * dust * mix(ubo.color[2].rgb, ubo.color[3].rgb, dust) * 0.95 * amount();
    c *= 1.0 - 0.6 * band * smoothstep(0.46, 0.68, dark) * amount();
    c += starField(p, 0.42 + 0.4 * band);
    return c;
}

vec3 aurora() {
    vec2 p = centered();
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y * 0.9);
    c += 0.8 * starField(p, 0.3) * smoothstep(0.85, 0.3, vUv.y);
    vec2 drift = turn();
    for (int i = 0; i < 4; ++i) {
        float f = float(i);
        float bend = fbm(vec2(p.x * 1.3 + f * 3.1 + seed(), f * 1.7) + 0.32 * drift, 4);
        float base = -0.02 + 0.10 * f + 0.55 * (bend - 0.5);
        float up = base - p.y;                       // Height above the lower edge
        float rays = 0.55 + 0.45 * fbm(vec2(p.x * 15.0 + 6.0 * bend, f) + 0.8 * drift.yx, 3);
        float curtain = smoothstep(-0.015, 0.02, up) * exp(-max(up, 0.0) * (4.6 + f));
        c += curtain * rays * mix(ubo.color[2].rgb, ubo.color[3].rgb, clamp(up * 2.4 + 0.12 * f, 0.0, 1.0)) * (0.9 - 0.14 * f);
    }
    // Trees along the horizon
    float x = p.x * 38.0 + seed();
    float tree = hash1(floor(x));
    float spike = (1.0 - abs(fract(x) - 0.5) * 2.0) * (0.025 + 0.055 * tree);
    float hill = halfSize().y - 0.10 - 0.05 * valueNoise(vec2(p.x * 2.0, seed()));
    return mix(c, ubo.color[0].rgb * 0.22, smoothstep(0.0, 2.0 * pixel(), p.y - hill + spike));
}

vec3 ocean() {
    vec2 p = centered();
    float horizon = -0.03;
    float below = p.y - horizon;
    vec2 sunAt = vec2(0.0, horizon - 0.075);
    vec3 sky = palette(0.02 + 0.62 * clamp(vUv.y / 0.5, 0.0, 1.0));
    float haze = fbm(vec2(p.x * 1.8, p.y * 8.0) + seed() + 0.22 * turn(), 5);
    sky = mix(sky, ubo.color[2].rgb, 0.45 * smoothstep(0.5, 0.75, haze) * smoothstep(-0.55, -0.05, p.y));
    float d = length(p - sunAt);
    sky += amount() * (ubo.color[3].rgb * 0.75 * exp(-d * 6.0) + vec3(1.0, 0.94, 0.8) * smoothstep(0.062, 0.056, d));
    if (below < 0.0) return sky;
    // Rows of waves that get closer together towards the horizon
    float depth = 0.09 / (below + 0.012);
    vec2 w = vec2(p.x * depth * 5.0, depth * 9.0);
    float h = 0.0;
    float gain = 0.5;
    for (int i = 0; i < 5; ++i) {
        float f = float(i);
        vec2 dir = normalize(vec2(sin(f * 1.9 + seed()) * 0.6, 1.0));
        float freq = 1.1 * pow(1.75, f);
        h += gain * sin(dot(w, dir) * freq + TAU * phase() * (1.0 + f) + 4.0 * valueNoise(w * 0.4 * (1.0 + f) + f * 7.0));
        gain *= 0.62;
    }
    float far = smoothstep(0.0, 0.4, below);
    vec3 water = mix(ubo.color[1].rgb, ubo.color[0].rgb * 0.75, far);
    water += 0.12 * h * mix(0.35, 1.0, far) * ubo.color[2].rgb;
    float lane = exp(-pow(p.x / (0.05 + below * 0.42), 2.0));
    float chop = valueNoise(vec2(p.x * 26.0 * (0.5 + depth), depth * 60.0) + 1.5 * turn());
    float glint = smoothstep(0.42, 0.95, h * 0.40 + 0.30 * lane + 0.55 * chop);
    water += amount() * lane * (0.18 + glint) * ubo.color[3].rgb;
    water = mix(water, sky * 0.8, 0.55 * exp(-below * 28.0));
    return water;
}

vec3 mountains() {
    vec2 p = centered();
    vec3 sky = mix(ubo.color[1].rgb, ubo.color[3].rgb, smoothstep(-0.05, 0.75, vUv.y));
    vec2 sunAt = vec2(-halfSize().x * 0.38, -halfSize().y * 0.42);
    float d = length(p - sunAt);
    sky += amount() * ubo.color[3].rgb * 0.4 * exp(-d * 4.0);
    vec3 c = sky + amount() * vec3(1.0, 0.96, 0.86) * smoothstep(0.066, 0.060, d);
    for (int i = 0; i < 5; ++i) {
        float f = float(i);
        float k = f / 4.0;
        float x = p.x * (1.0 + 0.45 * f) + f * 13.7 + seed();
        float ridge = abs(fbm(vec2(x * 1.15, f), 5) - 0.5) * 2.0;
        float top = mix(-0.10, 0.36, k) * (halfSize().y / 0.5) - (0.34 - 0.15 * k) * (1.0 - ridge) + 0.12
                  - 0.012 * fbm(vec2(x * 14.0, f * 3.0), 3);
        vec3 rock = mix(mix(ubo.color[2].rgb, ubo.color[1].rgb, 0.35), ubo.color[0].rgb, k);
        float within = p.y - top;
        // Mist gathers in the valleys and drifts sideways
        float mist = fbm(vec2(p.x * 2.2 + f, p.y * 3.4) + 0.45 * turn() * (0.5 + k), 4);
        rock = mix(rock, sky, (1.0 - 0.78 * k) * smoothstep(0.0, 0.34, within) * (0.45 + 0.75 * mist));
        c = mix(c, rock, smoothstep(0.0, 1.8 * pixel(), within));
    }
    return c;
}

vec3 snowfall() {
    vec2 p = centered();
    vec3 c = overlay() ? vec3(0.0) : mix(ubo.color[0].rgb, ubo.color[2].rgb, smoothstep(0.0, 1.0, vUv.y));
    if (!overlay()) {
        // Snowy hills with trees
        for (int i = 0; i < 3; ++i) {
            float f = float(i);
            float x = p.x * (1.0 + 0.5 * f) + f * 9.1 + seed();
            float top = halfSize().y - 0.34 + 0.105 * f - 0.11 * valueNoise(vec2(x * 1.5, f));
            float cell = floor(x * 16.0);
            float tall = step(0.45, hash1(cell + f * 71.0)) * (0.05 + 0.075 * hash1(cell + 3.0));
            float steps = 0.72 + 0.28 * fract((top - p.y) * 46.0);
            float tree = tall * (1.0 - min(1.0, abs(fract(x * 16.0) - 0.5) * 2.6 / steps));
            vec3 pine = mix(ubo.color[1].rgb, ubo.color[0].rgb * 0.55, 0.4 + 0.3 * f);
            c = mix(c, pine, smoothstep(0.0, 2.0 * pixel(), p.y - top + tree) * step(0.001, tree));
            c = mix(c, mix(ubo.color[2].rgb, ubo.color[3].rgb, 0.4 + 0.3 * f), smoothstep(0.0, 2.0 * pixel(), p.y - top));
        }
    }
    for (int i = 0; i < 6; ++i) {
        float f = float(i);
        float cells = 17.0 - 2.3 * f;
        float fall = 1.0 + floor(f * 0.5);
        vec2 q = p * cells;
        q.x += 0.35 * sin(TAU * phase() + f * 1.7 + q.y * 0.35);
        float rows = 24.0; // Rows repeat, so a whole number of them can pass during one loop
        q.y -= rows * fall * phase() * 0.5;
        vec2 id = floor(q);
        id.y = mod(id.y, rows * 0.5);
        vec2 rnd = hash22(id + f * 19.0 + seed());
        vec2 d = fract(q) - 0.25 - 0.5 * rnd;
        float r = mix(0.05, 0.13, rnd.x);
        c += smoothstep(r, r * 0.25, length(d)) * mix(0.35, 0.95, f / 5.0) * step(0.25, rnd.y) * ubo.color[3].rgb;
    }
    return c;
}

vec3 underWater() {
    vec2 p = centered();
    float deep = vUv.y;
    vec3 c = mix(ubo.color[2].rgb, ubo.color[0].rgb, smoothstep(0.0, 1.0, deep));
    vec2 drift = turn();
    // Shafts of light from above
    vec2 from = vec2(0.12, -halfSize().y - 0.5);
    float angle = atan(p.x - from.x, p.y - from.y);
    float shafts = pow(fbm(vec2(angle * 9.0 + seed(), 0.0) + 0.5 * drift, 4), 2.2)
                 + 0.6 * pow(fbm(vec2(angle * 21.0, 5.0) - 0.6 * drift.yx, 3), 2.4);
    c += shafts * 1.9 * ubo.color[3].rgb * exp(-deep * 1.9);
    // Ripples on the surface
    vec2 q = vec2(p.x, (p.y + halfSize().y) * 3.0) * 5.0;
    float net = 0.0;
    for (int i = 0; i < 3; ++i) {
        q += 0.7 * vec2(sin(q.y * 1.3 + TAU * phase() + float(i)), cos(q.x * 1.1 - TAU * phase()));
        net += 1.0 - abs(sin(q.x + 0.4 * q.y));
    }
    c += pow(net / 3.0, 3.0) * 0.75 * exp(-deep * 5.0) * vec3(0.85, 1.0, 1.0);
    // Bubbles
    for (int i = 0; i < 3; ++i) {
        float f = float(i);
        float cells = 7.0 + 4.0 * f;
        vec2 b = p * cells;
        b.y += 12.0 * phase() * (1.0 + step(1.5, f));
        b.x += 0.25 * sin(b.y * 1.2 + f);
        vec2 id = floor(b);
        id.y = mod(id.y, 12.0);
        vec2 rnd = hash22(id + f * 11.0 + seed());
        vec2 d = fract(b) - 0.3 - 0.4 * rnd;
        float r = 0.05 + 0.10 * rnd.x;
        float ring = smoothstep(0.03, 0.0, abs(length(d) - r)) + 0.8 * smoothstep(0.035, 0.0, length(d + r * 0.4));
        c += ring * step(0.80, rnd.y) * 0.55 * ubo.color[3].rgb;
    }
    return c;
}

void main() {
    int scene = int(ubo.params.x + 0.5);
    vec3 c;
    if (scene == 0) c = clouds();
    else if (scene == 1) c = stars();
    else if (scene == 2) c = aurora();
    else if (scene == 3) c = ocean();
    else if (scene == 4) c = mountains();
    else if (scene == 5) c = snowfall();
    else c = underWater();
    emit(c);
}
