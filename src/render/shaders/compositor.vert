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
    vec4 colorParams;      // mode-specific params
    vec4 opacityAndOrient; // x=opacity, y=sourceRotQuadrant(0..3), z=flipSampleY(0/1), w=unused
    vec4 solidColor;
    vec4 extraParams0;
    vec4 extraParams1;
    vec4 gradeWheelLift;
    vec4 gradeWheelGamma;
    vec4 gradeWheelGain;
    vec4 gradeWheelOffset;
    vec4 gradeLutMin;
    vec4 gradeLutMax;
    vec4 perspective3D;    // x=rotateXRad, y=rotateYRad, z=perspectiveStrength, w=zDepthOffset
    vec4 gradeHsl[8];
    vec4 gradeDetail;
} ubo;

vec2 mapOrientedUvToSourceUv(vec2 uv, int rotQuad) {
    if (rotQuad == 1) {
        return vec2(uv.y, 1.0 - uv.x);
    } else if (rotQuad == 2) {
        return vec2(1.0 - uv.x, 1.0 - uv.y);
    } else if (rotQuad == 3) {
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

    // Transform around anchor in square screen pixels using abs(scale) so Flip H/V never
    // displaces off-center anchors or inverts triangle winding; mirroring happens in UV space
    // cleanly around the clip's own center (0.5, 0.5).
    vec2 absScale = abs(ubo.posAndScale.zw);
    vec2 localPx = (aUnitPos - anchor) * baseSize;
    vec2 scaledPx = localPx * absScale;
    vec2 rotPx = vec2(
        scaledPx.x * cosT - scaledPx.y * sinT,
        scaledPx.x * sinT + scaledPx.y * cosT
    );

    vec2 anchorCanvasPx =
        0.5 * (targetSize - baseSize) + anchor * baseSize + ubo.posAndScale.xy * targetSize;

    float rx = ubo.perspective3D.x;
    float ry = ubo.perspective3D.y;
    float zOff = ubo.perspective3D.w;

    if (abs(rx) <= 1e-6 && abs(ry) <= 1e-6 && abs(zOff) <= 1e-6) {
        // Exact 2D orthographic fast-path (bit-identical to baseline 2D path)
        vec2 finalCanvasNorm = (anchorCanvasPx + rotPx) / targetSize;
        vec2 ndc = vec2(finalCanvasNorm.x * 2.0 - 1.0, 1.0 - finalCanvasNorm.y * 2.0);
        gl_Position = ubo.clipSpaceCorr * vec4(ndc, 0.0, 1.0);
    } else {
        // True 3D perspective projection around `anchorCanvasPx` with perspective-correct `w`
        float perspStr = max(0.15, ubo.perspective3D.z);
        float focalPx = max(targetSize.x, targetSize.y) * (1.35 / perspStr);

        float cx = cos(rx);
        float sx = sin(rx);
        vec3 pXZ = vec3(rotPx.x, rotPx.y * cx, rotPx.y * sx);

        float cy = cos(ry);
        float sy = sin(ry);
        vec3 pXYZ = vec3(pXZ.x * cy + pXZ.z * sy, pXZ.y, -pXZ.x * sy + pXZ.z * cy);

        float zCam = max(focalPx * 0.15, focalPx * (1.0 + zOff) + pXYZ.z);
        float wClip = zCam / focalPx;

        vec2 anchorNdc = vec2(
            (anchorCanvasPx.x / targetSize.x) * 2.0 - 1.0,
            1.0 - (anchorCanvasPx.y / targetSize.y) * 2.0
        );
        vec2 offsetNdc = vec2(
            (pXYZ.x / targetSize.x) * 2.0,
            -(pXYZ.y / targetSize.y) * 2.0
        );
        gl_Position = ubo.clipSpaceCorr * vec4(anchorNdc * wClip + offsetNdc, 0.5 * wClip, wClip);
    }

    vec2 orientedUv = aUnitPos;
    if (ubo.posAndScale.z < 0.0) {
        orientedUv.x = 1.0 - orientedUv.x;
    }
    if (ubo.posAndScale.w < 0.0) {
        orientedUv.y = 1.0 - orientedUv.y;
    }
    vOrientedUV = orientedUv;
    int rotQuad = int(ubo.opacityAndOrient.y + 0.5);
    vec2 sampled = mapOrientedUvToSourceUv(orientedUv, rotQuad);
    if (ubo.opacityAndOrient.z > 0.5) {
        sampled.y = 1.0 - sampled.y;
    }
    vSampleUV = sampled;
}
