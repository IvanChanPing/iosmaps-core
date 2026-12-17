#version 450
// ground.frag — globe ground colour (item 5): DaVinci::ground_fragment land-cover branch (metallib IR read 2026-12-17,
// tmp/vk-metal-davinci/DaVinci__ground_fragment.ll lines 394-562):
//   i = rint(styleIndex.r * 255);
//   climate on: T = climate.r, A = climate.g; x = (T - 0x2206h) * 85 + 1.5; y = 3i + 1.5 + (A - 0x2206h) * (A >= c ? 127.5 : 85);
//               colour = palette sampled (linear) at (x, y) / palette size;   off: palette texel (0, i);
//   palette alpha < half 0x3bfe -> water: u = saturate((log2(depth) - lo) / (hi - lo)) (0 for depth <= 0), ramp colour.
// Textures (set 1, ground_gpu.cpp): 0 R8 stack index (nearest), 1 RG8 climate (linear), 2 RGBA8 palette (linear, clamp),
// 3 RGBA8 256 x 1 ramp (linear). OURS: ramp sampled at texel centres (u * 255 + 0.5) / 256 like the host check; no lighting yet.
layout(push_constant) uniform Push {
    vec4 transform; vec4 rotation;
    vec4 color;       // x = climate on, y = ramp log2 low, z = ramp log2 high, w = ramp on
    vec4 line;        // w = opacity
    vec4 stripe; vec4 view;
} pc;
layout(set = 1, binding = 0) uniform sampler2D styleIndex;
layout(set = 1, binding = 1) uniform sampler2D climate;
layout(set = 1, binding = 2) uniform sampler2D palette;
layout(set = 1, binding = 3) uniform sampler2D ramp;
layout(location = 0) in vec2 uv;
layout(location = 1) in float waterDepth;
layout(location = 0) out vec4 outColor;

void main() {
    float i = floor(texture(styleIndex, uv).r * 255.0 + 0.5);
    vec4 p;
    if (pc.color.x > 0.5) {
        const float c = 0.0117645;   // half 0x2206
        vec2 tc = texture(climate, uv).rg;
        float x = (tc.r - c) * 85.0 + 1.5;
        float y = 3.0 * i + 1.5 + (tc.g - c) * (tc.g >= c ? 127.5 : 85.0);
        p = texture(palette, vec2(x, y) / vec2(textureSize(palette, 0)));
    } else {
        p = texelFetch(palette, ivec2(0, int(i)), 0);
    }
    if (p.a < 0.99902 && pc.color.w > 0.5) {
        float u = waterDepth > 0.0 ? clamp((log2(waterDepth) - pc.color.y) / (pc.color.z - pc.color.y), 0.0, 1.0) : 0.0;
        p.rgb = texture(ramp, vec2((u * 255.0 + 0.5) / 256.0, 0.5)).rgb;
    }
    outColor = vec4(p.rgb, pc.line.w);
}
