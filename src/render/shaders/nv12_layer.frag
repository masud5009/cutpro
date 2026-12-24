#version 440

layout(location = 0) in vec2 vOrientedUV;
layout(location = 1) in vec2 vSampleUV;

layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform LayerUniforms {
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;
    vec4 posAndScale;
    vec4 anchorAndRot;
    vec4 cropRect;         // x=left, y=top, z=right, w=bottom
    vec4 colorParams;      // x=layerMode(0=YUV,1=Solid), y=isP010(0/1), z=matrixId(0=601,1=709,2=2020), w=isFullRange(0/1)
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuadrant, z=flipSampleY, w=hasAlphaMatte(0/1)
    vec4 solidColor;
    vec4 extraParams0;     // x=matteFeather(0..1), y=matteEdgeExpand(-1..+1), z=matteInvW, w=matteInvH
    vec4 extraParams1;     // x=matteInvert(0/1), y=isPreRasterizedUserMask(0/1), zw=unused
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

layout(binding = 1) uniform sampler2D uTexY;
layout(binding = 2) uniform sampler2D uTexUV;
layout(binding = 3) uniform sampler2D uTexMatte;

float evaluateAlphaMatte(vec2 uv) {
    float feather = clamp(ubo.extraParams0.x, 0.0, 1.0);
    float edgeExpand = clamp(ubo.extraParams0.y, -1.0, 1.0);
    vec2 texelStep = max(ubo.extraParams0.zw, vec2(1.0 / 4096.0));
    bool invertMatte = (ubo.extraParams1.x > 0.5);

    float matteA;
    if (feather <= 0.0005 && abs(edgeExpand) <= 0.0005) {
        matteA = texture(uTexMatte, uv).r;
    } else {
        // Spatial 5x5 tent-weighted neighborhood across `±spatialSpanPx` texels so both
        // `edgeExpand` (choke/expand) and `feather` produce smooth multi-pixel edge ramps.
        float spatialSpanPx = max(feather * 12.0, abs(edgeExpand) * 6.0);
        vec2 stepUv = texelStep * (spatialSpanPx * 0.5);

        const float w1d[5] = float[5](1.0, 2.0, 3.0, 2.0, 1.0);
        float acc = 0.0;
        float wSum = 0.0;
        for (int dy = -2; dy <= 2; ++dy) {
            float wy = w1d[dy + 2];
            for (int dx = -2; dx <= 2; ++dx) {
                float w = wy * w1d[dx + 2];
                vec2 suv = clamp(uv + vec2(float(dx), float(dy)) * stepUv, 0.0, 1.0);
                acc += texture(uTexMatte, suv).r * w;
                wSum += w;
            }
        }
        matteA = acc / wSum;

        if (feather > 0.0005) {
            float center = clamp(0.5 - 0.35 * edgeExpand, 0.08, 0.92);
            float halfW = clamp(0.06 + 0.88 * feather, 0.06, 0.50);
            matteA = smoothstep(max(0.0, center - halfW), min(1.0, center + halfW), matteA);
        } else {
            float center = clamp(0.5 - 0.40 * edgeExpand, 0.05, 0.95);
            matteA = smoothstep(max(0.0, center - 0.08), min(1.0, center + 0.08), matteA);
        }
    }

    if (invertMatte) {
        matteA = 1.0 - matteA;
    }
    return clamp(matteA, 0.0, 1.0);
}

vec3 yuvToRgb(float y, float cb, float cr, int matrixId) {
    vec3 rgb;
    if (matrixId == 0) {
        rgb.r = y + 1.402 * cr;
        rgb.g = y - 0.344136286 * cb - 0.714136286 * cr;
        rgb.b = y + 1.772 * cb;
    } else if (matrixId == 2) {
        rgb.r = y + 1.4746 * cr;
        rgb.g = y - 0.164553127 * cb - 0.571353127 * cr;
        rgb.b = y + 1.8814 * cb;
    } else {
        rgb.r = y + 1.5748 * cr;
        rgb.g = y - 0.187324273 * cb - 0.468124273 * cr;
        rgb.b = y + 1.8556 * cb;
    }
    return clamp(rgb, 0.0, 1.0);
}

vec2 mirrorReflectUv01(vec2 uv) {
    vec2 m = mod(abs(uv), 2.0);
    return clamp(1.0 - abs(1.0 - m), 0.0, 1.0);
}

void main() {
    float minU = clamp(ubo.cropRect.x, 0.0, 1.0);
    float minV = clamp(ubo.cropRect.y, 0.0, 1.0);
    float maxU = clamp(1.0 - ubo.cropRect.z, 0.0, 1.0);
    float maxV = clamp(1.0 - ubo.cropRect.w, 0.0, 1.0);

    if (vOrientedUV.x < minU || vOrientedUV.x > maxU ||
        vOrientedUV.y < minV || vOrientedUV.y > maxV) {
        fragColor = vec4(0.0);
        return;
    }

    int layerMode = int(ubo.colorParams.x + 0.5);
    vec3 rgb;
    float baseAlpha = 1.0;

    if (layerMode == 1) {
        rgb = clamp(ubo.solidColor.rgb, 0.0, 1.0);
        baseAlpha = clamp(ubo.solidColor.a, 0.0, 1.0);
    } else {
        vec2 uv = (ubo.extraParams1.z > 1.0005)
                      ? mirrorReflectUv01(vec2(0.5) + (vSampleUV - vec2(0.5)) * ubo.extraParams1.z)
                      : clamp(vSampleUV, 0.0, 1.0);
        float rawY = texture(uTexY, uv).r;
        vec2 rawUV = texture(uTexUV, uv).rg;

        bool isP010 = (ubo.colorParams.y > 0.5);
        bool isFullRange = (ubo.colorParams.w > 0.5);
        int matrixId = int(ubo.colorParams.z + 0.5);

        float yNorm;
        float cbNorm;
        float crNorm;

        if (isP010) {
            float y16 = rawY * 65535.0;
            vec2 uv16 = rawUV * 65535.0;
            if (isFullRange) {
                yNorm = clamp(y16 / 65472.0, 0.0, 1.0);
                cbNorm = (uv16.x - 32768.0) / 65472.0;
                crNorm = (uv16.y - 32768.0) / 65472.0;
            } else {
                yNorm = clamp((y16 - 4096.0) / 56064.0, 0.0, 1.0);
                cbNorm = (uv16.x - 32768.0) / 57344.0;
                crNorm = (uv16.y - 32768.0) / 57344.0;
            }
        } else {
            if (isFullRange) {
                yNorm = clamp(rawY, 0.0, 1.0);
                cbNorm = rawUV.x - (128.0 / 255.0);
                crNorm = rawUV.y - (128.0 / 255.0);
            } else {
                yNorm = clamp((rawY - (16.0 / 255.0)) * (255.0 / 219.0), 0.0, 1.0);
                cbNorm = (rawUV.x - (128.0 / 255.0)) * (255.0 / 224.0);
                crNorm = (rawUV.y - (128.0 / 255.0)) * (255.0 / 224.0);
            }
        }

        rgb = yuvToRgb(yNorm, cbNorm, crNorm, matrixId);
        if (ubo.opacityAndOrient.w > 0.5 && ubo.extraParams1.y < 0.5) {
            baseAlpha *= evaluateAlphaMatte(uv);
        }
    }

    if (ubo.opacityAndOrient.w > 0.5 && ubo.extraParams1.y > 0.5) {
        baseAlpha *= clamp(texture(uTexMatte, clamp(vOrientedUV, 0.0, 1.0)).r, 0.0, 1.0);
    }

    float outAlpha = clamp(baseAlpha * ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = vec4(rgb * outAlpha, outAlpha);
}
