#version 450
// landmark.frag — colour x texture 0 (ASTC 8x8 atlas, diffuse) when the part is textured (old test app tree/landmark pass).
layout(push_constant) uniform Push { mat4 mvp; vec4 light; vec4 rotation; vec4 misc; } pc;
layout(set = 0, binding = 0) uniform sampler2D atlas;
layout(location = 0) in vec3 vColour;
layout(location = 1) in vec2 vUV;
layout(location = 2) in float vTex;
layout(location = 0) out vec4 outColor;
void main() {
    vec3 t = pc.misc.x > 0.5 && vTex > 0.5 ? textureLod(atlas, vUV, 0.0).rgb : vec3(1.0);   // one mip; Lod form is valid in non-uniform flow
    outColor = vec4(clamp(vColour * t, 0.0, 1.0), 1.0);
}
