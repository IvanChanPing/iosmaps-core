#version 450
// solid_globe.vert — 3D buildings under the tilted/rotated perspective camera (items 11-13, owner 2026-12-17 "two fingr til
// an chang direc" + "col buildins in 3d"). Same retained 12-byte building vertices as solid.vert (XY/Z SNORM16, wall normal
// SNORM8, source RGB), placed like map_globe.vert: tile point -> the tile's cubic patch -> Tile::View MVP (TileRecord), then
// lifted along the tile's geodetic up by the building height: clip += pc.stripe * elevation, where pc.stripe = viewProj *
// (up metres) * heightScale (globe::upClip, CPU, double). Real perspective depth (no horizon z), depth-tested (mode 4).
// Light on roofs and walls: dayLit below (Apple's, 2026-12-25). Not ported: the soft shadow near the ground.
// Verification: Actions shader compile + phone tilt test (camera view log line, presented solid triangle counts).
layout(push_constant) uniform Push {
    vec4 transform;   // mesh quantisation: tile = q * xy + zw (tile units 0..1, y up = north)
    vec4 rotation;    // 2x2 Android surface pre-rotation of clip.xy
    vec4 color;       // fallback colour (a = 1)
    vec4 line;        // w = family opacity
    vec4 stripe;      // clip offset per unit of signed normalized elevation (height scale already applied)
    vec4 view;        // x = record index
    vec4 lift;        // unused here (map_globe street-ground lift)
    vec4 extra;       // y = G, iOS terrain-on factor (0 = flat ground); z = 0; w = 0..1: share of navColour
} pc;
struct TileRecord {
    mat4 mvp;
    vec4 latCoeffs;
    vec4 scaleCoeffs;
    vec4 controls[16];
    vec4 earthCentreLocal;
    vec4 boundsScale;
};
layout(std430, set = 0, binding = 0) readonly buffer Records { vec4 horizon; TileRecord records[]; };
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 elevationBase;   // x = absolute Z, y = section base T (16-byte SolidVertex, solid.vert)
layout(location = 2) in vec2 normal;
layout(location = 3) in vec4 rgb;
layout(location = 4) in vec2 footprint;       // x = 1 on wall-bottom vertices
layout(location = 5) in vec4 navColour;       // navigation: tile tint x material, a = its opacity (core.cpp colourBuildings)
layout(location = 0) out vec4 faceColor;
invariant gl_Position;                        // the depth-only pass and the colour pass must agree to the last bit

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

vec4 bernstein(float t) {
    float s = 1.0 - t;
    return vec4(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}

void main() {
    TileRecord r = records[int(pc.view.x)];
    vec2 p = position * pc.transform.xy + pc.transform.zw;
    float y = p.y;
    float v = dot(r.latCoeffs, vec4(1.0, y, y * y, y * y * y));
    vec4 bu = bernstein(p.x), bv = bernstein(v);
    vec3 P = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        vec3 row = bv.x * r.controls[4 * i].xyz + bv.y * r.controls[4 * i + 1].xyz +
                   bv.z * r.controls[4 * i + 2].xyz + bv.w * r.controls[4 * i + 3].xyz;
        P += bu[i] * row;
    }
    // solid.vert's placement (iOS ground_base_vertex preserveHeight): Z - T*(1 - G), wall bottoms at or above the raised
    // ground G*Z. G = pc.extra.y: > 0 only in the 3D-button view with terrain on (owner 2026-12-21), else 0 = Z - T as before.
    float G = pc.extra.y;
    float elevation = elevationBase.x - elevationBase.y * (1.0 - G);
    if (footprint.x > 0.5) elevation = max(elevation, G * elevationBase.x);
    vec4 clip = r.mvp * vec4(P, 1.0) + pc.stripe * elevation;
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
    vec4 look = mix(vec4(rgb.a > 0.5 ? rgb.rgb : pc.color.rgb, 1.0), navColour, pc.extra.w);
    faceColor = vec4(dayLit(look.rgb, normal), look.a * pc.color.a * pc.line.w);
}
