#version 440
#extension GL_GOOGLE_include_directive : enable
#include "stock_common.glsl"

// 0 soft gradient, 1 silk, 2 ink, 3 neon waves, 4 neon grid, 5 hexagons, 6 data field, 7 tunnel,
// 8 halftone, 9 facets, 10 paper shapes, 11 sun rays

vec3 softGradient() {
    vec2 p = centered() * sceneScale();
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int i = 0; i < 6; ++i) {
        float f = float(i);
        vec2 at = (hash22(vec2(f, seed())) - 0.5) * halfSize() * 2.4;
        at += 0.20 * vec2(cos(TAU * (phase() + hash1(f + 3.0))), sin(TAU * (phase() + hash1(f + 9.0))));
        float w = exp(-dot(p - at, p - at) * 6.5) + 0.002;
        sum += w * ubo.color[i % 4].rgb;
        total += w;
    }
    return sum / total;
}

vec3 silk() {
    vec2 p = centered() * 1.5 * sceneScale();
    p = rot(-0.45) * p;
    float t = TAU * phase();
    float h = 0.0;
    float slope = 0.0;
    for (int i = 0; i < 4; ++i) {
        float f = float(i);
        float freq = 1.7 + 1.25 * f;
        float bend = 1.2 * sin(p.x * (1.1 + 0.3 * f) + f * 2.1 + seed() + t);
        float a = p.y * freq * 2.4 + bend + 0.8 * sin(p.x * 2.3 - t + f);
        h += sin(a) / (1.0 + f);
        slope += cos(a) * freq / (1.0 + f);
    }
    vec3 c = palette(0.5 + 0.24 * h);
    float shine = pow(clamp(0.5 + 0.5 * sin(slope * 0.55 + h), 0.0, 1.0), 9.0);
    c *= 0.72 + 0.28 * smoothstep(-2.5, 2.5, slope);
    return c + 0.30 * shine * mix(vec3(1.0), ubo.color[3].rgb, 0.4);
}

vec3 ink() {
    vec2 p = centered() * 2.1 * sceneScale() + seed();
    vec2 d = 0.55 * turn();
    vec2 q = vec2(fbm(p + d, 5), fbm(p + vec2(5.2, 1.3) - d.yx, 5));
    vec2 r = vec2(fbm(p + 3.4 * q + vec2(1.7, 9.2) + 0.5 * d, 5), fbm(p + 3.4 * q + vec2(8.3, 2.8) - 0.4 * d, 5));
    float f = fbm(p + 3.6 * r, 5);
    vec3 c = palette(smoothstep(0.18, 0.78, f));
    c = mix(c, ubo.color[3].rgb, 0.55 * smoothstep(0.42, 0.72, r.y * length(q)));
    return c * (0.62 + 0.8 * f);
}

vec3 neonWaves() {
    vec2 p = centered();
    vec3 c = mix(ubo.color[0].rgb, ubo.color[0].rgb * 0.35, length(p));
    for (int i = 0; i < 9; ++i) {
        float f = float(i);
        float k = f / 8.0;
        float y = 0.16 * sin(p.x * (2.0 + 0.5 * k) + TAU * phase() + f * 0.34 + seed())
                + 0.09 * sin(p.x * (4.6 - 1.4 * k) - TAU * phase() + f * 0.55)
                + 0.022 * (f - 4.0);
        float d = abs(p.y - y);
        vec3 tint = mix(mix(ubo.color[1].rgb, ubo.color[2].rgb, min(1.0, k * 2.0)), ubo.color[3].rgb, max(0.0, k * 2.0 - 1.0));
        c += tint * (0.0022 / (d + 0.0022) * 0.8 + 0.12 * exp(-d * 26.0));
    }
    return c;
}

