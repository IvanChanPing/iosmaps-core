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
// Street areas in the 3D view (street_light.hpp): Apple multiplies the linear colour with the light of the side; height.y holds light - 1.
vec3 tinted(vec3 c, float light) {
    if (light == 1.0) return c;
    vec3 l = mix(c * 0.07739938, pow(c * 0.947867334 + 0.0521327034, vec3(2.4)), greaterThanEqual(c, vec3(0.040449936)));
    l = clamp(l * light, 0.0, 1.0);
    return mix(12.92 * l, 1.055 * pow(l, vec3(1.0 / 2.4)) - 0.055, greaterThan(l, vec3(0.0031308)));
}
void main() {
    tint = tinted(pc.color.rgb, 1.0 + pc.extra.x * height.y);
    regionUV = vec2(0.5); // Flat coverage is already clipped by the physical scissor.
    // Purpose: retain the source stripe phase across zoom/fallback with no extra vertex attributes.
    // Invocation: style-58 crosswalk batch; contract: affine interpolation, zero enable for other batches.
    // Verification: shared MapFlatLayers/path.frag formula and Actions detail screenshots.
    // Lane lines (extra.z != 0): height.y = side * (1 + distance * 32766) / 32767, distance 0..1 of the line's Apple mesh (mesh.cpp pushAlong).
    stripePhase = pc.extra.z != 0.0 ? (abs(height.y) * 32767.0 - 1.0) / 32766.0 * pc.extra.z + pc.stripe.z : dot(position, pc.stripe.xy) + pc.stripe.z;
    vec2 p = position * pc.transform.xy + pc.transform.zw;
    // Tile y is up, clip y is down: a tile-space normal points (n.x, -n.y) on screen. Build-once mesh (mesh.hpp): position
    // and normal arrive as 16-bit normalized integers; the position's per-tile scale is folded into pc.transform, and the
    // normal is the miter direction stored at half length (miter <= 2), hence * 2.
    p += vec2(normal.x, -normal.y) * 2.0 * (pc.line.z + height.y * pc.extra.y + sign(height.y) * pc.extra.w) * pc.line.xy;
    const float groundY = p.y;   // before the oblique squash, as solid.vert's depth uses it
    p.y *= pc.view.x;
    // iOS terrain-on street ground (DaVinci ground_base_vertex, preserveHeight 0: z = localZ * T * G * W): lifted like
    // solid.vert, view.z = heightMetres * G * logical pixels per metre for street-detail tiles, 0 for every other draw.
    const float liftPx = height.x * pc.view.z;
    p.y -= liftPx * pc.line.y * pc.view.y;
    // Terrain-on step 4: the raised street ground writes depth (groundDepthPipe_) with solid.vert's view distance, so 3D
    // buildings behind decks are hidden like iOS's depth-tested ground. view.w = 1/depth range there, 0 for every other draw
    // (depth 0 as before; those pipelines have no depth test).
    const float depth = pc.view.w > 0.0 ? 0.5 + (-groundY / pc.line.y * pc.view.y - (liftPx + pc.lift.x) * pc.view.x) * pc.view.w : 0.0;
    gl_Position = vec4(pc.rotation.x * p.x + pc.rotation.y * p.y, pc.rotation.z * p.x + pc.rotation.w * p.y, depth, 1.0);
}
