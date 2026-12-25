#version 450
// map.frag — flat colour from the push block (same block layout as map.vert).
layout(push_constant) uniform Push {
    vec4 transform;
    vec4 rotation;
    vec4 color;
    vec4 line;
    vec4 stripe;
    vec4 view;
} pc;
layout(location = 0) in float stripePhase;
layout(location = 1) in vec2 regionUV;
layout(location = 2) in vec3 tint;   // the batch colour, lit for street areas in 3D
layout(location = 0) out vec4 outColor;
// Purpose: Apple's stripe pictures without a texture: crosswalks 60 x 32 px, painted marks 100 x 80 px, both plain rows with only the last part
// (50 % / 10 %) painted. stripe.w = that share, 0 = plain colour. Invocation: mapped crosswalks and marks, dashed lines.
// Coverage = the painted share inside this pixel (box filter), as the picture's smaller copies give on iOS, so thin marks fade instead of flicker.
void main() {
    // A coarse tile must not repaint neighbouring roads when a finer tile arrives.
    if (any(lessThan(regionUV, vec2(0.0))) || any(greaterThanEqual(regionUV, vec2(1.0)))) discard;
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
}
