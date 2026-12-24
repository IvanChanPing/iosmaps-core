#version 450
// glass.vert — one rectangle for glass.frag (glass_gpu.cpp), corners in clip space of the image itself (already pre-rotated).
layout(push_constant) uniform Push { vec4 dst; vec4 box; vec4 look; vec4 tap; } pc;
void main() {
    vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    gl_Position = vec4(mix(pc.dst.xy, pc.dst.zw, corner), 0.0, 1.0);
}