vec3 neonGrid() {
    vec2 p = centered();
    float horizon = 0.02;
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, smoothstep(-halfSize().y, horizon, p.y));
    float sky = step(p.y, horizon);
    vec2 cell = floor(p * 60.0);
    c += sky * step(0.985, hash21(cell + seed())) * smoothstep(0.35, 0.0, length(fract(p * 60.0) - 0.5))
       * (0.55 + 0.45 * sin(TAU * (phase() * 2.0 + hash21(cell))));
    vec2 sunAt = vec2(0.0, horizon - 0.17);
    float d = length(p - sunAt);
    float slats = step(0.0, sin((p.y - sunAt.y) * 105.0) + 1.0 - smoothstep(-0.06, 0.2, p.y - sunAt.y) * 2.0);
    vec3 sun = mix(ubo.color[3].rgb, ubo.color[2].rgb, smoothstep(-0.18, 0.18, p.y - sunAt.y));
    c = mix(c, sun, sky * slats * smoothstep(0.202, 0.198, d));
    c += sky * ubo.color[2].rgb * 0.40 * exp(-max(d - 0.2, 0.0) * 7.0);
    if (p.y > horizon) {
        float depth = 0.16 / (p.y - horizon + 0.004);
        vec2 g = vec2(p.x * depth * 5.0, depth * 3.2 + 6.0 * phase());
        vec2 w = vec2(depth * 5.0, depth * depth * 3.2 / 0.16) * pixel(); // Width of a pixel on the floor
        vec2 e = abs(fract(g - 0.5) - 0.5);
        vec2 line = smoothstep(w * 1.6 + 0.018, w * 0.4, e) + 0.42 * exp(-e * 11.0);
        float fade = exp(-depth * 0.22);
        c = mix(ubo.color[0].rgb * 0.5, ubo.color[1].rgb, exp(-(p.y - horizon) * 9.0));
        c += fade * (line.x + line.y) * mix(ubo.color[2].rgb, ubo.color[3].rgb, 0.25);
    }
    return c + ubo.color[2].rgb * 0.55 * exp(-abs(p.y - horizon) * 46.0);
}

vec4 hexCell(vec2 p) { // xy = position in the cell, zw = its number
    vec2 s = vec2(1.0, 1.7320508);
    vec4 id = floor(vec4(p, p - vec2(0.5, 1.0)) / s.xyxy) + 0.5;
    vec4 h = vec4(p - id.xy * s, p - (id.zw + 0.5) * s);
    return dot(h.xy, h.xy) < dot(h.zw, h.zw) ? vec4(h.xy, id.xy) : vec4(h.zw, id.zw + 0.5);
}

vec3 hexagons() {
    vec2 p = centered();
    vec4 h = hexCell(p * 9.0 * sceneScale() + seed());
    vec2 a = abs(h.xy);
    float edge = 0.5 - max(dot(a, vec2(0.5, 0.8660254)), a.x);
    float rnd = hash21(h.zw * 2.0 + 3.0);
    float pulse = pow(0.5 + 0.5 * sin(TAU * (phase() * (1.0 + floor(rnd * 2.0)) + rnd)), 5.0);
    float wave = 0.5 + 0.5 * sin(TAU * phase() - length(p) * 9.0);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, 0.3 + 0.5 * rnd - 0.4 * length(p));
    c += pulse * step(0.62, rnd) * ubo.color[2].rgb * 0.75 * smoothstep(0.0, 0.3, edge + 0.08);
    float w = 9.0 * sceneScale() * pixel();
    c += smoothstep(0.022 + w, 0.018, edge) * mix(ubo.color[2].rgb, ubo.color[3].rgb, wave) * (0.22 + 0.6 * wave * wave);
    return c * (1.12 - 0.7 * dot(p, p));
}

vec3 dataField() {
    vec2 p = centered();
    vec3 c = mix(ubo.color[1].rgb, ubo.color[0].rgb, smoothstep(0.0, 0.75, length(p - vec2(0.0, 0.1))));
    // A wavy floor of dots
    for (int i = 0; i < 44; ++i) {
        float k = float(i) / 44.0;
        float depth = 0.32 + 2.3 * (1.0 - k);
        float x = p.x * depth * 11.0;
        float column = floor(x) + 0.5;
        float lift = 0.16 * sin(column * 0.42 + float(i) * 0.31 + TAU * phase() + seed())
                   + 0.11 * sin(column * 0.23 - float(i) * 0.47 - TAU * phase());
        float y = (0.34 - lift) / depth - 0.02;
        vec2 d = vec2((x - column) / (depth * 11.0), p.y - y);
        float r = 0.0048 / depth + pixel() * 0.6;
        float dotShape = smoothstep(r + pixel(), r - pixel(), length(d));
        c += dotShape * mix(ubo.color[2].rgb, ubo.color[3].rgb, clamp(lift * 3.2 + 0.4, 0.0, 1.0)) * (0.25 + 0.95 * k);
    }
    return c;
}

vec3 tunnel() {
    vec2 p = centered();
    float r = length(p) + 1e-3;
    float a = atan(p.y, p.x) / TAU;
    float z = 0.22 / r;
    vec3 c = ubo.color[0].rgb;
    for (int i = 0; i < 3; ++i) {
        float f = float(i);
        float lanes = 26.0 + 16.0 * f;
        float lane = floor(a * lanes);
        float rnd = hash21(vec2(mod(lane, lanes), f + seed()));
        float along = fract(z * (0.32 + 0.22 * rnd) + phase() * (1.0 + floor(3.0 * rnd)) + rnd);
        float streak = smoothstep(0.55, 1.0, along) * smoothstep(1.0, 0.97, along);
        float across = smoothstep(0.42, 0.05, abs(fract(a * lanes) - 0.5));
        c += streak * across * step(0.35, rnd) * palette(0.35 + 0.65 * rnd) * smoothstep(0.0, 0.30, r) * 1.5;
    }
    return c + ubo.color[3].rgb * 0.5 * exp(-r * 9.0);
}

