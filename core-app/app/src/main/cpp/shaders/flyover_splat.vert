#version 450
// flyover_splat.vert — Apple Flyover vegetation "triangle splats" (item 13c-S2). Corner = east/north/height f32, RGBA8
// albedo, half(alphaConcentration), half(alphaPreFactor) of its layer (flyover.cpp gpuSplats). Indices are 3i, 3i+1, 3i+2
// (re-sorted far -> near), so gl_VertexIndex % 3 names the corner for the barycentric weights (old app live_flyover.hpp).
layout(push_constant) uniform Push { mat4 mvp; vec4 rotation; vec4 clip; vec4 misc; } pc;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColour;
layout(location = 2) in vec2 aAlpha;
layout(location = 0) flat out vec4 vColour;
layout(location = 1) out vec3 vBary;
layout(location = 2) flat out vec2 vAlpha;
layout(location = 3) out vec2 vLocal;
void main() {
    int k = gl_VertexIndex % 3;
    vBary = vec3(k == 0 ? 1.0 : 0.0, k == 1 ? 1.0 : 0.0, k == 2 ? 1.0 : 0.0);
    vColour = aColour;
    vAlpha = aAlpha;
    vLocal = aPos.xy;
    vec4 clip = pc.mvp * vec4(aPos, 1.0);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
