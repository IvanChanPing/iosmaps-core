#version 450
// sky_atmo.vert — the globe's atmosphere ring (S2) = iOS GlobeAtmosphere::globe_atmosphere_vertex (VectorKit 24B156
// default.metallib, IR read 2026-12-16, tmp/globe-c/SKY_LAYOUT_DISTILLED.md AV29-136). A flat disk of 200 rim vertices
// + centre, centred on the Earth and facing the camera, radius outerRadius metres; drawn behind the globe ground.
// Contract: p = disk * outerRadius; d = |p|; p.z += d / horizonDistance; p = normalize(p) * d; clip = mvp * (p, 1);
// clip.z = clip.w * 0.99999988. mvp = projection * earthCoronaModelview (globe.cpp globe::sky). OURS: the Android
// surface pre-rotation (same 2x2 as map_globe.vert).
// Night (satellite, 2026-12-25): the ring follows the sun, same shader, nightLightFade > 0 branch.
layout(location = 0) in vec4 disk;   // (cos, sin, 0, 0) on the rim, (0, 0, 0, 0) at the centre
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 radii;      // outerRadius, horizonDistance, strength of the night side, colorMidPoint
    vec4 horizon;    // horizonColor (style 238); w = sun direction x in the ring's own frame
    vec4 mid;        // midColor (style 92); w = sun direction y
    vec4 rotation;   // 2x2 surface pre-rotation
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
    light = strength > 0.0 ? mix(1.0, clamp(max(1.0 + 3.0 * dot(disk.xy, sun), 0.0) + 0.7 * z2 * z2 * z2 * z2, 1.0 - strength, 1.0), strength) : 1.0;
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y,
                       clip.z, clip.w);
}
