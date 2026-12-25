#version 450
// sat.frag — opaque satellite imagery (iOS Textured raster pipeline: no CLUT by day, no reverse alpha for type 2).
// Night side = iOS FlyoverNight::flyoverNight_fragment (IR read 2026-12-25), mixed in linear colour; its haze is not in this app by day either.
layout(set = 1, binding = 0) uniform sampler2D image;
layout(set = 2, binding = 0) uniform sampler2D cityLights;   // style 33, red only; the day photo again when there is none (view.z = 0)
layout(push_constant) uniform Push { vec4 transform; vec4 rotation; vec4 crop; vec4 view; vec4 sun; } pc;   // view.w: under 1 while an old photo fades out (sat_fade.hpp)
layout(location = 0) in vec2 uv;
layout(location = 1) in float night;
layout(location = 0) out vec4 outColor;
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThanEqual(c, vec3(0.04045))); }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThanEqual(c, vec3(0.0031308))); }
void main() {
    vec3 c = texture(image, uv).rgb;
    float lit = texture(cityLights, uv).r * pc.view.z;
    if (night > 0.0) {
        vec3 day = toLinear(c);
        float n = toLinear(vec3(lit)).r;
        vec3 dark = (day.r + day.g) * vec3(0.048, 0.048, 0.12) + day.b * vec3(0.048, 0.048, 0.0) + n * vec3(1.0, 1.0, 0.4);
        vec3 o = vec3(mix(day.r, dark.r, pow(night, 1.3)), mix(day.gb, dark.gb, night));
        c = toScreen(clamp(mix(o, dark, night), 0.0, 1.0));
    }
    outColor = vec4(c, pc.view.w);
}
