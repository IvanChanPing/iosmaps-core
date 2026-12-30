#version 450
// map.vert — iOS Maps Core flat map vertex stage (slice 1). One vertex format for everything: tile-unit position (0..1, y up)
// + unit normal (tile units; zero for fills). Lines are extruded here by halfWidthPx along the normal, in screen pixels.
layout(push_constant) uniform Push {
    vec4 transform;   // xy = scale, zw = offset: logical clip = pos * scale + offset (tile -> clip, y flipped)
    vec4 rotation;    // 2x2 pre-rotation for the surface transform: clip.x = r.x*x + r.y*y, clip.y = r.z*x + r.w*y
    vec4 color;       // fragment colour (also read by map.frag)
    vec4 line;        // xy = 2/logical width, 2/logical height; z = half line width in pixels; w = family opacity
    vec4 stripe;      // source affine crosswalk mapping, transformed to packed position coordinates
    vec4 view;        // cos/sin oblique pitch, solid-only height/depth scale
    vec4 lift;        // x = pixels this batch counts as higher in the height test (DrawBatch::rise); the rest: globe only (map_globe.vert)
    vec4 extra;       // x = how far the street areas are lit (0 = plain colour); y = pixels per unit of height.y (sideways offset of transit lines), 0 for every other draw
} pc;
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 normal;
layout(location = 2) in vec2 height;   // binding 1: x = street-ground metres / heightMetres (SNORM); 0 elsewhere (view.z = 0); y = offset, see extra.y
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
    tint = building ? roofColour() : tinted(pc.color.rgb, 1.0 + pc.extra.x * height.y);
    regionUV = vec2(0.5); // Flat coverage is already clipped by the physical scissor.
    // Purpose: retain the source stripe phase across zoom/fallback with no extra vertex attributes.
    // Invocation: style-58 crosswalk batch; contract: affine interpolation, zero enable for other batches.
    // Verification: shared MapFlatLayers/path.frag formula and Actions detail screenshots.
    // Lane lines (extra.z != 0): height.y = side * (1 + distance * 32766) / 32767, distance 0..1 of the line's Apple mesh (mesh.cpp pushAlong).
    stripePhase = pc.extra.z != 0.0 ? (abs(height.y) * 32767.0 - 1.0) / 32766.0 * pc.extra.z + pc.stripe.z : dot(position, pc.stripe.xy) + pc.stripe.z;
#ifdef SHADE
    shadeAt = position * pc.stripe.xy + pc.stripe.zw;
#endif
    vec2 p = position * pc.transform.xy + pc.transform.zw;
    // Tile y is up, clip y is down: a tile-space normal points (n.x, -n.y) on screen. Build-once mesh (mesh.hpp): position
    // and normal arrive as 16-bit normalized integers; the position's per-tile scale is folded into pc.transform, and the
    // normal is the miter direction stored at half length (miter <= 2), hence * 2.
    p += vec2(normal.x, -normal.y) * 2.0 * (pc.line.z + high.y * pc.extra.y + sign(high.y) * pc.extra.w) * pc.line.xy;
    const float groundY = p.y;   // before the oblique squash, as solid.vert's depth uses it
    p.y *= pc.view.x;
    // iOS terrain-on street ground (DaVinci ground_base_vertex, preserveHeight 0: z = localZ * T * G * W): lifted like
    // solid.vert, view.z = heightMetres * G * logical pixels per metre for street-detail tiles, 0 for every other draw.
    const float liftPx = high.x * pc.view.z;
    p.y -= liftPx * pc.line.y * pc.view.y;
    // Terrain-on step 4: the raised street ground writes depth (groundDepthPipe_) with solid.vert's view distance, so 3D
    // buildings behind decks are hidden like iOS's depth-tested ground. view.w = 1/depth range there, 0 for every other draw
    // (depth 0 as before; those pipelines have no depth test).
    const float depth = pc.view.w > 0.0 ? 0.5 + (-groundY / pc.line.y * pc.view.y - (liftPx + pc.lift.x) * pc.view.x) * pc.view.w : 0.0;
    gl_Position = vec4(pc.rotation.x * p.x + pc.rotation.y * p.y, pc.rotation.z * p.x + pc.rotation.w * p.y, depth, 1.0);
}
