#version 450
// globe_base.vert — one full-screen triangle for the globe ground (F2, GLOBE_SPEC.md "21:40 phone build 2 diagnosis").
// OURS (labelled): iOS paints its styled background under the globe tiles through GridRenderLayer::_layoutGlobe per tile
// mesh (VectorKit 24B156 0x1b6c4928c); this app has no grid mesh yet, so the ground is an exact WGS84 ray hit per pixel.
// Invocation: drawTiles, globe mode only, first draw after the black clear. Contract: no vertex input, push block below.
// Verification: Actions shader compile + globe_check base gate + the phone screenshots at the zoom-out stop.
layout(push_constant) uniform Push {
    mat4 unproject;   // diag(1/a, 1/a, 1/b) * inverse(viewProj): logical clip -> ellipsoid-scaled ECEF
    vec4 eye;         // xyz = camera / (a, a, b); w = tan(85.0511287798 deg) * sqrt(1 - e2) (Mercator edge test)
    vec4 rotation;    // 2x2 Android surface pre-rotation (physical = R * logical), same as map_globe.vert
    vec4 land;        // background colour on the Mercator band
    vec4 cap;         // north polar cap colour
} pc;
layout(location = 0) out vec2 physical;

void main() {
    vec2 p = vec2(gl_VertexIndex == 1 ? 3.0 : -1.0, gl_VertexIndex == 2 ? 3.0 : -1.0);
    physical = p;
    gl_Position = vec4(p, 0.0, 1.0);
}
