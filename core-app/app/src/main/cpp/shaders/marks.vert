#version 450
// marks.vert — app pins and route lines (marks_gpu.cpp), drawn after the labels. Positions arrive in map-surface pixels
// (y down); screen = 2/width, 2/height turns them into clip space, rotation is the surface pre-rotation (as label.vert).
layout(push_constant) uniform Push { vec4 rotation; vec4 screen; vec3 plane; uint hidden; } pc;
layout(location = 0) in vec2 position;   // map-surface pixels
layout(location = 1) in vec2 texcoord;   // sheet uv (lines: the white block)
layout(location = 2) in vec4 color;      // premultiplied tint
layout(location = 3) in vec2 edge;       // x = signed distance from the line centre (px), y = half width + 0.5 (0 = pin)
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 tint;
layout(location = 2) out vec2 coverage;
void main() {
    vec2 p = position * pc.screen.xy - 1.0;
    // Interpolate lifted ground depth before display rotation, leaving depth writes off.
    float depth = clamp(dot(pc.plane, vec3(p, 1.0)), 0.0, 1.0);
    gl_Position = vec4(pc.rotation.x * p.x + pc.rotation.y * p.y, pc.rotation.z * p.x + pc.rotation.w * p.y, depth, 1.0);
    uv = texcoord; tint = pc.hidden != 0u ? unpackUnorm4x8(pc.hidden) : color; coverage = edge;
}
