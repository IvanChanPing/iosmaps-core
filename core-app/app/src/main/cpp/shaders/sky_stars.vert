#version 450
// sky_stars.vert — the stars behind the globe (S2) = iOS GlobeStars::stars_vertex (VectorKit 24B156 default.metallib,
// IR tmp/vk-metal-globe/GlobeStars__stars_vertex.ll read 2026-12-17): the star direction is turned by the view
// ROTATION only (modelview columns 0-2; the translation column is never read), the projection is applied as if w = 1,
// x/y are divided by w in the shader (no clipping; stars behind the camera mirror onto the screen, as on iOS), z is
// forced to 0.99999982, point size = contentScale, alpha = fadein * star weight (w of the vertex, 0..2).
// mvp = projection * view rotation (globe.cpp globe::sky). OURS: surface pre-rotation as map_globe.vert.
layout(location = 0) in vec4 star;   // xyz on a 1e7 m sphere (ECEF directions), w = magnitude weight
layout(push_constant) uniform Push {
    mat4 mvp;
    vec4 rotation;
    vec4 params;   // x = fadein, y = point size in pixels
} pc;
layout(location = 0) out float alpha;

void main() {
    vec4 clip = pc.mvp * vec4(star.xyz, 1.0);
    vec2 ndc = clip.xy / clip.w;
    gl_Position = vec4(pc.rotation.x * ndc.x + pc.rotation.y * ndc.y, pc.rotation.z * ndc.x + pc.rotation.w * ndc.y,
                       0.99999982, 1.0);
    gl_PointSize = pc.params.y;
    alpha = pc.params.x * star.w;
}
