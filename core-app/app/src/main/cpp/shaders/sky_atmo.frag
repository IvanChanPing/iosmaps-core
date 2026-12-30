#version 450
// sky_atmo.frag — colour of the atmosphere ring (S2) = iOS GlobeAtmosphere::globe_atmosphere_fragment, OUTSIDE branch
// (SKY_LAYOUT_DISTILLED.md AF42-103): span = outer - inner; t1 = clamp((d - inner)/(span*mid)); c = mix(horizon, mid, t1);
// t2 = clamp((d - (inner + span*mid))/(span*(1 - mid))); c = mix(c, black, t2); alpha 1.
// Then, in linear colour as on iOS: c *= mix(1, light, night); c *= base + gain * light (globe::ringLight). The gradient is mixed in linear colour too.
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 radii;      // outerRadius, horizonDistance, strength of the night side, colorMidPoint
    vec4 horizon;
    vec4 mid;
    vec4 lamp;       // base, gain
} pc;
layout(location = 0) in float distanceM;
layout(location = 1) in float light;
layout(location = 0) out vec4 outColor;
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThanEqual(c, vec3(0.04045))); }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThanEqual(c, vec3(0.0031308))); }

void main() {
    float outer = pc.radii.x, inner = 6356752.5, m = pc.radii.w;
    float span = outer - inner;
    float t1 = clamp((distanceM - inner) / (span * m), 0.0, 1.0);
    vec3 c = mix(toLinear(pc.horizon.rgb), toLinear(pc.mid.rgb), t1);
    float t2 = clamp((distanceM - (inner + span * m)) / (span * (1.0 - m)), 0.0, 1.0);
    c *= 1.0 - t2;
    c *= mix(1.0, light, pc.radii.z) * (pc.lamp.x + pc.lamp.y * light);
    outColor = vec4(toScreen(c), 1.0);
}
