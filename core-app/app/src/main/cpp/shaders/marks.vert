#version 450
// marks.vert — app pins and route lines (marks_gpu.cpp), drawn after the labels. Positions arrive in map-surface pixels
// (y down); screen = 2/width, 2/height turns them into clip space, rotation is the surface pre-rotation (as label.vert).
layout(push_constant) uniform Push { vec4 rotation; vec4 screen; vec4 eye; vec4 dx; vec4 dy; vec4 forwardRay; uint hidden; } pc;
layout(location = 0) in vec2 position;   // map-surface pixels
layout(location = 1) in vec2 texcoord;   // sheet uv (lines: the white block)
layout(location = 2) in vec4 color;      // premultiplied tint
layout(location = 3) in vec2 edge;       // x = signed distance from the line centre (px), y = half width + 0.5 (0 = pin)
layout(location = 4) in float depthIn;   // raised route line: Vulkan depth of this point (z / w), < 0 = ground-ray depth
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 tint;
layout(location = 2) out vec2 coverage;
layout(location = 3) out vec3 ray;
layout(location = 4) flat out vec4 eye;
layout(location = 5) flat out vec2 projection;
layout(location = 6) out float lineDepth;
void main() {
    vec2 p = position * pc.screen.xy - 1.0;
    // Interpolate the logical ground ray before surface rotation. See globe_check for the camera contract.
    ray = pc.forwardRay.xyz + p.x * pc.dx.xyz + p.y * pc.dy.xyz;
    eye = pc.screen.z > 0.0 ? pc.eye : vec4(0.0);
    projection = vec2(pc.dx.w, pc.dy.w);
    gl_Position = vec4(pc.rotation.x * p.x + pc.rotation.y * p.y, pc.rotation.z * p.x + pc.rotation.w * p.y, 0.0, 1.0);
    lineDepth = depthIn;
    uv = texcoord; tint = pc.hidden != 0u ? unpackUnorm4x8(pc.hidden) : color; coverage = edge;
}
