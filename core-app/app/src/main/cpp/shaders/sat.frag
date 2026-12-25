#version 450
// sat.frag — opaque satellite imagery (iOS Textured raster pipeline: no CLUT by day, no reverse alpha for type 2).
layout(set = 1, binding = 0) uniform sampler2D image;
layout(push_constant) uniform Push { vec4 transform; vec4 rotation; vec4 crop; vec4 view; } pc;   // view.w: under 1 while an old photo fades out (sat_fade.hpp)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(texture(image, uv).rgb, pc.view.w); }
