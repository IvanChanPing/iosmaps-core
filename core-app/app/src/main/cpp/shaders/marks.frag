#version 450
// marks.frag — sheet texel (premultiplied) times tint; lines fade out over their last pixel (1 px anti-aliased edge).
layout(set = 0, binding = 0) uniform sampler2D sheet;
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 tint;
layout(location = 2) in vec2 coverage;
layout(location = 0) out vec4 outColor;
void main() {
    float a = coverage.y > 0.0 ? clamp(coverage.y - abs(coverage.x), 0.0, 1.0) : 1.0;
    outColor = texture(sheet, uv) * tint * a;
}
