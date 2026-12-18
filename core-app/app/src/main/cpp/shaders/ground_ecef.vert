#version 450
// ground_ecef.vert — style-79 polar cap ground (item 5c, Claude 2026-12-17): the iOS DaVinci cap meshes are ECEF metres
// (dv3d coordinate mode 1), so no Mercator bending: the vertex is the SNORM position in its tile's ECEF box and the record's
// MVP (globe::boxRecord = viewProj * Translate(box centre) * Scale(half extents), double on the CPU) takes it to clip.
// APPLE (Codex summary line 32, INFERRED there): project 79 directly with viewProj, the 58 horizon clip and surface rotation,
// no bending. The raster texture coordinate (cube-face mapping, ground.cpp buildPoleTile) and the linear water depth feed
// the unchanged ground.frag. Verification: Actions shader compile; real cells host-checked (tmp/poles/pole_probe).
layout(push_constant) uniform Push {
    vec4 transform;   // unused for caps
    vec4 rotation;    // 2x2 Android surface pre-rotation applied to clip.xy
    vec4 color;       // ground.frag: x = climate on (0 here), y = ramp log2 low, z = ramp log2 high, w = ramp on
    vec4 line;        // w = opacity
    vec4 stripe;      // xyz = day light in ECEF (the box axes)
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
layout(location = 0) in vec4 position;    // SNORM x, y, z in the box (w unused)
layout(location = 1) in vec2 texcoord;    // UNORM raster coordinate
layout(location = 2) in vec2 depthPair;   // x = depth metres (half float), y = 0
layout(location = 0) out vec2 uv;
layout(location = 1) out float waterDepth;
layout(location = 2) out float direct;
layout(location = 3) out vec3 ambient;   // style 79 always looks up +Z (Codex light summary line 13)
layout(set = 1, binding = 4) uniform samplerCube skyGrey;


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
    uv = texcoord;
    waterDepth = depthPair.x;
    direct = dayDirect(r, position.xyz);
    ambient = 0.60400390625 * textureLod(skyGrey, vec3(0.0, 0.0, 1.0), 0.0).rgb;   // boxRecord: (pos - (-c/h)) * h = ECEF position -> radial normal
    vec4 clip = r.mvp * vec4(position.xyz, 1.0);
    clip.z = clip.w - dot(horizon, clip);
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
