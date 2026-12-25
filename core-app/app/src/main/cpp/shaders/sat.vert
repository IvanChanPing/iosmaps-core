#version 450
// sat.vert — Satellite mode imagery (item 13 prerequisite, owner 2026-12-17 "flyo"): Apple style-7 raster tiles as textured
// quads, iOS RasterRenderLayer (UnitQuad, opaque Textured pipeline; old test app SatelliteTiles, phone-confirmed 2026-12-05).
// A 17 x 17 grid per tile so the same quad can bend onto the globe / perspective camera with the map's tile records
// (map_globe.vert maths); flat frames use the tile transform (map.vert maths, oblique y scale). uv = crop.xy + (x, 1 - y) *
// crop.zw: a tile still loading draws its nearest ancestor's image cropped to its square (OURS fallback, <= 3 levels).
layout(push_constant) uniform Push {
    vec4 transform;   // flat: clip = pos * xy + zw (tile -> clip, y flipped)
    vec4 rotation;    // 2x2 Android surface pre-rotation
    vec4 crop;        // texture sub-rectangle u0, v0 (from the image top), du, dv
    vec4 view;        // x = record index, y = 0 flat / 1 globe / 2 or 5 the cube face of a pole photo, z = oblique cos (flat) / 1 = has city lights (globe), w = opacity (sat.frag)
    vec4 sun;         // direction to the sun in the axes of the record (a map square has its own, globe::lightInTile), w = strength of the night side (0 = none)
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
layout(location = 0) in vec2 position;   // tile-local 0..1, y up (north)
layout(location = 0) out vec2 uv;
layout(location = 1) out float night;   // 0 day .. 1 night here

vec4 bernstein(float t) {
    float s = 1.0 - t;
    return vec4(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}

// iOS FlyoverNight::flyoverNight_vertex: clamp(dot(place, -5 * sun), 0, 1) * strength, so dusk reaches a fifth of the radius past the edge.
float nightAt(vec3 place) { return clamp(-5.0 * dot(normalize(place), pc.sun.xyz), 0.0, 1.0) * pc.sun.w; }

void main() {
    night = 0.0;
    uv = pc.crop.xy + vec2(position.x, 1.0 - position.y) * pc.crop.zw;
    vec4 clip;
    if (pc.view.y > 1.5) {
        // Pole photo (style 91), iOS DaVinci::globe_texture_vertex: st in the cube face -> quadratic UV -> point on the unit globe;
        // the record is the ellipsoid's box. The picture's rows run along +t (checked against style 7 in the ring both cover,
        // 2026-12-25: correlation 0.87 north; every flipped or turned reading is below 0.41).
        vec2 st = position * pc.transform.xy + pc.transform.zw - 0.5;
        vec2 q = 4.0 / 3.0 * st * (abs(st) + 1.0);
        vec3 P = normalize(pc.view.y < 3.0 ? vec3(-q.x, -q.y, 1.0) : vec3(q.y, q.x, -1.0));
        uv = position;
        clip = records[int(pc.view.x)].mvp * vec4(P, 1.0);
        if (pc.sun.w > 0.0) night = nightAt(P * records[int(pc.view.x)].boundsScale.xyz);
        clip.z = clip.w - dot(horizon, clip);
    } else if (pc.view.y > 0.5) {
        TileRecord r = records[int(pc.view.x)];
        float y = position.y;
        float v = dot(r.latCoeffs, vec4(1.0, y, y * y, y * y * y));
        vec4 bu = bernstein(position.x), bv = bernstein(v);
        vec3 P = vec3(0.0);
        for (int i = 0; i < 4; ++i) {
            vec3 row = bv.x * r.controls[4 * i].xyz + bv.y * r.controls[4 * i + 1].xyz +
                       bv.z * r.controls[4 * i + 2].xyz + bv.w * r.controls[4 * i + 3].xyz;
            P += bu[i] * row;
        }
        clip = r.mvp * vec4(P, 1.0);
        if (pc.sun.w > 0.0) night = nightAt((P - r.earthCentreLocal.xyz) * r.boundsScale.xyz);
        clip.z = clip.w - dot(horizon, clip);
    } else {
        vec2 p = position * pc.transform.xy + pc.transform.zw;
        p.y *= pc.view.z;
        clip = vec4(p, 0.0, 1.0);
    }
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
