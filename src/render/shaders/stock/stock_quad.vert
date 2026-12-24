#version 440

layout(location = 0) out vec2 vUv; // (0,0) = top left

layout(std140, binding = 0) uniform StockUniforms {
    mat4 clipSpaceCorr;
    vec4 view;     // x=width, y=height in pixels, z=loop phase [0..1), w=seed
    vec4 params;   // x=scene, y=scale, z=amount, w=overlay (0/1)
    vec4 color[4];
} ubo;

void main() {
    vec2 uv = vec2(float(gl_VertexIndex & 1), float((gl_VertexIndex >> 1) & 1));
    vUv = uv;
    gl_Position = ubo.clipSpaceCorr * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
