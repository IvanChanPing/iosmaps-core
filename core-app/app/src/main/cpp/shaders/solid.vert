#version 450
// Purpose: project retained12-byte Apple buildings with the same orthographic ground view as map.vert.
// Invocation: depth-tested solid pass; contract: XY/Z SNORM16, wall normal SNORM8, sourceRGB or native style fallback.
// Visual: stationary tiered roofs and shaded walls with no rise animation.
// Verification: Actions shaders/3D/tile-fade receipts.
layout(push_constant) uniform Push {
    vec4 transform; vec4 rotation; vec4 color; vec4 line; vec4 stripe; vec4 view;
} pc;
layout(location=0) in vec2 position;
layout(location=1) in vec2 elevation;   // x = absolute Z, y = section base T (SNORM, metres = value * heightScale)
layout(location=2) in vec2 normal;
layout(location=3) in vec4 rgb;
layout(location=4) in vec2 footprint;   // x = 1 on wall-bottom vertices
layout(location=0) out vec4 faceColor;
// Apple's day light on a face (street_light.hpp factor(), same numbers): roofs 1.02, walls by the way they look. Sun in the west, 70 degrees high.
// wallSky = sky20Grey for a wall looking east, then every 22.5 degrees towards north. Linear light, then back to screen values.
const float wallSky[16] = float[](0.8784, 0.8784, 0.8745, 0.8778, 0.8784, 0.8784, 0.8784, 0.8778, 0.8784, 0.8784, 0.8353, 0.7799, 0.7843, 0.8718, 0.8784, 0.8591);
vec3 dayLit(vec3 c, vec2 wall) {
    float light = 1.02;
    if (dot(wall, wall) >= 0.001) {
        vec2 n = normalize(wall);
        float at = fract(atan(n.y, n.x) / 6.2831853) * 16.0;
        int i = int(at) & 15;
        light = 0.45641102 * max(-0.34202014 * n.x, 0.0) + 0.73046075 * mix(wallSky[i], wallSky[(i + 1) & 15], fract(at));
    }
    vec3 l = mix(c * 0.07739938, pow(c * 0.947867334 + 0.0521327034, vec3(2.4)), greaterThanEqual(c, vec3(0.040449936)));
    l = clamp(l * light, 0.0, 1.0);
    return mix(12.92 * l, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308)));
}
void main() {
    vec2 p=position*pc.transform.xy+pc.transform.zw;
    // iOS DaVinci ground_base_vertex preserveHeight (IR 458-473): z = Z - T*(1 - G), G = pc.stripe.x = e*g*f (terrain-on).
    // Wall bottoms stay at or above the ground under them (G*Z): iOS hides the rest behind its depth-tested ground.
    float G=pc.stripe.x;
    float h=elevation.x-elevation.y*(1.0-G);
    if(footprint.x>0.5)h=max(h,G*elevation.x);
    float height=h*pc.view.z;
    // View distance = +Yup*sin(pitch)-Z*cos(pitch); p.y is Ydown, so both terms are negative.
    // Keeping this sign distinct from screenY prevents roofs and walls collapsing onto one depth plane at45degrees.
    float depth=0.5+(-p.y/pc.line.y*pc.view.y-height*pc.view.x)*pc.view.w;
    p.y=p.y*pc.view.x-height*pc.line.y*pc.view.y;
    gl_Position=vec4(pc.rotation.x*p.x+pc.rotation.y*p.y,pc.rotation.z*p.x+pc.rotation.w*p.y,depth,1.0);
    // Purpose: fade projected roofs and walls with their source, even outside the ground clip.
    // Invocation: solid draw. Contract: depth and shading unchanged. Verification: Vulkan spill pixels.
    faceColor=vec4(dayLit(rgb.a>0.5?rgb.rgb:pc.color.rgb,normal),pc.color.a*pc.line.w);
}
