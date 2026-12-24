#version 440
#extension GL_GOOGLE_include_directive : enable
#include "stock_common.glsl"

// 0 bokeh, 1 skyline, 2 confetti, 3 fireworks, 4 hearts, 5 gold dust, 6 stage lights, 7 light leak,
// 8 film dust, 9 sparkles. Overlays are drawn on black, for the Screen blend mode.

vec3 backdrop() {
    return overlay() ? vec3(0.0) : mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y);
}

vec3 bokeh() {
    vec2 p = centered();
    vec3 c = backdrop() * (1.15 - 0.6 * length(p));
    for (int i = 0; i < 42; ++i) {
        float f = float(i);
        vec2 rnd = hash22(vec2(f, seed()));
        float rnd2 = hash1(f + 17.0 + seed());
        float size = mix(0.022, 0.115, rnd2 * rnd2);
        vec2 at = (rnd - 0.5) * 2.0 * (halfSize() + 0.05);
        at += 0.055 * vec2(cos(TAU * (phase() + rnd.x)), sin(TAU * (phase() + rnd.y)));
        float d = length(p - at);
        float soft = mix(0.0035, 0.018, rnd2);
        float disc = smoothstep(size, size - soft, d);
        float rim = smoothstep(size * 0.45, size, d) * disc;
        float beat = 1.0 + floor(2.0 * rnd.y);
        float glow = 0.42 + 0.58 * pow(0.5 + 0.5 * sin(TAU * (beat * phase() + rnd.x)), 2.0);
        c += (disc * 0.24 + rim * 0.16) * glow * mix(ubo.color[2].rgb, ubo.color[3].rgb, rnd.x);
    }
    return c;
}

vec3 skyline() {
    vec2 p = centered();
    float ground = halfSize().y * 0.62;
    vec3 c = palette(0.62 * smoothstep(-halfSize().y, ground, p.y));
    c += 0.8 * step(0.985, hash21(floor(p * 60.0) + seed())) * smoothstep(0.17, 0.05, length(fract(p * 60.0) - 0.5)) * smoothstep(0.1, -0.4, p.y);
    float y = p.y < ground ? p.y : ground - (p.y - ground) * 1.5; // Mirrored in the water
    vec2 q = vec2(p.x, y);
    if (p.y > ground) {
        q.x += 0.010 * sin(p.y * 190.0 + TAU * phase() * 2.0) + 0.006 * sin(p.y * 71.0 - TAU * phase());
        c = palette(0.62 * smoothstep(-halfSize().y, ground, y));
    }
    for (int i = 0; i < 3; ++i) {
        float f = float(i);
        float cells = 11.0 - 2.2 * f;
        float x = q.x * cells + f * 5.3 + seed();
        float id = floor(x);
        float rnd = hash1(id + f * 37.0);
        float slim = 0.5 - 0.10 * hash1(id + 7.0);
        float inside = step(abs(fract(x) - 0.5), slim);
        float tall = (0.16 + 0.40 * rnd * rnd) * (1.0 - 0.18 * f) * (halfSize().y / 0.5) * 0.92 + 0.02;
        float mast = step(0.7, rnd) * step(abs(fract(x) - 0.5), 0.02) * 0.05;
        float top = ground - tall - mast;
        float wall = step(top, q.y) * max(inside * step(ground - tall, q.y), step(0.001, mast));
        vec3 tone = mix(mix(ubo.color[1].rgb, ubo.color[0].rgb, 0.45), ubo.color[0].rgb * 0.30, (f + 1.0) / 3.0);
        c = mix(c, tone, wall);
        vec2 win = vec2(fract(x) * 7.0, (ground - q.y) * 46.0);
        vec2 wid = floor(win);
        vec2 e = abs(fract(win) - 0.5);
        float lit = step(0.56, hash21(wid + id * 13.0 + f * 91.0));
        float blink = hash21(wid * 1.7 + id);
        lit *= blink > 0.94 ? step(0.5, fract(phase() + blink * 9.0)) : 1.0;
        c += wall * inside * lit * step(e.x, 0.27) * step(e.y, 0.30) * step(1.0, win.y) * step(ground - tall + 0.02, q.y)
           * mix(ubo.color[3].rgb, vec3(0.8, 0.9, 1.0), 0.35 * step(0.7, blink)) * (0.42 + 0.24 * f);
    }
    c += ubo.color[2].rgb * 0.30 * exp(-abs(p.y - ground) * 9.0);
    return p.y > ground ? c * 0.55 : c;
}

