#version 450
// flyover_mesh.vert — Apple Flyover photo mesh (item 13c-S2) under the tilted/rotated camera. One draw per height layer:
// pc.mvp = viewProj * [east north up origin] of the tile (flyover.cpp tileMvp, double on the CPU). Vertex =
// AppleFlyoverSource Part corner (east, north, height above the tile ground in decoder metres, atlas u, v), 20 bytes.
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 rotation;   // 2x2 Android surface pre-rotation of clip.xy
    vec4 clip;       // fade clip rectangle in local metres (east0, north0, east1, north1); z <= x = none
    vec4 misc;       // x alpha, y 1 = YUV atlas, z Y offset, w Y scale
    vec4 yuv;        // rv, gu, gv, bu (HwAtlasDecoder.matrix)
} pc;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
layout(location = 0) out vec2 vUv;
layout(location = 1) out vec2 vLocal;
void main() {
    vUv = aUv;
    vLocal = aPos.xy;
    vec4 clip = pc.mvp * vec4(aPos, 1.0);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
