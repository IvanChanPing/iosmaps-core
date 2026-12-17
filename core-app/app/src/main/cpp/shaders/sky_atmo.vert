#version 450
// sky_atmo.vert — the globe's atmosphere ring (S2) = iOS GlobeAtmosphere::globe_atmosphere_vertex (VectorKit 24B156
// default.metallib, IR read 2026-12-16, tmp/globe-c/SKY_LAYOUT_DISTILLED.md AV29-136). A flat disk of 200 rim vertices
// + centre, centred on the Earth and facing the camera, radius outerRadius metres; drawn behind the globe ground.
// Contract: p = disk * outerRadius; d = |p|; p.z += d / horizonDistance; p = normalize(p) * d; clip = mvp * (p, 1);
// clip.z = clip.w * 0.99999988. mvp = projection * earthCoronaModelview (globe.cpp globe::sky). OURS: the Android
// surface pre-rotation (same 2x2 as map_globe.vert). Night/sun lighting terms are not applied (see sky_atmo.frag).
layout(location = 0) in vec4 disk;   // (cos, sin, 0, 0) on the rim, (0, 0, 0, 0) at the centre
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 radii;      // outerRadius, horizonDistance, innerRadius, colorMidPoint
    vec4 horizon;    // horizonColor (style 238)
    vec4 mid;        // midColor (style 92)
    vec4 rotation;   // 2x2 surface pre-rotation
} pc;
layout(location = 0) out float distanceM;

void main() {
    vec3 p = disk.xyz * pc.radii.x;
    float d = length(p);
    p.z += d / pc.radii.y;
    if (d > 0.0) p = normalize(p) * d;
    vec4 clip = pc.mvp * vec4(p, 1.0);
    clip.z = clip.w * 0.99999988;
    distanceM = d;
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y,
                       clip.z, clip.w);
}