vec3 confetti() {
    vec2 p = centered();
    vec3 c = overlay() ? vec3(0.0) : mix(ubo.color[0].rgb * 1.1, ubo.color[0].rgb * 0.72, length(p));
    for (int i = 0; i < 5; ++i) {
        float f = float(i);
        float cells = 13.0 - 1.9 * f;
        vec2 q = p * cells;
        float rows = 10.0;
        q.y -= rows * phase() * (1.0 + step(2.5, f));
        float lane = floor(q.x);
        q.x += 0.22 * sin(TAU * phase() + lane * 1.3 + f);
        vec2 id = vec2(floor(q.x), mod(floor(q.y), rows));
        vec2 rnd = hash22(id + f * 23.0 + seed());
        vec2 d = fract(q) - 0.30 - 0.40 * rnd;
        float spin = floor(1.0 + 3.0 * rnd.x);
        d = rot(TAU * (rnd.y + phase() * (rnd.x > 0.5 ? 1.0 : -1.0))) * d;
        float flip = cos(TAU * (spin * phase() + rnd.y));
        d.y /= max(0.12, abs(flip));
        float w = cells * pixel();
        float piece = rnd.x > 0.72 ? length(d) - 0.105 : max(abs(d.x) - 0.115, abs(d.y) - 0.065);
        vec3 tint = palette(floor(hash21(id + f * 3.0) * 4.0) / 3.0);
        if (floor(hash21(id + f * 3.0) * 4.0) < 0.5) tint = ubo.color[1].rgb * 0.6 + 0.4;
        c = mix(c, tint * (0.72 + 0.34 * flip), smoothstep(w, -w, piece) * step(0.34, hash21(id + 0.7 + f)));
    }
    return c;
}

vec3 fireworks() {
    vec2 p = centered();
    vec3 c = overlay() ? vec3(0.0) : mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y * vUv.y);
    for (int i = 0; i < 7; ++i) {
        float f = float(i);
        float start = f / 7.0;
        float t = fract(phase() * 2.0 - start) * 2.0;       // Each burst plays twice per loop
        vec2 rnd = hash22(vec2(f, seed() + 4.0));
        vec2 at = (rnd - 0.5) * vec2(1.5, 0.9) * halfSize() - vec2(0.0, 0.14 * halfSize().y / 0.5);
        if (t < 0.28) { // The rocket climbs
            float k = t / 0.28;
            vec2 tip = vec2(at.x, mix(halfSize().y + 0.05, at.y, 1.0 - (1.0 - k) * (1.0 - k)));
            vec2 d = p - tip;
            c += ubo.color[3].rgb * 0.0016 / (abs(d.x) + 0.0022) * step(0.0, d.y) * exp(-d.y * 24.0) * 0.8;
            continue;
        }
        float age = (t - 0.28) / 1.3;
        if (age > 1.0) continue;
        vec2 d = p - at;
        d.y -= 0.10 * age * age;
        float r = length(d);
        float reach = (0.19 + 0.13 * rnd.x) * (1.0 - pow(1.0 - age, 3.0));
        float rays = 26.0 + floor(14.0 * rnd.y);
        float a = atan(d.y, d.x) / TAU * rays;
        float ray = hash1(floor(a) + f * 53.0);
        float end = reach * (0.72 + 0.28 * ray);
        float across = abs(fract(a) - 0.5) * TAU / rays * r;
        float fade = pow(1.0 - age, 1.6);
        float spark = exp(-abs(r - end) * 70.0) * smoothstep(0.0085, 0.0, across);
        float trail = smoothstep(end * 0.35, end, r) * step(r, end) * smoothstep(0.0048, 0.0, across) * 0.9;
        vec3 tint = palette(0.36 + 0.64 * rnd.y);
        c += fade * (2.4 * spark + trail) * mix(tint, vec3(1.0), 0.4 * spark) + tint * fade * 0.22 * exp(-r * 7.0);
        c += vec3(1.0, 0.95, 0.85) * exp(-r * 38.0) * smoothstep(0.14, 0.0, age);
    }
    return c;
}

float heartShape(vec2 p) { // About one unit wide, negative inside
    p.y = -p.y + 0.42;
    p.x = abs(p.x);
    if (p.y + p.x > 1.0) return length(p - vec2(0.25, 0.75)) - 0.35355;
    vec2 a = p - vec2(0.0, 1.0);
    vec2 b = p - 0.5 * max(p.x + p.y, 0.0);
    return sqrt(min(dot(a, a), dot(b, b))) * sign(p.x - p.y);
}

