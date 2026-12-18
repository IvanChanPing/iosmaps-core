#version 450
// ground.vert — globe ground (item 5, owner "do al", 2026-12-17): the iOS DaVinci ground meshes of style-58 tiles bent onto
// the WGS84 globe with exactly the map_globe.vert patch maths (same record buffer, set 0), carrying the tile-local texture
// coordinate (x, 1 - y) and the interpolated linear water depth to ground.frag.
// APPLE: DaVinci::ground_base_vertex (metallib IR, Codex ground answer s.4 item 1): textureCoord = (x, 1 - y) for the
// material raster; the float buffer "elevations" feeds the interpolated waterDepth varying (IR 908-919, 1312).
// Vertex = ground.hpp GroundVertex: SNORM x, y in the tile's quant box (push transform), half-float depth metres.
// Verification: Actions shader compile; host maths = map_globe.vert; on-device colours UNVERIFIED.
layout(push_constant) uniform Push {
    vec4 transform;   // tile = q * xy + zw (quant box)
    vec4 rotation;    // 2x2 Android surface pre-rotation applied to clip.xy
    vec4 color;       // ground.frag: x = climate on (1/0), y = ramp log2 low, z = ramp log2 high, w = ramp on (1/0)
    vec4 line;        // w = opacity
    vec4 stripe;      // xyz = day light in this tile's frame (globe::lightInTile)
    vec4 view;        // x = record index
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
layout(location = 1) in vec2 depthPair;   // x = depth metres (half float), y = 0
layout(location = 0) out vec2 uv;
layout(location = 1) out float waterDepth;
layout(location = 2) out float direct;

vec4 bernstein(float t) {
    float s = 1.0 - t;
    return vec4(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}


// Day lighting (item 5b, slice L1: flat normals): DaVinci::ground_base_vertex direct term D = half(219/255 -> linear 0.70849609375)
// * saturate(dot(L, N)) with N the radial direction (pos - earthCentreLocal) * boundsScale (Codex light answers, 0x1b6fd9568,
// 0x1b7512dd0) and L = the light in this tile's frame, rounded to half and renormalised (0x1b7512dd0-f40). OURS: terrain
// per-vertex normals (smooth groups) not yet ported (slice L2), so every vertex lights as flat ground.
float dayDirect(TileRecord r, vec3 P) {
    vec3 n = normalize((P - r.earthCentreLocal.xyz) * r.boundsScale.xyz);
    vec3 l = pc.stripe.xyz;
    l = normalize(vec3(unpackHalf2x16(packHalf2x16(l.xy)), unpackHalf2x16(packHalf2x16(vec2(l.z, 0.0))).x));
    return 0.70849609375 * clamp(dot(l, n), 0.0, 1.0);
}

void main() {
    TileRecord r = records[int(pc.view.x)];
    vec2 p = position * pc.transform.xy + pc.transform.zw;
    uv = vec2(p.x, 1.0 - p.y);
    waterDepth = depthPair.x;
    float v = dot(r.latCoeffs, vec4(1.0, p.y, p.y * p.y, p.y * p.y * p.y));
    vec4 bu = bernstein(p.x), bv = bernstein(v);
    vec3 P = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        vec3 row = bv.x * r.controls[4 * i].xyz + bv.y * r.controls[4 * i + 1].xyz +
                   bv.z * r.controls[4 * i + 2].xyz + bv.w * r.controls[4 * i + 3].xyz;
        P += bu[i] * row;
    }
    direct = dayDirect(r, P);
    vec4 clip = r.mvp * vec4(P, 1.0);
    clip.z = clip.w - dot(horizon, clip);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
