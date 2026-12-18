#version 450
// flyover_mesh.frag — atlas sampled at (u, 1 - v) (old app live_flyover.hpp / nmt3325 glTF export). YUV atlases (hardware
// HEVC decode) convert like the approved old overlay: rgb = (Y' , U - 0.5, V - 0.5) through the BT.601 limited matrix.
layout(push_constant) uniform Push { mat4 mvp; vec4 rotation; vec4 clip; vec4 misc; vec4 yuv; } pc;
layout(set = 0, binding = 0) uniform sampler2D tex;     // RGBA atlas, or the Y plane (R8)
layout(set = 0, binding = 1) uniform sampler2D texUv;   // interleaved U, V plane (RG8); a 1x1 image for RGBA atlases
layout(location = 0) in vec2 vUv;
layout(location = 1) in vec2 vLocal;
layout(location = 0) out vec4 outColor;
void main() {
    vec2 tc = vec2(vUv.x, 1.0 - vUv.y);
    vec4 a = texture(tex, tc);
    vec2 c = texture(texUv, tc).rg - 0.5;
    if (pc.clip.z > pc.clip.x && (vLocal.x < pc.clip.x || vLocal.x > pc.clip.z || vLocal.y < pc.clip.y || vLocal.y > pc.clip.w)) discard;
    vec3 rgb = a.rgb;
    if (pc.misc.y > 0.5) {
        float y = (a.r - pc.misc.z) * pc.misc.w;
        rgb = clamp(vec3(y + pc.yuv.x * c.y, y - pc.yuv.y * c.x - pc.yuv.z * c.y, y + pc.yuv.w * c.x), 0.0, 1.0);
    }
    outColor = vec4(rgb, pc.misc.x);
}