vec3 hearts() {
    vec2 p = centered();
    vec3 c = overlay() ? vec3(0.0) : mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y) * (1.08 - 0.4 * length(p));
    for (int i = 0; i < 26; ++i) {
        float f = float(i);
        vec2 rnd = hash22(vec2(f, seed() + 2.0));
        float k = hash1(f * 3.0 + 1.0);
        float size = mix(0.035, 0.145, k * k);
        float rise = fract(rnd.y + phase() * (k > 0.6 ? 2.0 : 1.0));
        vec2 at = vec2((rnd.x - 0.5) * 2.0 * (halfSize().x + 0.05), mix(halfSize().y + 0.16, -halfSize().y - 0.16, rise));
        at.x += 0.045 * sin(TAU * (rise * 2.0 + rnd.x));
        vec2 q = rot(0.32 * sin(TAU * (rise * 2.0 + rnd.y))) * (p - at) / size;
        float d = heartShape(q);
        float blur = mix(0.10, 0.012, k) + pixel() / size;
        vec3 tint = mix(ubo.color[2].rgb, ubo.color[3].rgb, hash1(f + 5.0));
        tint += 0.35 * smoothstep(0.35, 0.0, length(q - vec2(-0.20, -0.20)));
        c = mix(c, tint, smoothstep(blur, -blur, d) * mix(0.32, 0.9, k));
    }
    return c;
}

vec3 goldDust() {
    vec2 p = centered();
    vec3 c = backdrop() * (1.2 - 0.9 * length(p));
    float flow = fbm(p * 2.2 + seed() + 0.35 * turn(), 4);
    c += ubo.color[2].rgb * 0.26 * smoothstep(0.42, 0.8, flow);
    for (int layer = 0; layer < 5; ++layer) {
        float f = float(layer);
        float cells = 34.0 - 5.5 * f;
        vec2 q = p * cells + 1.5 * vec2(valueNoise(p * 3.0 + f), valueNoise(p * 3.0 + f + 9.0));
        q += (0.7 + 0.25 * f) * vec2(cos(TAU * phase() + f), sin(TAU * phase() + f));
        vec2 id = floor(q);
        vec2 rnd = hash22(id + seed() + f * 41.0);
        vec2 d = fract(q) - 0.25 - 0.5 * rnd;
        float beat = 1.0 + floor(3.0 * rnd.y);
        float flash = pow(0.5 + 0.5 * sin(TAU * (beat * phase() + rnd.x)), 6.0);
        float r = 0.06 + 0.10 * rnd.x;
        float keep = step(0.40, hash21(id + 0.3) + 0.55 * (flow - 0.5));
        c += keep * smoothstep(r, 0.0, length(d)) * (0.20 + 1.1 * flash) * mix(ubo.color[2].rgb, ubo.color[3].rgb, flash);
    }
    return c;
}

vec3 stageLights() {
    vec2 p = centered();
    vec3 c = mix(ubo.color[0].rgb, ubo.color[1].rgb, vUv.y) * 0.75;
    float smoke = fbm(p * 2.6 + seed() + 0.4 * turn(), 5);
    for (int i = 0; i < 6; ++i) {
        float f = float(i);
        vec2 from = vec2((f - 2.5) / 2.5 * halfSize().x * 0.92, -halfSize().y - 0.04);
        float swing = 0.52 * sin(TAU * phase() + f * 1.05) - from.x * 0.45;
        vec2 dir = vec2(sin(swing), cos(swing));
        vec2 d = p - from;
        float along = dot(d, dir);
        float across = abs(d.x * dir.y - d.y * dir.x);
        float width = 0.018 + 0.16 * along;
        float beam = smoothstep(width, width * 0.15, across) * exp(-along * 1.35) * step(0.0, along);
        vec3 tint = mod(f, 2.0) < 0.5 ? ubo.color[2].rgb : ubo.color[3].rgb;
        c += beam * tint * (0.55 + 0.75 * smoke);
        c += tint * 0.0035 / (dot(d, d) + 0.0025);
    }
    float crowd = halfSize().y - 0.10 - 0.035 * abs(sin(p.x * 19.0 + 3.0 * valueNoise(vec2(p.x * 6.0, seed()))))
                - 0.02 * valueNoise(vec2(p.x * 13.0, 4.0));
    return mix(c, ubo.color[0].rgb * 0.18, smoothstep(0.0, 3.0 * pixel(), p.y - crowd));
}