vec3 halftone() {
    vec2 p = centered();
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y);
    vec2 q = rot(0.785) * p * 26.0 * sceneScale();
    vec2 center = rot(-0.785) * ((floor(q) + 0.5) / (26.0 * sceneScale()));
    float wave = 0.5 + 0.5 * sin(TAU * phase() + center.x * 3.0 + center.y * 5.0 + seed());
    float r = 0.60 * smoothstep(-halfSize().y, halfSize().y, center.y) * (0.72 + 0.45 * wave);
    float w = 26.0 * sceneScale() * pixel();
    return mix(c, ubo.color[2].rgb, smoothstep(r + w, r - w, length(fract(q) - 0.5)));
}

vec3 facets() {
    vec2 p = centered() * 5.2 * sceneScale() + seed();
    // Triangles between moving points
    float skew = (p.x + p.y) * 0.36602540;
    vec2 cell = floor(p + skew);
    vec2 best[3];
    vec2 f = fract(p + skew);
    best[0] = cell;
    best[1] = cell + (f.x > f.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
    best[2] = cell + 1.0;
    float level = 0.0;
    float tilt = 0.0;
    for (int i = 0; i < 3; ++i) {
        float rnd = hash21(best[i]);
        level += rnd / 3.0;
        tilt += (float(i) - 1.0) * (0.5 + 0.5 * sin(TAU * (phase() + rnd)));
    }
    float across = 0.5 + 0.30 * (vUv.x - 0.5) + 0.62 * (vUv.y - 0.5);
    return palette(across + 0.34 * (level - 0.5)) * (0.90 + 0.22 * tilt);
}

vec3 paperShapes() {
    vec2 p = centered();
    vec3 c = ubo.color[0].rgb;
    for (int i = 0; i < 16; ++i) {
        float f = float(i);
        vec2 rnd = hash22(vec2(f, seed()));
        vec2 at = (vec2((mod(f, 4.0) + 0.5) / 4.0, (floor(f / 4.0) + 0.5) / 4.0) - 0.5) * 2.0 * halfSize() * 1.08;
        at += (rnd - 0.5) * 0.20 + 0.012 * vec2(cos(TAU * (phase() + rnd.x)), sin(TAU * (phase() + rnd.y)));
        vec2 q = rot(TAU * rnd.x + 0.25 * sin(TAU * phase() + f)) * (p - at);
        float size = 0.035 + 0.045 * rnd.y;
        int kind = int(mod(f * 7.0 + floor(seed()), 5.0));
        float d;
        if (kind == 0) d = length(q) - size;
        else if (kind == 1) d = abs(length(q) - size) - 0.011;
        else if (kind == 2) d = max(abs(q.x) - size, abs(q.y) - 0.012);
        else if (kind == 3) d = max(dot(abs(q), vec2(0.866, 0.5)) + max(q.y, 0.0) * 0.0, q.y) - size * 0.75;
        else d = max(abs(q.y - 0.018 * sin(q.x * 70.0)) - 0.007, abs(q.x) - size * 1.5);
        vec3 tint = ubo.color[1 + int(mod(f, 3.0))].rgb;
        float shadow = smoothstep(0.02, -0.01, d - 0.004) * 0.10;
        c *= 1.0 - shadow;
        c = mix(c, tint, smoothstep(pixel(), -pixel(), d));
    }
    return c;
}

vec3 sunRays() {
    vec2 p = centered();
    p.y -= 0.08;
    float rays = 16.0;
    float a = fract((atan(p.y, p.x) / TAU + phase() / rays) * rays);
    float w = rays / TAU * pixel() / max(length(p), 0.02);
    float light = smoothstep(0.25 - w, 0.25 + w, a) * smoothstep(0.75 + w, 0.75 - w, a);
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, light);
    c = mix(c, ubo.color[2].rgb, 0.8 * exp(-length(p) * 3.6));
    return c * (1.04 - 0.35 * dot(p, p));
}

void main() {
    int scene = int(ubo.params.x + 0.5);
    vec3 c;
    if (scene == 0) c = softGradient();
    else if (scene == 1) c = silk();
    else if (scene == 2) c = ink();
    else if (scene == 3) c = neonWaves();
    else if (scene == 4) c = neonGrid();
    else if (scene == 5) c = hexagons();
    else if (scene == 6) c = dataField();
    else if (scene == 7) c = tunnel();
    else if (scene == 8) c = halftone();
    else if (scene == 9) c = facets();
    else if (scene == 10) c = paperShapes();
    else c = sunRays();
    emit(c);
}
