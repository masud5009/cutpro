#version 440

// Evens out flicker and takes noise out of a video frame, with the help of the frames before and
// after it. A second mode puts the cut-out of the frame back on afterwards.

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform LayerUniforms {
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;
    vec4 colorParams;      // x=noise reduction, y=mode(0=clean, 1=apply cut-out), zw=texel size
    vec4 opacityAndOrient;
    vec4 solidColor;       // x=has frame before, y=has frame after
    vec4 extraParams0;
    vec4 extraParams1;
    vec4 gradeWheelLift;
    vec4 gradeWheelGamma;
    vec4 gradeWheelGain;
    vec4 gradeWheelOffset;
    vec4 gradeLutMin;
    vec4 gradeLutMax;
    vec4 perspective3D;
    vec4 gradeHsl[8];      // Brightness factors, two vectors of 4 bands: frame, before, after
    vec4 gradeDetail;
} ubo;

layout(binding = 1) uniform sampler2D uTexFrame;
layout(binding = 2) uniform sampler2D uTexBefore; // The cut-out frame in mode 1
layout(binding = 3) uniform sampler2D uTexAfter;

float bandGain(int first, float v) {
    float at = clamp(v * 8.0 - 0.5, 0.0, 7.0);
    int a = int(at);
    int b = min(a + 1, 7);
    float ga = ubo.gradeHsl[first + a / 4][a % 4];
    float gb = ubo.gradeHsl[first + b / 4][b % 4];
    return mix(ga, gb, at - float(a));
}

// Luma apart from colour, because the eye needs the detail of luma only
vec3 split(vec3 rgb) {
    float y = dot(rgb, vec3(0.299, 0.587, 0.114));
    return vec3(y, rgb.b - y, rgb.r - y);
}

vec3 join(vec3 ycc) {
    float b = ycc.x + ycc.y;
    float r = ycc.x + ycc.z;
    return vec3(r, (ycc.x - 0.299 * r - 0.114 * b) / 0.587, b);
}

vec3 frameAt(vec2 uv) {
    return split(texture(uTexFrame, clamp(uv, 0.0, 1.0)).rgb);
}

// Mean of 3 x 3 pixels with four samples between them
vec3 meanOf(sampler2D tex, vec2 uv, vec2 texel) {
    vec2 o = texel * 0.667;
    vec3 sum = texture(tex, clamp(uv + vec2(-o.x, -o.y), 0.0, 1.0)).rgb +
               texture(tex, clamp(uv + vec2(o.x, -o.y), 0.0, 1.0)).rgb +
               texture(tex, clamp(uv + vec2(-o.x, o.y), 0.0, 1.0)).rgb +
               texture(tex, clamp(uv + vec2(o.x, o.y), 0.0, 1.0)).rgb;
    return split(sum * 0.25);
}

void main() {
    vec2 uv = clamp(vSampleUV, 0.0, 1.0);
    vec4 source = texture(uTexFrame, uv);

    if (ubo.colorParams.y > 0.5) {
        float a = texture(uTexBefore, uv).a;
        fragColor = vec4(source.rgb * a, a);
        return;
    }

    float gain = bandGain(0, vOrientedUV.y);
    float strength = clamp(ubo.colorParams.x, 0.0, 1.0);
    if (strength <= 0.001) {
        fragColor = vec4(clamp(source.rgb * gain, 0.0, 1.0), 1.0);
        return;
    }

    vec2 texel = ubo.colorParams.zw;
    float sigma = mix(0.008, 0.055, strength); // The noise this expects
    vec3 center = split(source.rgb);
    vec3 mean = meanOf(uTexFrame, uv, texel);

    // The same spot in the frames around, as far as nothing moved there
    vec3 sum = center;
    float weight = 1.0;
    float still = 0.0;
    for (int i = 0; i < 2; ++i) {
        if ((i == 0 ? ubo.solidColor.x : ubo.solidColor.y) < 0.5) {
            continue;
        }
        // Compared at the brightness of this frame
        float even = bandGain(2 + 2 * i, vOrientedUV.y) / max(gain, 0.05);
        vec3 other = (i == 0 ? split(texture(uTexBefore, uv).rgb) : split(texture(uTexAfter, uv).rgb)) * even;
        vec3 otherMean = (i == 0 ? meanOf(uTexBefore, uv, texel) : meanOf(uTexAfter, uv, texel)) * even;
        vec3 d = (otherMean - mean) / (sigma * vec3(0.9, 1.4, 1.4));
        float w = exp(-dot(d, d));
        sum += other * w;
        weight += w;
        still += 0.5 * w;
    }
    vec3 calm = sum / weight;

    // Neighbours that belong to the same surface. Each sample between pixels stands for four.
    vec3 guide = mix(mean, calm, 0.25);
    float range = sigma * 1.1;
    float total = 1.0;
    vec3 blurred = calm;
    vec2 colorSum = calm.yz;
    float colorTotal = 1.0;
    for (int i = 0; i < 20; ++i) {
        float ring = i < 8 ? 1.6 : 3.4;
        float angle = i < 8 ? float(i) * 0.785398 + 0.39 : float(i - 8) * 0.523599;
        vec2 o = vec2(cos(angle), sin(angle)) * ring;
        vec3 s = frameAt(uv + o * texel);
        float dl = (s.x - guide.x) / range;
        vec2 dc = (s.yz - guide.yz) / (range * 2.0);
        float same = exp(-0.5 * dl * dl);
        float w = same * exp(-0.5 * dot(dc, dc)) * (i < 8 ? 1.0 : 0.6);
        blurred.x += s.x * w;
        total += w;
        // Colour noise is coarser, so it is gathered from further away
        vec3 far = frameAt(uv + o * texel * 2.0);
        float fl = (far.x - guide.x) / (range * 1.6);
        vec2 fc = (far.yz - guide.yz) / (range * 2.4);
        float cw = exp(-0.5 * (fl * fl + dot(fc, fc)));
        colorSum += far.yz * cw;
        colorTotal += cw;
    }
    vec3 clean = vec3(blurred.x / total, colorSum / colorTotal);
    // Where nothing moved the frames around did most of the work already
    clean.x = mix(clean.x, calm.x, 0.25 * still);

    float amount = smoothstep(0.0, 0.15, strength);
    fragColor = vec4(clamp(join(mix(center, clean, amount)) * gain, 0.0, 1.0), 1.0);
}
