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
    vec4 scaleCoeffs;         // earthAxes below (w = 0: use the patch); Apple's mercatorScaleCoeffs are not needed here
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
#ifdef SHADE   // second build of this file: the areas of the hiking map, shaded by the mountains (map.frag)
layout(location = 3) out vec2 shadeAt;
#endif
// Street areas in the 3D view (street_light.hpp): Apple multiplies the linear colour with the light of the side; height.y holds light - 1.
vec3 tinted(vec3 c, float light) {
    if (light == 1.0) return c;
    vec3 l = mix(c * 0.07739938, pow(c * 0.947867334 + 0.0521327034, vec3(2.4)), greaterThanEqual(c, vec3(0.040449936)));
    l = clamp(l * light, 0.0, 1.0);
    return mix(12.92 * l, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308)));
}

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
// A flat building's corner: own colour and material slot in the two direction numbers (building_look.hpp packOwn); a roof seen from above, light 1.02.
vec3 roofColour() {
    ivec2 n = ivec2(round(normal * 32767.0));
    int slot = (n.y >> 8) & 255;
    return buildingColour(vec3(n.x & 255, (n.x >> 8) & 255, n.y & 255) / 255.0, slot == 0 ? pc.color.rgb : slot == 1 ? pc.lift.xyz : pc.stripe.xyz, 1.02).rgb;
}
invariant gl_Position;   // a fading street is drawn twice, heights then colour: both must agree to the last bit
void main() {
    bool building = pc.extra.y < 0.0;   // flat buildings in their own colours; they have no heights and no width
    vec2 high = building ? vec2(0.0) : height;
    tint = building ? roofColour() : tinted(pc.color.rgb, 1.0 + pc.line.y * height.y);
    // Lane lines (extra.z != 0): height.y = side * (1 + distance * 32766) / 32767, distance 0..1 of the line's Apple mesh (mesh.cpp pushAlong).
    stripePhase = pc.extra.z != 0.0 ? (abs(height.y) * 32767.0 - 1.0) / 32766.0 * pc.extra.z + pc.stripe.z : dot(position, pc.stripe.xy) + pc.stripe.z;
    TileRecord r = records[int(pc.view.x)];
#ifdef SHADE
    shadeAt = position * pc.stripe.xy + pc.stripe.zw;
#endif
    // Tile-local position (north-positive), widened in tile space first (ribbon_vertex order). Normals are stored at half
    // length (mesh.hpp miter <= 2), hence * 2 as in map.vert.
    vec2 p = position * pc.transform.xy + pc.transform.zw + normal * 2.0 * (pc.line.z + high.y * pc.extra.y + sign(high.y) * pc.extra.w);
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
    if (r.scaleCoeffs.w > 0.0) P = onGlobe(r, earthAxes(r, p));
    // iOS terrain-on street ground (DaVinci ground_base_vertex, z = localZ * T * G * W) under the perspective camera:
    // raised along the tile's geodetic up, the same direction solid_globe.vert raises walls (owner 2026-12-21 3D button).
    vec4 clip = r.mvp * vec4(P, 1.0), raised = clip + (building ? vec4(0.0) : pc.lift * high.x);
    vec4 tested = raised + (building ? vec4(0.0) : pc.lift * pc.line.x);   // a little higher for the height test alone (DrawBatch::rise)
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
