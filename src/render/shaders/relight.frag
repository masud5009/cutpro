#version 440

// GPU virtual relighting pass with linear-light attenuation, screen-space gradient normals,
// optional tracked-face 3D dome normals, and optional cutout-matte subject weighting.
// Runs in source texture space with `sourceRotQuad` awareness so preview and export match exactly.
// When strength <= 1e-4, returns the source sample unchanged (bit-identical bypass).

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

struct GpuFace {
    vec4 box;     // upright x, y, width, height
    vec4 eyes;    // leftEye.xy, rightEye.xy (upright)
    vec4 mouth;   // mouth.xy, confidence, headTiltRad
    vec4 pad;     // reserved
};

layout(std140, binding = 0) uniform RelightUniforms {
    // Header layout MUST match `compositor.vert` `LayerUniforms` through offset 320 (`perspective3D`).
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;
    vec4 colorParams;
    vec4 opacityAndOrient; // z = flipSampleY
    vec4 solidColor;
    vec4 extraParams0;
    vec4 extraParams1;
    vec4 gradeWheelLift;
    vec4 gradeWheelGamma;
    vec4 gradeWheelGain;
    vec4 gradeWheelOffset;
    vec4 gradeLutMin;
    vec4 gradeLutMax;
    vec4 perspective3D;    // kept zero for exact 2D orthographic fast-path
    vec4 frameInfo;        // x = texelX, y = texelY, z = faceCount, w = sourceRotQuad (0..3)
    vec4 lightPosAndSize;  // x = posX, y = posY, z = size, w = softness
    vec4 lightColorStr;    // rgb = linear/sRGB light tint, a = strength [0..1]
    vec4 lightOptions;     // x = ambient [0..1.5], y = subjectBoost [0..1], z = hasMatte (0/1), w = uprightAspect
    GpuFace faces[4];
} ubo;

layout(binding = 1) uniform sampler2D uTexFrame;
layout(binding = 2) uniform sampler2D uTexMatte;

vec2 storedToUpright(vec2 p, int rotQuad) {
    if (rotQuad == 1) return vec2(1.0 - p.y, p.x);
    if (rotQuad == 2) return vec2(1.0 - p.x, 1.0 - p.y);
    if (rotQuad == 3) return vec2(p.y, 1.0 - p.x);
    return p;
}

vec3 srgbToLinear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return pow(c, vec3(2.2));
}

vec3 linearToSrgb(vec3 c) {
    c = max(c, vec3(0.0));
    return clamp(pow(c, vec3(1.0 / 2.2)), 0.0, 1.0);
}

