// Shared by the stock scene shaders. Everything that moves uses `phase()`, which runs from 0 to 1
// once per clip, through whole turns or whole-number speeds, so every clip loops without a jump.
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform StockUniforms {
    mat4 clipSpaceCorr;
    vec4 view;
    vec4 params;
    vec4 color[4];
} ubo;

const float PI = 3.14159265;
const float TAU = 6.2831853;

float phase() { return ubo.view.z; }
float seed() { return ubo.view.w; }
float sceneScale() { return ubo.params.y; }
float amount() { return ubo.params.z; }
bool overlay() { return ubo.params.w > 0.5; }
vec2 turn() { return vec2(cos(TAU * phase()), sin(TAU * phase())); }

// The shorter side of the picture runs from -0.5 to 0.5; y points down
vec2 centered() { return (vUv - 0.5) * ubo.view.xy / min(ubo.view.x, ubo.view.y); }
// Half the size of the picture in the same units
vec2 halfSize() { return 0.5 * ubo.view.xy / min(ubo.view.x, ubo.view.y); }
float pixel() { return 1.0 / min(ubo.view.x, ubo.view.y); }

float hash1(float n) {
    n = fract(n * 0.1031 + 0.11);
    n *= n + 33.33;
    n *= n + n;
    return fract(n);
}
float hash21(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
vec2 hash22(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.xx + q.yz) * q.zy);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(hash21(i), hash21(i + vec2(1.0, 0.0)), f.x),
               mix(hash21(i + vec2(0.0, 1.0)), hash21(i + vec2(1.0, 1.0)), f.x), f.y);
}
float fbm(vec2 p, int octaves) {
    float sum = 0.0;
    float gain = 0.5;
    for (int i = 0; i < 6; ++i) {
        if (i >= octaves) break;
        sum += gain * valueNoise(p);
        p = mat2(1.6, 1.2, -1.2, 1.6) * p + 17.3;
        gain *= 0.5;
    }
    return sum;
}

vec3 palette(float t) { // Runs through the four colors
    t = clamp(t, 0.0, 1.0) * 3.0;
    vec3 a = mix(ubo.color[0].rgb, ubo.color[1].rgb, smoothstep(0.0, 1.0, t));
    vec3 b = mix(ubo.color[2].rgb, ubo.color[3].rgb, smoothstep(0.0, 1.0, t - 2.0));
    return mix(a, b, smoothstep(0.0, 1.0, t - 1.0));
}

mat2 rot(float a) {
    float c = cos(a);
    float s = sin(a);
    return mat2(c, s, -s, c);
}

// A little noise hides banding in smooth areas
void emit(vec3 c) {
    c += (hash21(vUv * ubo.view.xy + seed()) - 0.5) / 255.0;
    fragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
