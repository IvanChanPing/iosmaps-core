#version 450
// landmark_inst.vert — iOS 3D trees, instanced (terrain-on step 5). landmark.vert with the MVP and light read per instance
// (binding 1, 80 bytes: 4 x vec4 MVP columns + light) instead of push constants, so one draw places every tree of one
// (DVas model, material map, level of detail) on a tile. MVPs are built in double on the CPU (VkRenderer tree pass: flat
// 3D-button camera or tilted globe). Light = old test app tree.vert: ambient + sun Lambert toward ENU (-0.35, 0.45, 0.82),
// normals turned by the instance yaw (light.xy = cos/sin yaw); trees 0.62/0.38, other library models 0.83/0.51.
layout(push_constant) uniform Push {
    mat4 mvp;        // unused here
    vec4 light;      // unused here
    vec4 rotation;   // 2x2 Android surface pre-rotation of clip.xy
    vec4 misc;       // x = textures on
} pc;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aNormal;   // snorm8 xyz + textured flag (w)
layout(location = 2) in vec4 aColour;   // unorm8 rgba
layout(location = 3) in vec2 aUV;       // atlas uv
layout(location = 4) in vec4 iM0;       // instance MVP columns
layout(location = 5) in vec4 iM1;
layout(location = 6) in vec4 iM2;
layout(location = 7) in vec4 iM3;
layout(location = 8) in vec4 iLight;    // cos yaw, sin yaw, ambient, sun
layout(location = 0) out vec3 vColour;
layout(location = 1) out vec2 vUV;
layout(location = 2) out float vTex;
void main() {
    float c = iLight.x, s = iLight.y;
    vec3 n = normalize(vec3(c * aNormal.x - s * aNormal.y, s * aNormal.x + c * aNormal.y, aNormal.z));
    float lit = iLight.z + iLight.w * max(dot(n, normalize(vec3(-0.35, 0.45, 0.82))), 0.0);
    vColour = aColour.rgb * lit;
    vUV = aUV;
    vTex = aNormal.w;
    vec4 clip = mat4(iM0, iM1, iM2, iM3) * vec4(aPos, 1.0);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
