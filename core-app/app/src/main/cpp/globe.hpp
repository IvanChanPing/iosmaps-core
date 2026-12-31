#pragma once
// Purpose: VectorKit 24B156 north-up type-2 globe maths for iOS Maps Core S1.
// Invocation: make one View per camera snapshot, select selector tiles, then make a
// TileRecord for each actual draw key. See GLOBE_SPEC.md 17:19, 17:26 and 17:56.
// Contract: radians, WGS84 metres, XYZ keys and world y DOWN, tile-local v NORTH.
// Matrices are column-major. OURS: centred Vulkan viewport, y down, depth [0,1].
// Verification: core-app/hostcheck/globe_check.cpp checks shader precision,
// selection and the stop rim. It reports geodetic and flat-camera differences.
#include "camera.hpp"
#include <cstddef>
#include <functional>
#include <vector>

namespace iosmaps::core::globe {
struct View {
    double viewProj[16]{};
    double eye[3]{}, target[3]{};
    double distanceM = 0, centreZoomIos = 0;
    double planes[6][4]{}; // inward unit normals, n dot world + w >= 0
    // viewProj = proj * view (both column-major). view: ECEF metres -> camera space (x east, y north, z towards the
    // camera); proj: Vulkan clip. Kept apart for the sky (S2), which, like iOS, uses only parts of the view matrix.
    double view[16]{}, proj[16]{};
    float widthPx = 0, heightPx = 0;
    // OURS: retain the point-to-pixel ratio for the 256-point selector.
    float density = 1;
};

// marks.vert uses these camera rays in scaled WGS84 space. Check the nearest hit against groundRay in globe_check.
struct GroundDepth {
    float eye[4]{}; // xyz in ellipsoid radii, w = squared length minus one, computed before float conversion
    float dx[4]{}, dy[4]{}, forward[4]{}; // xyz ray basis, dx.w and dy.w map reciprocal distance to Vulkan depth
};
GroundDepth groundDepth(const View&, float liftPx);

// Purpose: the globe sky (S2) = iOS md::GlobeSkyRenderLayer::layout (VectorKit 24B156 0x1b651acc0), distilled in
// tmp/globe-c/SKY_LAYOUT_DISTILLED.md: the atmosphere disk (GlobeAtmosphere) and the stars (GlobeStars).
// Contract: h = max(100, |eye| - b); above A = 150 km ("outside") the disk is drawn with k = clamp((h - A)/A, 0, 1),
// colour midpoint 1 - 0.5k, outer radius lerp(R0, A + b, k), stars with fade k. Below A ("inside") iOS draws a sky band
// only when the horizon is on screen (needs pitch, not in this app) and stars only below zoom 4: neither is drawn here.
// atmosphereMvp = proj * Translate(view origin) * Rotate(forward -> Earth centre) (iOS earthCoronaModelview);
// starsMvp = proj * view rotation only (the GlobeStars vertex shader drops the translation column, IR read 2026-12-17).
struct Sky {
    bool atmosphere = false, stars = false;
    float atmosphereMvp[16]{}, starsMvp[16]{};
    float outerRadius = 0, horizonDistance = 1, innerRadius = 6356752.5f, colorMidPoint = 1, starFade = 0;
    float ringFromWorld[9]{};   // rows: turns an Earth direction into the camera's (x right, y up), which iOS holds against the ring's points
};
Sky sky(const View&);
// Light of the atmosphere ring (iOS LightingLogic::writeLogicContext 0x1b6fd8658 + globe_atmosphere_fragment, read 2026-12-30).
// Regular map (sun = nullptr): the fixed dayLight, night 0. Satellite: the real sun, night = satellite_night_strength; BaseHybridMapEngineMode
// 0x1b6debe80 / 0x1b6a926e4 switches between the two. Ring colour (linear) *= mix(1, li, night) * (base + gain * li), li = sky_atmo.vert.
// iosZoom = View::centreZoomIos; cx, cy = world centre; x, y = the light in the plane of the ring.
struct RingLight { float x = 0, y = 0, base = 1, gain = 0; };
RingLight ringLight(const Sky&, double cx, double cy, double iosZoom, double night, const double* sun);
// GlobeStars vertices from VectorKit's sky/stars.bin (N x {angle A, angle B, magnitude} float32, radians): xyz on a
// 1e7 m sphere = 1e7 (cos B cos A, cos B sin A, sin B), w = (magLast - mag) * 2 / (magLast - magFirst) (loadStarsModel
// 0x1b7193f28). Returns 4 floats per star; empty for a malformed file.
std::vector<float> starVertices(const unsigned char* data, std::size_t size);

// bearing = heading of the screen top, radians clockwise from north; pitch = tilt from straight down, radians (items 11/12,
// owner 2026-12-17 "two fingr til an chang direc"). iOS VKMapGestureCameraController updatePitch/updateRotate (24B156
// 0x1b7003354 / 0x1b70030fc) turn the camera about the ground focus point (here the screen-centre target) at a fixed
// distance; zero/zero is the original north-up camera exactly.
View makeView(double cx, double cy, double ourZoom, float widthPx, float heightPx, float density,
              double bearing = 0, double pitch = 0);
// Screen pixel (y down) -> the WGS84 ground point under it: ECEF metres, or world x/y (Mercator 0..1, y down, x wrapped).
// False when the ray misses the ellipsoid (sky above a tilted horizon) or the view is empty. Used for touches under a
// tilted/rotated camera (Camera::touch) and the horizon-plane scale (vk_renderer globeHorizon).
// metres: height of the ground that is meant (raised streets of the 3D view), 0 = the plain globe.
bool groundRay(const View&, float px, float py, double ecefOut[3], double metres = 0);
bool groundPoint(const View&, float px, float py, double& worldX, double& worldY, double metres = 0);
// The app zoom expressed as the iOS camera zoom (screen width normalised to 256-point tiles, same as centreZoomIos).
double iosZoom(double ourZoom, float widthPx, float density);
// iOS pitch limit for a zoom, radians (VectorKit 24B156 pitchForZ max table, JOURNAL 23:45Z, floor of the iOS zoom):
// z<3 0; 3-14 35 deg; 15 60; 16-17 70; 18+ 75.
double maxPitch(double iosZoomValue);
// Standard World minimum converted back to the app's 256-point zoom.
double minOurZoom(float widthPx, float density);
bool splined(const View&);
// Globe pan (owner 2026-12-17 "Stil zo in when I pan"): makeView's distance is 2^-zoom / (2 tx groundScale(cy)), so Camera keeps
// it fixed during a globe pan by adding log2(groundScale(old)/groundScale(new)) to the zoom (MapLibre getZoomAdjustment).
// groundScale = Mercator units per metre at the centre row cy (same geodetic scale() makeView uses).
double groundScale(double cy);
// App zoom whose camera (makeView) is this many metres from its target at latitude latDeg: makeView's distance solved for the zoom.
double zoomForDistance(double latDeg, double distanceM, float widthPx, float heightPx, float density);
// Highest app zoom that still draws the globe (splined(): iOS centre zoom <= 13).
double globeMaxOurZoom(float widthPx, float density);

// OURS: map_globe.vert uses the MVP and the first 320 bytes of Tile::Transform.
// The unused height fields of the 368-byte Metal buffer are absent here.
constexpr int kExactLevels = 4;   // OURS: pieces up to this level are placed exactly instead of with Apple's bent patch (29 pixels off on level 1)
bool setExactPieces(bool on);     // setting "New land position" (owner 2026-12-25): off = Apple's bent patch on every level, as before. Returns the old value.
struct alignas(16) TileRecord {
    float mvp[16];
    float latCoeffs[4];
    float scaleCoeffs[4];  // z = haze counts twice (sat.vert)
    float controls[16][4]; // 4 * east index + north index; up to kExactLevels: 0..2 = Earth's axes in the piece's own. w of 0..3 and boundsScale[3] = haze (sat.vert)
    float earthCentreLocal[4];
    float boundsScale[4];
};
static_assert(alignof(TileRecord) == 16 && sizeof(TileRecord) == 384);
static_assert(offsetof(TileRecord, latCoeffs) == 64 && offsetof(TileRecord, scaleCoeffs) == 80);
static_assert(offsetof(TileRecord, controls) == 96 && offsetof(TileRecord, earthCentreLocal) == 352);
static_assert(offsetof(TileRecord, boundsScale) == 368);

TileRecord tileRecord(const TileKey&, const View&);
// Clip-space offset of one metre along the tile's geodetic up (the tile frame's third axis, tileRecord's frame), i.e.
// viewProj * (up, 0) in double: solid_globe.vert lifts building vertices by it (items 11-13).
void upClip(const TileKey&, const View&, double out[4]);
// Record for an ECEF box tile (style-79 caps, ground_ecef.vert): mvp = viewProj * Translate(centre) * Scale(half), doubles
// inside; the bending fields stay zero.
TileRecord boxRecord(const double centre[3], const double half[3], const View&);
// Globe ground day light (item 5b): Daytime Explore azimuth 240 deg, altitude 65 deg (VectorKit 24B156 0x1b6fd7650 /
// 0x1b6fd923c): ENU L = (-0.36599815, -0.21130913, 0.90630779) at the camera centre snapped to its z11 Mercator cell centre
// (0x1b6fd802c / 0x1b6fd81d4), rotated into ECEF with that point's east / north / geodetic-up basis. cx, cy = world centre.
void dayLight(double cx, double cy, double out[3]);
// The same vector in a style-58 tile's frame axes (tileRecord's frame: east, north, geodetic up at the tile centre).
void lightInTile(const TileKey&, const double lightEcef[3], float out[3]);
// Ordinary traversal, centre first. The renderer owns the 512-unit data-parent rule.
// ground: metres of the raised ground under the middle of the screen, 0 on a flat map.
// bounds: lowest and highest metres of a square when they are known (satellite mountains, sat_heights.hpp).
std::vector<TileKey> selectTiles(const View&, int maxLevel, double ground = 0,
                                 const std::function<void(const TileKey&, double& low, double& high)>& bounds = {});
void ecefFromLatLon(double lat, double lon, double h, double out[3]);
// Pixel coordinates remain available off screen for points in front of the camera.
// OURS: visible includes frustum and ellipsoid occlusion, without label styling.
void project(const View&, double lat, double lon, double h, float& px, float& py, bool& visible);
// Ground polyline in degrees -> clipped pixel pairs, NaN pairs separate visible runs.
std::vector<float> projectLineDegrees(const View&, const double* latLon, std::size_t count, float margin);
// project() plus the point's Vulkan depth (clip z / w): a pin / location dot raised onto the raised ground (height audit).
void project(const View&, double lat, double lon, double h, float& px, float& py, bool& visible, float& depth);
// Same, with each point raised `heightM[i]` metres above WGS84 (null = all 0). `depth` (if not null) gets one Vulkan depth
// (clip z / w) per output pair, NaN on the NaN separators: route lines on the raised roads (owner 2026-12-21 item 22).
std::vector<float> projectLineDegrees(const View&, const double* latLon, const float* heightM, std::size_t count, float margin,
                                      std::vector<float>* depth,
                                      const float* value = nullptr, std::vector<float>* values = nullptr);   // value: one number per point, values: the same per xy pair (cut ends in between)
// Route lines, the car and flat pins lie exactly on ground that writes depth, so rounding and coarse ground would hide parts of them.
// liftDepth: the depth of the same pixel (row py) moved towards the eye by what `metres` of height is worth there, plus what ground
// sloping 12 % does to a mark reaching halfPx from its centre, plus 0.1 % of the distance (coarser ground far away). Buildings and
// tracks further in front than that still hide it. Depth < 0 or NaN is returned unchanged.
float liftDepth(const View&, float py, float depth, double metres, double halfPx);
// Change of depth per pixel down the screen on the level ground through a point at screen row py with this depth (exact: depth is affine
// in screen space on a plane). A wide stroke or a flat image uses it, so its far and near edges lie on the ground too.
float groundDepthSlope(const View&, float py, float depth);
}  // namespace iosmaps::core::globe
