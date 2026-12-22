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
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuadrant, z=gradeSeam, w=maskSeam
    vec4 solidColor;
} ubo;

layout(binding = 1) uniform sampler2D uTexY;
layout(binding = 2) uniform sampler2D uTexUV;

vec3 yuvToRgb(float y, float cb, float cr, int matrixId) {
    vec3 rgb;
    if (matrixId == 0) {
        // ITU-R BT.601
        rgb.r = y + 1.402 * cr;
        rgb.g = y - 0.344136286 * cb - 0.714136286 * cr;
        rgb.b = y + 1.772 * cb;
    } else if (matrixId == 2) {
        // ITU-R BT.2020 non-constant luminance
        rgb.r = y + 1.4746 * cr;
        rgb.g = y - 0.164553127 * cb - 0.571353127 * cr;
        rgb.b = y + 1.8814 * cb;
    } else {
        // ITU-R BT.709 (default)
        rgb.r = y + 1.5748 * cr;
        rgb.g = y - 0.187324273 * cb - 0.468124273 * cr;
        rgb.b = y + 1.8556 * cb;
    }
    return clamp(rgb, 0.0, 1.0);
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
        vec2 uv = clamp(vSampleUV, 0.0, 1.0);
        float rawY = texture(uTexY, uv).r;
        vec2 rawUV = texture(uTexUV, uv).rg;

        bool isP010 = (ubo.colorParams.y > 0.5);
        bool isFullRange = (ubo.colorParams.w > 0.5);
        int matrixId = int(ubo.colorParams.z + 0.5);

        float yNorm;
        float cbNorm;
        float crNorm;

        if (isP010) {
            // P010LE: 10-bit code value stored in upper 10 bits (<< 6) of 16-bit UNORM [0..65535]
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
    }

    // Extension seam: ubo.opacityAndOrient.z (ColorGrade) & .w (Mask) hook in Phase 4
    float outAlpha = clamp(baseAlpha * ubo.opacityAndOrient.x, 0.0, 1.0);
    fragColor = vec4(rgb * outAlpha, outAlpha);
}
