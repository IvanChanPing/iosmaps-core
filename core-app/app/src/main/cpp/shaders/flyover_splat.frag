#version 450
// flyover_splat.frag — Apple Flyover::splat_fragment alpha = min(0.99, p * a * pow(b0 b1 b2, c)) with the layer's (c, p),
// premultiplied "over" back to front (old app live_flyover.hpp, owner-approved shading 2026-12-01; blended in encoded space).
layout(push_constant) uniform Push { mat4 mvp; vec4 rotation; vec4 clip; vec4 misc; } pc;
layout(location = 0) flat in vec4 vColour;
layout(location = 1) in vec3 vBary;
layout(location = 2) flat in vec2 vAlpha;
layout(location = 3) in vec2 vLocal;
layout(location = 0) out vec4 outColor;
void main() {
    if (pc.clip.z > pc.clip.x && (vLocal.x < pc.clip.x || vLocal.x > pc.clip.z || vLocal.y < pc.clip.y || vLocal.y > pc.clip.w)) discard;
    float p = vBary.x * vBary.y * vBary.z;
    if (p <= 0.0 || vColour.a <= 0.0) discard;
    float a = min(0.99, vAlpha.y * vColour.a * pow(p, vAlpha.x)) * pc.misc.x;
    outColor = vec4(vColour.rgb * a, a);
}
