#version 440

layout(location = 0) in vec2 aUnitPos; // [0..1] x [0..1], (0,0) = top-left of oriented layer

layout(location = 0) out vec2 vOrientedUV;
layout(location = 1) out vec2 vSampleUV;

layout(std140, binding = 0) uniform LayerUniforms {
    mat4 clipSpaceCorr;
    vec4 canvasAndBase;    // x=targetW, y=targetH, z=baseW, w=baseH
    vec4 posAndScale;      // x=posX, y=posY, z=effScaleX, w=effScaleY
    vec4 anchorAndRot;     // x=anchorX, y=anchorY, z=cosTheta, w=sinTheta
    vec4 cropRect;         // x=left, y=top, z=right, w=bottom
    vec4 colorParams;      // x=layerMode, y=isP010, z=matrixId, w=isFullRange
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuadrant(0..3), z=gradeSeam, w=maskSeam
    vec4 solidColor;
} ubo;

vec2 mapOrientedUvToSourceUv(vec2 uv, int rotQuad) {
    if (rotQuad == 1) {
        // 90 deg clockwise display orientation: new (u, v) samples raw (v, 1 - u)
        return vec2(uv.y, 1.0 - uv.x);
    } else if (rotQuad == 2) {
        // 180 deg display orientation
        return vec2(1.0 - uv.x, 1.0 - uv.y);
    } else if (rotQuad == 3) {
        // 270 deg clockwise display orientation: new (u, v) samples raw (1 - v, u)
        return vec2(1.0 - uv.y, uv.x);
    }
    return uv;
}

void main() {
    vec2 targetSize = max(ubo.canvasAndBase.xy, vec2(1.0));
    vec2 baseSize = ubo.canvasAndBase.zw;
    vec2 anchor = ubo.anchorAndRot.xy;
    float cosT = ubo.anchorAndRot.z;
    float sinT = ubo.anchorAndRot.w;

    // Transform around anchor in square screen pixels so aspect ratio never skews rotations
    vec2 localPx = (aUnitPos - anchor) * baseSize;
    vec2 scaledPx = localPx * ubo.posAndScale.zw;
    vec2 rotPx = vec2(
        scaledPx.x * cosT - scaledPx.y * sinT,
        scaledPx.x * sinT + scaledPx.y * cosT
    );

    vec2 anchorCanvasPx =
        0.5 * (targetSize - baseSize) + anchor * baseSize + ubo.posAndScale.xy * targetSize;
    vec2 finalCanvasNorm = (anchorCanvasPx + rotPx) / targetSize;

    // Canvas (0,0) top-left -> NDC (-1, +1); Canvas (1,1) bottom-right -> NDC (+1, -1)
    vec2 ndc = vec2(finalCanvasNorm.x * 2.0 - 1.0, 1.0 - finalCanvasNorm.y * 2.0);
    gl_Position = ubo.clipSpaceCorr * vec4(ndc, 0.0, 1.0);

    vOrientedUV = aUnitPos;
    int rotQuad = int(ubo.opacityAndOrient.y + 0.5);
    vSampleUV = mapOrientedUvToSourceUv(aUnitPos, rotQuad);
}