vec3 lightLeak() {
    vec2 p = centered();
    vec2 d = turn();
    float side = p.x / halfSize().x;
    float a = fbm(vec2(p.y * 1.2, 0.3) + 0.8 * d + seed(), 4);
    float b = fbm(vec2(p.y * 0.9, 2.1) - 0.7 * d.yx + seed(), 4);
    float left = smoothstep(-0.10 + 0.9 * (a - 0.5), -1.25, side);
    float right = smoothstep(0.45 + 0.9 * (b - 0.5), 1.4, side);
    float bar = exp(-pow((p.x - 0.45 * d.x) * 2.7 + 0.8 * p.y, 2.0)) * (0.35 + 0.35 * d.y);
    vec3 c = left * mix(ubo.color[1].rgb, ubo.color[3].rgb, left) + right * mix(ubo.color[1].rgb, ubo.color[2].rgb, right);
    return c * 0.95 + max(bar, 0.0) * ubo.color[2].rgb * 0.5;
}

vec3 filmDust() {
    vec2 p = centered();
    float frame = floor(phase() * 96.0);
    vec2 jump = hash22(vec2(frame, seed()));
    float c = 0.055 * hash21(floor(vUv * ubo.view.xy / max(1.0, ubo.view.y / 720.0)) + jump * 91.0);
    for (int i = 0; i < 9; ++i) { // Specks
        vec2 rnd = hash22(vec2(float(i) + 3.0, frame * 1.7));
        if (rnd.x < 0.45) continue;
        vec2 at = (hash22(vec2(frame, float(i) * 5.0)) - 0.5) * 2.0 * halfSize();
        vec2 q = p - at;
        float wobble = 0.55 + 0.9 * valueNoise(q * 260.0 + frame);
        c += 0.8 * smoothstep(1.0, 0.6, length(q) / (0.0045 * rnd.y + 0.0012) * wobble);
    }
    for (int i = 0; i < 3; ++i) { // Scratches stay for a moment
        float hold = floor(phase() * 12.0) + float(i) * 31.0;
        float x = (hash1(hold + seed()) - 0.5) * 2.0 * halfSize().x + 0.004 * sin(p.y * 9.0 + hold);
        c += step(0.5, hash1(hold + 8.0)) * 0.42 * smoothstep(1.7 * pixel(), 0.0, abs(p.x - x)) * smoothstep(0.25, 0.65, valueNoise(vec2(p.y * 5.0, hold)));
    }
    vec2 h = p - (hash22(vec2(floor(phase() * 24.0), 77.0)) - 0.5) * 2.0 * halfSize(); // One hair
    float curve = abs(length(h - vec2(0.05, 0.0)) - 0.06);
    c += step(0.62, hash1(floor(phase() * 24.0) + 5.0)) * 0.6 * smoothstep(1.8 * pixel(), 0.0, curve) * step(0.0, h.y);
    return vec3(c) * mix(vec3(1.0), ubo.color[3].rgb, 0.4);
}

vec3 sparkles() {
    vec2 p = centered();
    vec3 c = backdrop();
    for (int i = 0; i < 40; ++i) {
        float f = float(i);
        vec2 rnd = hash22(vec2(f + 1.0, seed() + 6.0));
        vec2 at = (rnd - 0.5) * 2.0 * halfSize();
        float beat = 1.0 + floor(3.0 * hash1(f + 2.0));
        float on = pow(max(0.0, sin(TAU * (beat * phase() + hash1(f + 4.0)))), 4.0);
        float size = (0.018 + 0.052 * pow(hash1(f + 7.0), 3.0)) * on + 1e-4;
        vec2 q = abs(p - at) / size;
        float star = 1.0 / (1.0 + 30.0 * q.x * q.y + 0.35 * dot(q, q)) * smoothstep(1.7, 0.0, max(q.x, q.y));
        c += on * star * 1.4 * mix(ubo.color[2].rgb, ubo.color[3].rgb, rnd.y);
    }
    return c;
}

void main() {
    int scene = int(ubo.params.x + 0.5);
    vec3 c;
    if (scene == 0) c = bokeh();
    else if (scene == 1) c = skyline();
    else if (scene == 2) c = confetti();
    else if (scene == 3) c = fireworks();
    else if (scene == 4) c = hearts();
    else if (scene == 5) c = goldDust();
    else if (scene == 6) c = stageLights();
    else if (scene == 7) c = lightLeak();
    else if (scene == 8) c = filmDust();
    else c = sparkles();
    emit(c);
}
