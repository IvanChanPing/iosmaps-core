#version 450
// solid_globe.vert — 3D buildings under the tilted/rotated perspective camera (items 11-13, owner 2026-12-17 "two fingr til
// an chang direc" + "col buildins in 3d"). Same retained 12-byte building vertices as solid.vert (XY/Z SNORM16, wall normal
// SNORM8, source RGB), placed like map_globe.vert: tile point -> the tile's cubic patch -> Tile::View MVP (TileRecord), then
// lifted along the tile's geodetic up by the building height: clip += pc.stripe * elevation, where pc.stripe = viewProj *
// (up metres) * heightScale (globe::upClip, CPU, double). Real perspective depth (no horizon z), depth-tested (mode 4).
// Light on roofs and walls: dayLight below (Apple's, 2026-12-25). Not ported: the soft shadow near the ground.
// Verification: Actions shader compile + phone tilt test (camera view log line, presented solid triangle counts).
layout(push_constant) uniform Push {
    vec4 transform;   // mesh quantisation: tile = q * xy + zw (tile units 0..1, y up = north)
    vec4 rotation;    // 2x2 Android surface pre-rotation of clip.xy
    vec4 color;       // rgb = first building material (buildingColour)
    vec4 line;        // w = family opacity
    vec4 stripe;      // clip offset per unit of signed normalized elevation (height scale already applied)
    vec4 view;        // x = record index, yzw = third material
    vec4 lift;        // xyz = second material
    vec4 extra;       // y = G, iOS terrain-on factor (0 = flat ground); z, w = 0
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
layout(location = 4) in vec2 footprint;       // x = 1 on wall-bottom vertices, y = material slot / 127
layout(location = 0) out vec4 faceColor;
invariant gl_Position;                        // the depth-only pass and the colour pass must agree to the last bit

// Apple's day light on a face (street_light.hpp factor(), same numbers): roofs 1.02, walls by the way they look. Sun in the west, 70 degrees high.
// wallSky = sky20Grey for a wall looking east, then every 22.5 degrees towards north. 
const float wallSky[16] = float[](0.8784, 0.8784, 0.8745, 0.8778, 0.8784, 0.8784, 0.8784, 0.8778, 0.8784, 0.8784, 0.8353, 0.7799, 0.7843, 0.8718, 0.8784, 0.8591);
float dayLight(vec2 wall) {
    float light = 1.02;
    if (dot(wall, wall) >= 0.001) {
        vec2 n = normalize(wall);
        float at = fract(atan(n.y, n.x) / 6.2831853) * 16.0;
        int i = int(at) & 15;
        light = 0.45641102 * max(-0.34202014 * n.x, 0.0) + 0.73046075 * mix(wallSky[i], wallSky[(i + 1) & 15], fract(at));
    }
    return light;
}
// Apple's building colour (building_look.hpp): the own colour keeps its hue, its brightness moves into the material's range, its strength is scaled,
// then it is multiplied by the material colour and the light. tone = the material's three packed numbers. Result: screen values, a = opacity.
vec4 buildingColour(vec3 own, vec3 tone, float light) {
    uvec3 t = uvec3(tone);   // whole numbers already; + 0.5 would round up above 2^23
    vec3 base = vec3((t.x >> 16) & 255u, (t.x >> 8) & 255u, t.x & 255u) / 255.0;
    vec2 bright = vec2((t.y >> 12) & 4095u, t.y & 4095u) / 4095.0, strength = vec2((t.z >> 16) & 255u, (t.z >> 8) & 255u) / 255.0;
    float y = mix(bright.x, bright.y, dot(own, vec3(0.2126, 0.7152, 0.0722)));
    vec2 hue = vec2(dot(own, vec3(-0.114572, -0.385428, 0.5)), dot(own, vec3(0.5, -0.454153, -0.045847)));
    hue *= strength.y - strength.x + strength.x * 0.5 * min(inversesqrt(max(dot(hue, hue), 1e-8)), 1.0);
    vec3 l = clamp(vec3(y + 1.5748 * hue.y, y - 0.187324 * hue.x - 0.468124 * hue.y, y + 1.8556 * hue.x), 0.0, 1.0);
    l = clamp(l * mix(base * 0.07739938, pow(base * 0.947867334 + 0.0521327034, vec3(2.4)), greaterThanEqual(base, vec3(0.040449936))) * light, 0.0, 1.0);
    return vec4(mix(12.92 * l, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308))), float(t.z & 255u) / 255.0);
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
    float slot = footprint.y * 127.0;
    vec4 c = buildingColour(rgb.a > 0.5 ? rgb.rgb : vec3(1.0), slot < 0.5 ? pc.color.rgb : slot < 1.5 ? pc.lift.xyz : pc.view.yzw, dayLight(normal));
    faceColor = vec4(c.rgb, c.a * pc.line.w);
}
