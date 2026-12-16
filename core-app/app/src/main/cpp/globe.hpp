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

namespace iosmaps::core::globe {
struct View {
    double viewProj[16]{};
    double eye[3]{}, target[3]{};
    double distanceM = 0, centreZoomIos = 0;
    double planes[6][4]{}; // inward unit normals, n dot world + w >= 0
    float widthPx = 0, heightPx = 0;
    // OURS: retain the point-to-pixel ratio for the 256-point selector.
    float density = 1;
};

View makeView(double cx, double cy, double ourZoom, float widthPx, float heightPx, float density);
// Standard World minimum converted back to the app's 256-point zoom.
double minOurZoom(float widthPx, float density);
bool splined(const View&);

// OURS: map_globe.vert uses the MVP and the first 320 bytes of Tile::Transform.
// The unused height fields of the 368-byte Metal buffer are absent here.
struct alignas(16) TileRecord {
    float mvp[16];
    float latCoeffs[4];
    float scaleCoeffs[4];
    float controls[16][4]; // 4 * east index + north index
    float earthCentreLocal[4];
    float boundsScale[4];
};
static_assert(alignof(TileRecord) == 16 && sizeof(TileRecord) == 384);
static_assert(offsetof(TileRecord, latCoeffs) == 64 && offsetof(TileRecord, scaleCoeffs) == 80);
static_assert(offsetof(TileRecord, controls) == 96 && offsetof(TileRecord, earthCentreLocal) == 352);
static_assert(offsetof(TileRecord, boundsScale) == 368);

TileRecord tileRecord(const TileKey&, const View&);
// Ordinary traversal, centre first. The renderer owns the 512-unit data-parent rule.
std::vector<TileKey> selectTiles(const View&, int maxLevel);
void ecefFromLatLon(double lat, double lon, double h, double out[3]);
// Pixel coordinates remain available off screen for points in front of the camera.
// OURS: visible includes frustum and ellipsoid occlusion, without label styling.
void project(const View&, double lat, double lon, double h, float& px, float& py, bool& visible);
}  // namespace iosmaps::core::globe
