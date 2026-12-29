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
    vec4 line;        // x = normal z weight w (item 5b L2), y = 1 preserve height (FC9), w = opacity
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
layout(location = 3) in vec2 normalPacked; // half2 packed smooth-group terrain normal (ground.hpp GroundVertex)
layout(set = 1, binding = 4) uniform samplerCube skyGrey;   // sky20Grey, sampled per vertex (Codex light summary line 13)
layout(location = 0) out vec2 uv;
layout(location = 1) out float waterDepth;
layout(location = 2) out float direct;
layout(location = 3) out vec3 ambient;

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
vec4 bernsteinDerivative(float t) {
    float s = 1.0 - t;
    return vec4(-3.0 * s * s, 3.0 * s * s - 6.0 * t * s, 6.0 * t * s - 3.0 * t * t, 3.0 * t * t);
}


// Day lighting (item 5b; L1 flat + L2 terrain normals), DaVinci::ground_base_vertex per Codex light summary lines 6-13
// (VectorKit 24B156): Nd = the decoded half2 normal (q = p * 3.5546875 - 1.77734375, k = 2 / (1 + q.q), Nd = (q k, k - 1));
// Nlocal = preserveHeight ? normalize(Nd) : normalize(Nd * (1, 1, w)), w = 1 / max(0.01, e (1 + (g - 1) f)) from the push;
// bent frame U = normalize((B - earthCentreLocal) * boundsScale), T = normalize(normalize(dB/dx) * boundsScale),
// Nlit = normalize(T Nl.x + U Nl.z + cross(U, T) Nl.y); D = half(219/255 -> linear 0.70849609375) * saturate(dot(L, Nlit)) with L
// the tile-frame light rounded to half; I = half(204/255 -> linear 0.60400390625) * sky20Grey(lookup), lookup = the UNBENT
// Nlocal turned by the 240 deg sun azimuth, (c, s) = half(cos 240, sin 240).
vec3 terrainNormal() {
    vec2 q = normalPacked * 3.5546875 - 1.77734375;
    float k = 2.0 / (1.0 + dot(q, q));
    vec3 nd = vec3(q * k, k - 1.0);
    return pc.line.y > 0.5 ? normalize(nd) : normalize(nd * vec3(1.0, 1.0, pc.line.x));
}
float dayDirect(TileRecord r, vec3 P, vec3 tx, vec3 nl) {
    vec3 u = normalize((P - r.earthCentreLocal.xyz) * r.boundsScale.xyz);
    vec3 t = normalize(normalize(tx) * r.boundsScale.xyz);
    vec3 n = normalize(t * nl.x + u * nl.z + cross(u, t) * nl.y);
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
    vec4 bu = bernstein(p.x), bv = bernstein(v), du = bernsteinDerivative(p.x);
    vec3 P = vec3(0.0), Tx = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        vec3 row = bv.x * r.controls[4 * i].xyz + bv.y * r.controls[4 * i + 1].xyz +
                   bv.z * r.controls[4 * i + 2].xyz + bv.w * r.controls[4 * i + 3].xyz;
        P += bu[i] * row;
        Tx += du[i] * row;
    }
    if (r.scaleCoeffs.w > 0.0) {
        vec3 e = earthAxes(r, p);
        P = onGlobe(r, e);
        Tx = r.controls[1].xyz * e.x - r.controls[0].xyz * e.y;   // east
    }
    vec3 nl = terrainNormal();
    direct = dayDirect(r, P, Tx, nl);
    const vec2 cs = vec2(-0.5, -0.8662109375);   // half(cos 240 deg), half(sin 240 deg)
    ambient = 0.60400390625 * textureLod(skyGrey, vec3(cs.x * nl.x - cs.y * nl.y, cs.y * nl.x + cs.x * nl.y, nl.z), 0.0).rgb;
    vec4 clip = r.mvp * vec4(P, 1.0);
    clip.z = clip.w - dot(horizon, clip);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
