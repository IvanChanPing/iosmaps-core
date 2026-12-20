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
layout(location = 0) out vec4 outColor;
// Purpose: use the legacy flat crosswalk's exact 1:1 stripe coverage, without a generated bitmap.
// Invocation: mapped crosswalk draws only; contract: masks disable stripe, ordinary material colours are unchanged.
// Visual: source-aligned alternating white bars. Verification: shader compilation and tour screenshots on Actions.
void main() {
    // A coarse tile must not repaint neighbouring roads when a finer tile arrives.
    if (any(lessThan(regionUV, vec2(0.0))) || any(greaterThanEqual(regionUV, vec2(1.0)))) discard;
    if (pc.stripe.w != 0.0 && fract(stripePhase) >= 0.5) discard;
    // Purpose: apply family opacity after stripe rejection. Invocation: every map draw.
    // Contract: straight alpha with intrinsic material coverage. Verification: Vulkan road pixel check.
    outColor = vec4(pc.color.rgb,pc.color.a * pc.line.w);
}
