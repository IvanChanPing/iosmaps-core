#version 450
// map.frag — flat colour from the push block (same block layout as map.vert).
layout(push_constant) uniform Push {
    vec4 transform;
    vec4 rotation;
    vec4 color;
    vec4 line;
    vec4 stripe;
    vec4 view;
    vec4 lift;
    vec4 extra;   // SHADE: y, z = colour of the dark and the bright slopes (0xRRGGBB as a number), w = strength
} pc;
layout(location = 0) in float stripePhase;
layout(location = 1) in vec2 regionUV;
layout(location = 2) in vec3 tint;   // the batch colour, lit for street areas in 3D
layout(location = 0) out vec4 outColor;
#ifdef SHADE
// Shaded ground of the hiking map: Apple's Hillshade::hillshade_fragment, blend 11 (map-layers/LAYERS.md). Apple reads what is already painted; here the
// areas are shaded while they are painted, which gives the same colour. All in linear light, as Apple's screen buffer hands it out.
layout(location = 3) in vec2 shadeAt;
layout(set = 1, binding = 0) uniform sampler2D shadePicture;
vec3 light(vec3 c) { return mix(c * 0.07739938, pow(c * 0.947867334 + 0.0521327034, vec3(2.4)), greaterThanEqual(c, vec3(0.040449936))); }
vec3 colourOf(float v) { uint n = uint(v); return light(vec3((n >> 16) & 255u, (n >> 8) & 255u, n & 255u) / 255.0); }
vec3 shaded(vec3 colour) {
    vec3 d = light(colour), s = mix(colourOf(pc.extra.y), colourOf(pc.extra.z), texture(shadePicture, shadeAt).r);
    d = clamp(mix(d, d * (1.0 + (2.0 * s - 1.0) * (1.0 - d)), pc.extra.w), 0.0, 1.0);
    return mix(12.92 * d, 1.055 * pow(d, vec3(1.0 / 2.4)) - 0.055, greaterThan(d, vec3(0.0031308)));
}
#endif
// Purpose: Apple's stripe pictures without a texture: crosswalks 60 x 32 px, painted marks 100 x 80 px, both plain rows with only the last part
// (50 % / 10 %) painted. stripe.w = that share, 0 = plain colour. Invocation: mapped crosswalks and marks, dashed lines.
// Coverage = the painted share inside this pixel (box filter), as the picture's smaller copies give on iOS, so thin marks fade instead of flicker.
void main() {
    // A coarse tile must not repaint neighbouring roads when a finer tile arrives.
    if (any(lessThan(regionUV, vec2(0.0))) || any(greaterThanEqual(regionUV, vec2(1.0)))) discard;
#ifdef SHADE
    outColor = vec4(shaded(tint), pc.color.a * pc.line.w);
#else
    float covered = 1.0;
    if (pc.stripe.w != 0.0) {
        float share = pc.stripe.w, size = max(fwidth(stripePhase), 1e-5), a = stripePhase - size * 0.5, b = stripePhase + size * 0.5;
        // painted length up to p: whole periods + the part past (1 - share) of the last one
        covered = clamp(((floor(b) - floor(a)) * share + max(fract(b) - (1.0 - share), 0.0) - max(fract(a) - (1.0 - share), 0.0)) / size, 0.0, 1.0);
        if (covered <= 0.0) discard;
    }
    // Purpose: apply family opacity after stripe rejection. Invocation: every map draw.
    // Contract: straight alpha with intrinsic material coverage. Verification: Vulkan road pixel check.
    outColor = vec4(tint,pc.color.a * pc.line.w * covered);
#endif
}
