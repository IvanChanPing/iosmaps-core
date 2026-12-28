#version 450
// marks.frag — sheet texel (premultiplied) times tint; lines fade out over their last pixel (1 px anti-aliased edge).
layout(set = 0, binding = 0) uniform sampler2D sheet;
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 tint;
layout(location = 2) in vec2 coverage;
layout(location = 3) in vec3 ray;
layout(location = 4) flat in vec4 eye;
layout(location = 5) flat in vec2 projection;
layout(location = 6) in float lineDepth;   // raised route line (item 22): interpolated z / w, < 0 = ground ray
layout(location = 0) out vec4 outColor;
void main() {
    float a = coverage.y > 0.0 ? clamp(coverage.y - abs(coverage.x), 0.0, 1.0) : 1.0;
    outColor = texture(sheet, uv) * tint * a;
    // For both navigation passes use the near WGS84 hit, including across wide strokes and the arrow.
    // Rationalize the root to avoid cancellation near ground level. Match globe_check and solid_globe.vert.
    gl_FragDepth = gl_FragCoord.z;
    if (eye.w > 0.0) {
        // A route raised onto the raised roads carries its own depth (z / w of its raised points, affine in screen space).
        if (lineDepth >= 0.0) { gl_FragDepth = clamp(lineDepth, 0.0, 1.0); return; }
        float b = -dot(eye.xyz, ray);
        float disc = b*b - dot(ray, ray)*eye.w;
        if (b <= 0.0 || disc < 0.0) discard;
        gl_FragDepth = clamp(projection.x + projection.y * ((b + sqrt(disc)) / eye.w), 0.0, 1.0);
    }
}
