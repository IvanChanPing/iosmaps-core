#version 450
// glass.frag — the map blurred behind the trip screen's glass pieces (glass_gpu.cpp). Same kernel, rounded mask and saturation as the test app's
// GlassBlurPass. look.w 0: one blur step of the small picture along tap.zw; 1: the blurred picture inside the rounded rectangle.
layout(push_constant) uniform Push { vec4 dst; vec4 box; vec4 look; vec4 tap; } pc;   // box: centre, half size (px); look: radius, alpha, saturation, mode
layout(set = 0, binding = 0) uniform sampler2D picture;
layout(location = 0) out vec4 outColor;
void main() {
    vec2 uv = gl_FragCoord.xy * pc.tap.xy;
    if (pc.look.w < 0.5) {   // 9-tap Gaussian in 5 linear samples
        outColor = texture(picture, uv) * 0.2270270270
            + (texture(picture, uv + pc.tap.zw * 1.3846153846) + texture(picture, uv - pc.tap.zw * 1.3846153846)) * 0.3162162162
            + (texture(picture, uv + pc.tap.zw * 3.2307692308) + texture(picture, uv - pc.tap.zw * 3.2307692308)) * 0.0702702703;
        return;
    }
    vec2 q = abs(gl_FragCoord.xy - pc.box.xy) - (pc.box.zw - pc.look.x);
    float outside = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - pc.look.x;
    float a = clamp(0.5 - outside, 0.0, 1.0) * pc.look.y;
    vec3 rgb = texture(picture, uv).rgb;
    rgb = clamp(mix(vec3(dot(rgb, vec3(0.2126, 0.7152, 0.0722))), rgb, pc.look.z), 0.0, 1.0);
    outColor = vec4(rgb * a, a);
}
