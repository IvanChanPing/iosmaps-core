#version 450
// globe_base.frag — ground colour where the view ray hits the WGS84 ellipsoid; space (the black clear) elsewhere.
// OURS (labelled), see globe_base.vert. Scaled space: the ellipsoid is the unit sphere. The ray starts at the eye and
// runs through the pixel's far point; the nearest positive hit decides. Beyond the Mercator edge (|lat| > 85.0511 deg)
// the north cap uses pc.cap; the south keeps the land colour (explicit approximation until S2 polar content exists).
layout(push_constant) uniform Push {
    mat4 unproject;
    vec4 eye;
    vec4 rotation;
    vec4 land;
    vec4 cap;
} pc;
layout(location = 0) in vec2 physical;
layout(location = 0) out vec4 outColor;

void main() {
    // physical = R * logical with R orthonormal (multiples of 90 degrees), so logical = transpose(R) * physical.
    vec2 ndc = vec2(pc.rotation.x * physical.x + pc.rotation.z * physical.y,
                    pc.rotation.y * physical.x + pc.rotation.w * physical.y);
    vec4 nearP = pc.unproject * vec4(ndc, 0.0, 1.0);
    vec4 farP = pc.unproject * vec4(ndc, 1.0, 1.0);
    // Direction of the line through both homogeneous points (valid for a far point at infinity, w = 0).
    vec3 d = normalize(nearP.w * farP.xyz - farP.w * nearP.xyz);
    vec3 e = pc.eye.xyz;
    float b = dot(e, d);
    float disc = b * b - (dot(e, e) - 1.0);
    if (disc < 0.0) discard;
    float t = -b - sqrt(disc);
    if (t <= 0.0) discard;
    vec3 h = e + t * d;
    bool cap = abs(h.z) > pc.eye.w * length(h.xy);
    outColor = (cap && h.z > 0.0) ? pc.cap : pc.land;
}
