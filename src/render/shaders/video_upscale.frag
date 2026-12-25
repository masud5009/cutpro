#version 440

// First-party edge-aware video upscaler shader (Standard quality, no AI model required).
// Uses Catmull-Rom bicubic interpolation with local 2x2 anti-ringing clamping followed by
// gentle edge-aware sharpening suppressed in flat noisy areas (`noiseControl`).
// Samples in full-source pixel coordinates mapped from the current padded tile so adjacent
// tiles match identically at every border pixel with zero seams.

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform UpscaleUniforms {
    // Matches `compositor.vert` `LayerUniforms` through offset 320 (`perspective3D`).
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
    vec4 tileInfo;         // x=srcTileW, y=srcTileH, z=dstOutW, w=dstOutH
    vec4 srcOriginAndSize; // x=padOriginX, y=padOriginY, z=dstOriginX, w=dstOriginY
    vec4 fullSrcAndParams; // x=fullSrcW, y=fullSrcH, z=sharpness [0..1], w=noiseControl [0..1]
} ubo;

layout(binding = 1) uniform sampler2D uTexSrcTile;

float luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

// Fetches a clamped source pixel inside the padded input tile.
vec3 fetchTilePx(ivec2 localPx, ivec2 tileSize) {
    ivec2 c = clamp(localPx, ivec2(0), tileSize - ivec2(1));
    vec2 uv = (vec2(c) + vec2(0.5)) / vec2(tileSize);
    return texture(uTexSrcTile, uv).rgb;
}

// 1D Catmull-Rom cubic weights for fractional offset `t` in [0 .. 1].
vec4 catmullRomWeights(float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    return vec4(
        -0.5 * t + t2 - 0.5 * t3,
         1.0 - 2.5 * t2 + 1.5 * t3,
         0.5 * t + 2.0 * t2 - 1.5 * t3,
        -0.5 * t2 + 0.5 * t3
    );
}

void main() {
    ivec2 tileSize = ivec2(max(vec2(1.0), ubo.tileInfo.xy) + vec2(0.5));
    vec2 dstTileSize = max(vec2(1.0), ubo.tileInfo.zw);
    vec2 padOrigin = ubo.srcOriginAndSize.xy;
    vec2 dstOrigin = ubo.srcOriginAndSize.zw;
    vec2 fullSrc = max(vec2(1.0), ubo.fullSrcAndParams.xy);
    float sharpness = clamp(ubo.fullSrcAndParams.z, 0.0, 1.0);
    float noiseControl = clamp(ubo.fullSrcAndParams.w, 0.0, 1.0);

    // Output pixel coordinate in full destination image space (pixel centers at +0.5).
    // `vOrientedUV` runs [0..1] top-left to bottom-right of the output tile!
    vec2 dstTilePx = clamp(vOrientedUV, 0.0, 0.999999) * dstTileSize;
    vec2 dstFullPx = dstOrigin + floor(dstTilePx) + vec2(0.5);

    // Approximate full destination size carried via `extraParams0.xy`
    vec2 fullDst = max(vec2(1.0), ubo.extraParams0.xy);
    vec2 srcFullCoord = dstFullPx * (fullSrc / fullDst) - vec2(0.5);
    vec2 srcLocalCoord = srcFullCoord - padOrigin;

    ivec2 base = ivec2(floor(srcLocalCoord));
    vec2 fOff = fract(srcLocalCoord);

    // 4x4 Catmull-Rom bicubic interpolation
    vec4 wx = catmullRomWeights(fOff.x);
    vec4 wy = catmullRomWeights(fOff.y);

    vec3 bicubic = vec3(0.0);
    for (int j = -1; j <= 2; ++j) {
        vec3 rowSum = vec3(0.0);
        for (int i = -1; i <= 2; ++i) {
            rowSum += fetchTilePx(base + ivec2(i, j), tileSize) * wx[i + 1];
        }
        bicubic += rowSum * wy[j + 1];
    }

    // Local 2x2 neighborhood min/max for anti-ringing clamping
    vec3 c00 = fetchTilePx(base, tileSize);
    vec3 c10 = fetchTilePx(base + ivec2(1, 0), tileSize);
    vec3 c01 = fetchTilePx(base + ivec2(0, 1), tileSize);
    vec3 c11 = fetchTilePx(base + ivec2(1, 1), tileSize);
    vec3 lo = min(min(c00, c10), min(c01, c11));
    vec3 hi = max(max(c00, c10), max(c01, c11));
    vec3 clean = clamp(bicubic, lo, hi);

    // Edge-aware adaptive sharpening suppressed in flat/noisy regions
    if (sharpness > 0.001) {
        vec3 avg = (c00 + c10 + c01 + c11) * 0.25;
        vec3 detail = clean - avg;
        float edgeContrast = length(vec2(luma(c10 - c00) + luma(c11 - c01),
                                         luma(c01 - c00) + luma(c11 - c10)));
        // Noise gate: flat areas below threshold get zero sharpening
        float thresh = mix(0.006, 0.085, noiseControl);
        float edgeWeight = smoothstep(thresh, thresh + 0.14, edgeContrast);
        // Gentle local boost (CAS-inspired attenuation near black/white extremes)
        float maxRange = max(0.001, luma(hi - lo));
        float gain = sharpness * 0.85 * edgeWeight * (1.0 - 0.35 * maxRange);
        clean = clamp(clean + detail * gain, lo, hi);
    }

    fragColor = vec4(clamp(clean, 0.0, 1.0), 1.0);
}
