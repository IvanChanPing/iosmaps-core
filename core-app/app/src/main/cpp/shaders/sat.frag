#version 450
// sat.frag — opaque satellite imagery (iOS Textured raster pipeline: no CLUT by day, no reverse alpha for type 2).
// Night side = iOS FlyoverNight::flyoverNight_fragment (IR read 2026-12-25), mixed in linear colour.
// Haze = the same shader and Flyover::flyover_fragment: photo + (0.7, 0.8, 1.0) * haze in linear colour, none of it on the night side.
layout(set = 1, binding = 0) uniform sampler2D image;
layout(set = 2, binding = 0) uniform sampler2D cityLights;   // style 33, red only; the day photo again when there is none (view.z = 0)
layout(push_constant) uniform Push { vec4 transform; vec4 rotation; vec4 crop; vec4 view; vec4 sun; } pc;   // view.w: under 1 while an old photo fades out (sat_fade.hpp)
layout(location = 0) in vec2 uv;
layout(location = 1) in float night;
layout(location = 2) in float haze;
layout(location = 3) flat in float twice;
layout(location = 0) out vec4 outColor;
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), greaterThanEqual(c, vec3(0.04045))); }
vec3 toScreen(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, greaterThanEqual(c, vec3(0.0031308))); }
void main() {
    vec3 c = texture(image, uv).rgb;
    float lit = texture(cityLights, uv).r * pc.view.z;
    if (night > 0.0 || haze > 1e-5) {   // under 1e-5 it cannot be seen: the photo stays as it is
        vec3 day = toLinear(c);
        float n = toLinear(vec3(lit)).r;
        vec3 dark = (day.r + day.g) * vec3(0.048, 0.048, 0.12) + day.b * vec3(0.048, 0.048, 0.0) + n * vec3(1.0, 1.0, 0.4);
        vec3 o = vec3(mix(day.r, dark.r, pow(night, 1.3)), mix(day.gb, dark.gb, night));
        o = mix(o, dark, night);
        vec3 far = (vec3(0.7, 0.8, 1.0) * haze + o) * (1.0 - night);
        c = toScreen(clamp(twice > 0.5 ? mix(o, far, haze) : o + vec3(0.7, 0.8, 1.0) * haze * (1.0 - night), 0.0, 1.0));
    }
    outColor = vec4(c, pc.view.w);
}
