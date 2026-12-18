#version 450
// landmark.vert — iOS 3D landmark models (item 13) under the tilted/rotated perspective camera. One draw per instance:
// pc.mvp = viewProj * [model axes (east/north rotated by yaw, up) x metres-per-model-unit | anchor ECEF] (VkRenderer, double
// on the CPU). Vertex = landmark.hpp Vertex (28 B). OURS (old test app, owner-compared to iPhone 2026-12-05): light =
// 0.83 ambient + 0.51 sun lambert towards ENU (-0.35, 0.45, 0.82), normals turned by the instance yaw.
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 light;      // cos yaw, sin yaw, ambient, sun
    vec4 rotation;   // 2x2 Android surface pre-rotation of clip.xy
    vec4 misc;       // x = textures on (atlas bound and the device samples ASTC)
} pc;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aNormal;   // snorm8 xyz + textured flag (w)
layout(location = 2) in vec4 aColour;   // unorm8 rgba
layout(location = 3) in vec2 aUV;       // atlas uv
layout(location = 0) out vec3 vColour;
layout(location = 1) out vec2 vUV;
layout(location = 2) out float vTex;
void main() {
    float c = pc.light.x, s = pc.light.y;
    vec3 n = normalize(vec3(c * aNormal.x - s * aNormal.y, s * aNormal.x + c * aNormal.y, aNormal.z));
    float lit = pc.light.z + pc.light.w * max(dot(n, normalize(vec3(-0.35, 0.45, 0.82))), 0.0);
    vColour = aColour.rgb * lit;
    vUV = aUV;
    vTex = aNormal.w;
    vec4 clip = pc.mvp * vec4(aPos, 1.0);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