float lumaOf(vec3 rgb) {
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

void main() {
    vec2 suv = clamp(vSampleUV, 0.0, 1.0);
    vec4 srcTexel = texture(uTexFrame, suv);
    float strength = clamp(ubo.lightColorStr.a, 0.0, 1.0);
    if (strength <= 0.0001) {
        fragColor = srcTexel;
        return;
    }

    int rotQuad = int(ubo.frameInfo.w + 0.5);
    int faceCount = int(ubo.frameInfo.z + 0.5);
    vec2 texel = ubo.frameInfo.xy;
    float aspect = max(0.25, ubo.lightOptions.w);

    vec2 p = storedToUpright(suv, rotQuad);
    vec2 lightPos = ubo.lightPosAndSize.xy;
    float lightSize = max(0.05, ubo.lightPosAndSize.z);
    float softness = clamp(ubo.lightPosAndSize.w, 0.0, 1.0);
    float ambient = clamp(ubo.lightOptions.x, 0.0, 1.5);
    float subjectBoost = clamp(ubo.lightOptions.y, 0.0, 1.0);
    bool hasMatte = ubo.lightOptions.z > 0.5;

    // 1. Distance attenuation from movable light source (aspect-corrected circular falloff)
    vec2 delta = (lightPos - p) * vec2(aspect, 1.0);
    float dist = length(delta);
    float innerR = lightSize * (1.0 - softness * 0.85);
    float outerR = lightSize * (1.15 + softness * 0.95) + 0.04;
    float radial = 1.0 - smoothstep(innerR, outerR, dist);
    // Gentle long-tail fill so the directional tint still reads smoothly beyond the core hotspot
    float wideFalloff = exp(-dist * dist / max(0.04, lightSize * lightSize * 1.9));
    float atten = mix(radial, max(radial, wideFalloff * 0.72), softness);

    // 2. Surface pseudo-normal: subtle luminance gradient + smooth dome inside tracked faces
    vec2 stepUv = texel * 2.0;
    float lL = lumaOf(texture(uTexFrame, clamp(suv - vec2(stepUv.x, 0.0), 0.0, 1.0)).rgb);
    float lR = lumaOf(texture(uTexFrame, clamp(suv + vec2(stepUv.x, 0.0), 0.0, 1.0)).rgb);
    float lU = lumaOf(texture(uTexFrame, clamp(suv - vec2(0.0, stepUv.y), 0.0, 1.0)).rgb);
    float lD = lumaOf(texture(uTexFrame, clamp(suv + vec2(0.0, stepUv.y), 0.0, 1.0)).rgb);
    vec2 grad = vec2(lL - lR, lU - lD);
    if (rotQuad == 1) grad = vec2(-grad.y, grad.x);
    else if (rotQuad == 2) grad = -grad;
    else if (rotQuad == 3) grad = vec2(grad.y, -grad.x);
    vec3 N = normalize(vec3(grad * 1.15, 1.0));

    for (int i = 0; i < 4; ++i) {
        if (i >= faceCount) break;
        GpuFace f = ubo.faces[i];
        float conf = f.mouth.z;
        if (conf <= 0.005) continue;
        vec2 fc = f.box.xy + f.box.zw * 0.5;
        vec2 fr = max(f.box.zw * vec2(0.62, 0.72), vec2(0.01));
        vec2 fn = (p - fc) / fr;
        float r2 = dot(fn, fn);
        if (r2 < 1.35) {
            float mask = (1.0 - smoothstep(0.65, 1.35, r2)) * conf;
            vec3 dome = normalize(vec3(fn * 0.72, sqrt(max(0.08, 1.0 - min(0.92, r2 * 0.65)))));
            N = normalize(mix(N, dome, mask * 0.78));
        }
    }

    // 3. Wrapped diffuse lighting in linear color space
    vec3 L = normalize(vec3(delta, 0.42));
    float ndl = dot(N, L);
    float wrapDiff = clamp(ndl * 0.55 + 0.55, 0.0, 1.0);
    float specSoft = pow(max(0.0, dot(N, normalize(L + vec3(0.0, 0.0, 1.0)))), 10.0) * 0.10;

    // 4. Cutout matte weighting (lights the person more strongly than the background)
    float personMask = 1.0;
    if (hasMatte) {
        personMask = clamp(texture(uTexMatte, suv).a, 0.0, 1.0);
    }
    float dirWeight = hasMatte ? mix(1.0 - subjectBoost, 1.0, personMask) : 1.0;
    float ambLevel = hasMatte ? mix(ambient, max(ambient, 0.78), personMask * subjectBoost) : ambient;

    vec3 lightLin = srgbToLinear(ubo.lightColorStr.rgb);
    vec3 baseLin = srgbToLinear(srcTexel.rgb);

    // Combine ambient base with additive key illumination
    vec3 targetLin = baseLin * (ambLevel + lightLin * (atten * wrapDiff * 1.45 * dirWeight))
                   + lightLin * (baseLin * 0.18 + vec3(0.025)) * (atten * specSoft * dirWeight);
    // Keep highlights rolling off softly instead of clipping harshly
    targetLin = targetLin / (vec3(1.0) + targetLin * 0.12);

    vec3 outLin = mix(baseLin, targetLin, strength);
    fragColor = vec4(linearToSrgb(outLin), srcTexel.a);
}
