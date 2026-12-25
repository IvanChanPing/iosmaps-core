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
    vec4 sun;         // direction to the sun in the axes of the record (a map square has its own, globe::lightInTile), w = strength of the night side (0 = none).
                      // Raised ground (relief.w > 0) is never on the night side: then xyz = direction of the North Pole in those axes
    vec4 relief;      // mountains (sat_heights.hpp): x = strength (0 = flat square), y = metres drawn at zero, z = metre -> size of the square, w = near distance (0 = off)
    vec4 area;        // the square's part of the height tile: xy = north-west corner, z = size; w = metres the edge skirt hangs down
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
layout(set = 3, binding = 0) uniform sampler2D heights;   // metres above the ellipsoid, rows from north to south, edge samples on the edges
layout(location = 0) in vec3 position;   // tile-local 0..1, y up (north); z = 1 on the lower rim of the edge skirt
layout(location = 0) out vec2 uv;
layout(location = 1) out float night;   // 0 day .. 1 night here
layout(location = 2) out float haze;    // 0 clear .. 1 at the horizon
layout(location = 3) flat out float twice;   // 1 = squares of iOS' FlyoverNight shader

// Exact place on the globe for the big pieces (levels 0 to 4, TileRecord::scaleCoeffs.w > 0). Apple bends every piece with one cubic patch, which is up to 29
// pixels off on level 1, so the land jumped whenever the level changed (owner 2026-12-25). x, y = the piece's south-west corner in the world (-0.5 .. 0.5,
// y north), w = its size; controls 0 to 2 turn Earth's axes into the piece's own. exp instead of atan: some phone chips are imprecise there (MapLibre).
vec3 earthAxes(TileRecord r, vec2 p) {
    vec2 a = 6.283185307 * (r.scaleCoeffs.xy + p * r.scaleCoeffs.w);
    float t = exp(a.y), c = 2.0 * t / (t * t + 1.0), s = (t * t - 1.0) / (t * t + 1.0), n = inversesqrt(1.0 - 0.00669437999014 * s * s);
    return n * vec3(c * cos(a.x), c * sin(a.x), 0.99330562000986 * s);
}
vec3 onGlobe(TileRecord r, vec3 e) { return r.controls[0].xyz * e.x + r.controls[1].xyz * e.y + r.controls[2].xyz * e.z + r.earthCentreLocal.xyz; }

vec4 bernstein(float t) {
    float s = 1.0 - t;
    return vec4(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}

// iOS FlyoverNight::flyoverNight_vertex: clamp(dot(place, -5 * sun), 0, 1) * strength, so dusk reaches a fifth of the radius past the edge.
float nightAt(vec3 place) { return clamp(-5.0 * dot(normalize(place), pc.sun.xyz), 0.0, 1.0) * pc.sun.w; }

// iOS Flyover::flyover_vertex with createAtmosphereLookupTexture 0x1b71ca5f4: the square of the distance beyond the camera's height, 1 at the horizon.
float hazeAt(TileRecord r, vec3 place) {
    float far = clamp(length(place * r.boundsScale.w - vec3(r.controls[0].w, r.controls[1].w, r.controls[2].w)) - r.controls[3].w, 0.0, 1.0);
    return far * far;
}

// Bilinear like iOS md::ElevationRaster (whole samples 0 .. size - 1 across the tile).
float metresAt(vec2 at) {
    ivec2 size = textureSize(heights, 0);
    vec2 p = clamp(at, 0.0, 1.0) * vec2(size - 1);
    ivec2 i = min(ivec2(p), size - 2);
    vec2 f = p - vec2(i);
    return mix(mix(texelFetch(heights, i, 0).r, texelFetch(heights, i + ivec2(1, 0), 0).r, f.x),
               mix(texelFetch(heights, i + ivec2(0, 1), 0).r, texelFetch(heights, i + ivec2(1, 1), 0).r, f.x), f.y);
}

void main() {
    night = 0.0;
    haze = 0.0;
    twice = 0.0;
    uv = pc.crop.xy + vec2(position.x, 1.0 - position.y) * pc.crop.zw;
    vec4 clip;
    if (pc.view.y > 1.5) {
        // Pole photo (style 91), iOS DaVinci::globe_texture_vertex: st in the cube face -> quadratic UV -> point on the unit globe;
        // the record is the ellipsoid's box. The picture's rows run along +t (checked against style 7 in the ring both cover,
        // 2026-12-25: correlation 0.87 north; every flipped or turned reading is below 0.41).
        vec2 st = position.xy * pc.transform.xy + pc.transform.zw - 0.5;
        vec2 q = 4.0 / 3.0 * st * (abs(st) + 1.0);
        vec3 P = normalize(pc.view.y < 3.0 ? vec3(-q.x, -q.y, 1.0) : vec3(q.y, q.x, -1.0));
        uv = position.xy;
        clip = records[int(pc.view.x)].mvp * vec4(P, 1.0);
        vec3 place = P * records[int(pc.view.x)].boundsScale.xyz;
        if (pc.sun.w > 0.0) night = nightAt(place);
        haze = hazeAt(records[int(pc.view.x)], place);
        twice = records[int(pc.view.x)].scaleCoeffs.z;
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
        if (r.scaleCoeffs.w > 0.0) P = onGlobe(r, earthAxes(r, position.xy));
        clip = r.mvp * vec4(P, 1.0);
        vec3 place = (P - r.earthCentreLocal.xyz) * r.boundsScale.xyz;
        if (pc.sun.w > 0.0) night = nightAt(place);
        if (pc.relief.w > 0.0) {   // mountains: up along the ellipsoid's own vertical, and real depth so that they hide each other
            if (pc.relief.x > 0.0) {
                vec3 up = normalize(place + 0.00673949674228 * dot(place, pc.sun.xyz) * pc.sun.xyz);
                float h = (metresAt(pc.area.xy + vec2(position.x, 1.0 - position.y) * pc.area.z) - pc.relief.y) * pc.relief.x - position.z * pc.area.w;
                clip += r.mvp * vec4(up * h * pc.relief.z / r.boundsScale.xyz, 0.0);
                place += up * h * pc.relief.z;
            }
            clip.z = clip.w - pc.relief.w;
        } else clip.z = clip.w - dot(horizon, clip);
        haze = hazeAt(r, place);
        twice = r.scaleCoeffs.z;
    } else {
        vec2 p = position.xy * pc.transform.xy + pc.transform.zw;
        p.y *= pc.view.z;
        clip = vec4(p, 0.0, 1.0);
    }
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
