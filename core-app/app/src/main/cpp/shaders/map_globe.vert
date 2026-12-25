#version 450
// map_globe.vert — the zoomed-out globe ("Mak it zoom out to the glob", owner 2026-12-16): the same tile meshes as map.vert,
// bent onto the WGS84 globe exactly the way iOS VectorKit 24B156 does it in its ordinary map shaders.
// Source (metallib IR, GLOBE_SPEC.md 18:10 + Codex 20:01): DaVinci::ground_base_vertex / ribbon_vertex with Tile::splineEnabled:
//   v = dot(mercatorToLatCoeffs, (1, y, y^2, y^3)); u = x; P = sum_i Bu[i] * sum_j Bv[j] * splinePoints[4i+j] (cubic Bernstein);
//   clip = Tile::View.modelViewProjectionMatrix * P. Roads are widened in tile space BEFORE the patch (ribbon_vertex order).
// Per-tile data (CPU, globe.cpp tileRecord = getGlobeTransformConstantData + viewProj * tile frame) lives in one storage buffer,
// one record per drawn tile; the push block keeps map.vert's layout so map.frag is shared unchanged.
// OURS (labelled): line half width arrives already converted to tile units for this tile (pc.line.z); iOS gets its
// width from RibbonStyle.widthMultiplier * halfWidthIncrease — the matching width source is not traced yet.
// Verification: Actions shader compile + globe_check (same maths on the host) + emulator screenshots of the globe.
layout(push_constant) uniform Push {
    vec4 transform;   // globe mode: xy = mesh quantisation scale, zw = offset (tile = q * xy + zw, tile units 0..1, y up = north)
    vec4 rotation;    // 2x2 Android surface pre-rotation applied to clip.xy
    vec4 color;       // fragment colour (map.frag)
    vec4 line;        // x = DrawBatch::rise / heightMetres; y = how far the street areas are lit (map.vert extra.x); z = half line width in TILE units (0 for fills); w = family opacity (map.frag)
    vec4 stripe;      // crosswalk stripe mapping (map.frag), same as map.vert
    vec4 view;        // x = record index, yz = child column/row, w = child scale (0 for a whole tile)
    vec4 lift;        // terrain-on (3D-button view): clip offset per unit of height.x = upClip * heightMetres * G; 0 = flat
    vec4 extra;       // x = 1: write real perspective depth (globeGroundDepthPipe_), 2: stay flat, the height sets the depth only, 0: the horizon z below; y = tile units per unit of height.y (map.vert)
} pc;
struct TileRecord {
    mat4 mvp;                 // Tile::View.modelViewProjectionMatrix: normalized tile frame -> Vulkan clip
    vec4 latCoeffs;           // Tile::Transform.mercatorToLatCoeffs (0, b, c, 1-b-c)
    vec4 scaleCoeffs;         // Tile::Transform.mercatorScaleCoeffs (xyz)
    vec4 controls[16];        // Tile::Transform.splinePoints (xyz, w = 1)
    vec4 earthCentreLocal;    // Tile::Transform.earthCenterLocal
    vec4 boundsScale;         // Tile::Transform.boundsScale
};
// horizon: scaled horizon plane of the WGS84 ellipsoid in clip space (vk_renderer.cpp globeHorizon). OURS (iOS's own way of
// hiding the far side is not traced): dot(horizon, clip) < 0 behind the horizon; z is replaced by w - dot(horizon, clip),
// so the far side lands beyond the far plane and is clipped exactly at the horizon (linear in clip space). These pipelines
// do no depth test (only the 3D solid pipeline does), so z carries nothing else.
layout(std430, set = 0, binding = 0) readonly buffer Records { vec4 horizon; TileRecord records[]; };
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 normal;
layout(location = 2) in vec2 height;   // binding 1: x = street-ground metres / heightMetres (SNORM), as map.vert
layout(location = 0) out float stripePhase;
layout(location = 1) out vec2 regionUV;
layout(location = 2) out vec3 tint;
// Street areas in the 3D view (street_light.hpp): Apple multiplies the linear colour with the light of the side; height.y holds light - 1.
vec3 tinted(vec3 c, float light) {
    if (light == 1.0) return c;
    vec3 l = mix(c * 0.07739938, pow(c * 0.947867334 + 0.0521327034, vec3(2.4)), greaterThanEqual(c, vec3(0.040449936)));
    l = clamp(l * light, 0.0, 1.0);
    return mix(12.92 * l, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308)));
}

vec4 bernstein(float t) {
    float s = 1.0 - t;
    return vec4(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}

void main() {
    tint = tinted(pc.color.rgb, 1.0 + pc.line.y * height.y);
    // Lane lines (extra.z != 0): height.y = side * (1 + distance * 32766) / 32767, distance 0..1 of the line's Apple mesh (mesh.cpp pushAlong).
    stripePhase = pc.extra.z != 0.0 ? (abs(height.y) * 32767.0 - 1.0) / 32766.0 * pc.extra.z + pc.stripe.z : dot(position, pc.stripe.xy) + pc.stripe.z;
    TileRecord r = records[int(pc.view.x)];
    // Tile-local position (north-positive), widened in tile space first (ribbon_vertex order). Normals are stored at half
    // length (mesh.hpp miter <= 2), hence * 2 as in map.vert.
    vec2 p = position * pc.transform.xy + pc.transform.zw + normal * 2.0 * (pc.line.z + height.y * pc.extra.y + sign(height.y) * pc.extra.w);
    // Clip the widened road and its mask to the same coverage region after interpolation.
    regionUV = pc.view.w == 0.0 ? vec2(0.5) : vec2(p.x, 1.0 - p.y) * pc.view.w - pc.view.yz;
    float y = p.y;
    float v = dot(r.latCoeffs, vec4(1.0, y, y * y, y * y * y));
    vec4 bu = bernstein(p.x), bv = bernstein(v);
    vec3 P = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        vec3 row = bv.x * r.controls[4 * i].xyz + bv.y * r.controls[4 * i + 1].xyz +
                   bv.z * r.controls[4 * i + 2].xyz + bv.w * r.controls[4 * i + 3].xyz;
        P += bu[i] * row;
    }
    // iOS terrain-on street ground (DaVinci ground_base_vertex, z = localZ * T * G * W) under the perspective camera:
    // raised along the tile's geodetic up, the same direction solid_globe.vert raises walls (owner 2026-12-21 3D button).
    vec4 clip = r.mvp * vec4(P, 1.0), raised = clip + pc.lift * height.x;
    vec4 tested = raised + pc.lift * pc.line.x;   // a little higher for the height test alone (DrawBatch::rise)
    // The depth-writing raised ground keeps real perspective z so solid_globe buildings compare against it (step 4).
    // Flat map: the point stays where it is and takes the depth of its real height, so the higher of two roads is on top.
    if (pc.extra.x > 1.5) clip.z = tested.z / tested.w * clip.w;
    else {
        clip = raised;
        if (pc.extra.x < 0.5) clip.z = clip.w - dot(horizon, clip);
        else clip.z = tested.z / tested.w * clip.w;
    }
    gl_Position = vec4(pc.rotation.x * clip.x + pc.rotation.y * clip.y, pc.rotation.z * clip.x + pc.rotation.w * clip.y, clip.z, clip.w);
}
