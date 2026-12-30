#version 450
// sky_atmo.vert — the globe's atmosphere ring (S2) = iOS GlobeAtmosphere::globe_atmosphere_vertex (VectorKit 24B156
// default.metallib, IR read 2026-12-16, tmp/globe-c/SKY_LAYOUT_DISTILLED.md AV29-136). A flat disk of 200 rim vertices
// + centre, centred on the Earth and facing the camera, radius outerRadius metres; drawn behind the globe ground.
// Contract: p = disk * outerRadius; d = |p|; p.z += d / horizonDistance; p = normalize(p) * d; clip = mvp * (p, 1);
// clip.z = clip.w * 0.99999988. mvp = projection * earthCoronaModelview (globe.cpp globe::sky), with the Android
// surface pre-rotation already in it (OURS, vk_renderer.cpp).
// Light (globe::ringLight): night > 0 = the far satellite view with the real sun, else the plain branch.
layout(location = 0) in vec4 disk;   // (cos, sin, 0, 0) on the rim, (0, 0, 0, 0) at the centre
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 radii;      // outerRadius, horizonDistance, strength of the night side, colorMidPoint
    vec4 horizon;    // horizonColor (style 238); w = light direction x in the plane of the ring
    vec4 mid;        // midColor (style 92); w = light direction y
    vec4 lamp;       // base, gain (sky_atmo.frag)
} pc;
layout(location = 0) out float distanceM;
layout(location = 1) out float light;

void main() {
    vec3 p = disk.xyz * pc.radii.x;
    float d = length(p);
    p.z += d / pc.radii.y;
    if (d > 0.0) p = normalize(p) * d;
    vec4 clip = pc.mvp * vec4(p, 1.0);
    clip.z = clip.w * 0.99999988;
    distanceM = d;
    float strength = pc.radii.z;
    vec2 sun = vec2(pc.horizon.w, pc.mid.w);
    float z2 = max(1.0 - dot(sun, sun), 0.0);   // sun z squared: straight behind or in front lights the whole ring (0.7 * z^8)
    float side = dot(disk.xy, sun) + 1.0;
    light = strength > 0.0 ? clamp(max(1.0 + 3.0 * dot(disk.xy, sun), 0.0) + 0.7 * z2 * z2 * z2 * z2, 1.0 - strength, 1.0) : side * side * 0.25;
    gl_Position = clip;
}
