#version 450
// sky_stars.frag — iOS GlobeStars::stars_fragment: white with the vertex alpha, blended over the atmosphere ring.
layout(location = 0) in float alpha;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(1.0, 1.0, 1.0, alpha);
}
