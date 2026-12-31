#version 450
// sky_atmo.frag — colour of the atmosphere ring (S2) = iOS GlobeAtmosphere::globe_atmosphere_fragment, OUTSIDE branch
// (SKY_LAYOUT_DISTILLED.md AF42-103): span = outer - inner; t1 = clamp((d - inner)/(span*mid)); c = mix(horizon, mid, t1);
// t2 = clamp((d - (inner + span*mid))/(span*(1 - mid))); c = mix(c, black, t2); alpha 1.
// Night (satellite only): times `light` from sky_atmo.vert. NOT applied (labelled): iOS then multiplies by lightColor, whose
// Standard-map values were not read (SKY_LIGHT_DISTILLED.md "Open reads"); the iOS simulator frame at the zoom-out stop
// shows the same light blue rim all the way round (run 50109034027 frame 177 s, 2026-12-17), i.e. no visible sun side.
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 radii;      // outerRadius, horizonDistance, strength of the night side, colorMidPoint
    vec4 horizon;
    vec4 mid;
    vec4 rotation;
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
    vec4 c = mix(pc.horizon, pc.mid, t1);
    float t2 = clamp((distanceM - (inner + span * m)) / (span * (1.0 - m)), 0.0, 1.0);
    c = mix(c, vec4(0.0, 0.0, 0.0, 1.0), t2);
    if (light < 1.0) c.rgb = toScreen(toLinear(c.rgb) * light);
    outColor = vec4(c.rgb, 1.0);
}
