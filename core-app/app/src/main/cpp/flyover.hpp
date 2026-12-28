#pragma once
// flyover — Apple Flyover (style 98: photo-textured 3D mesh + vegetation "splat" triangles) in satellite mode, item 13c-S2
// (owner 2026-12-17 "As well as col buildins in 3d an flyo"). Claude 2026-12-18.
//
// WHAT: the CPU side shared by core.cpp (planning, draw list) and flyover_gpu (upload/draw). Tiles are fetched and decoded
//   in Kotlin by the old test app's phone-run code (com.iosmaps.rea.flyover: AppleFlyoverSource + R3dCodec + HwAtlasDecoder,
//   copied verbatim) and handed over through NativeCore.flyoverTile as one Tile.
// LOCAL FRAME (AppleFlyoverSource.decodeLayers, northCorrM = 0): every corner is (east, north, height above the tile ground)
//   with east = (lon - centreLon) * 111320 * cos(centreLat), north = (lat - centreLat) * 111320 (degrees), height from the
//   exact ECEF -> WGS84 conversion. tileFrame() maps that back onto the WGS84 ellipsoid: origin = the tile centre at the
//   given height, axes = geodetic east / north scaled by the true metres per degree / the decoder's 111320 (OURS: without
//   the factors a z13 tile's edges would sit ~5 m off and neighbours would not meet), up = geodetic up.
// SELECTION = LiveFlyover.selectTiles (old test app, phone-run 2026-12-02): screen-size quadtree z13..z20 from the z13
//   tiles around the camera target, culled by the view frustum with a 450 m roof box, split while a tile reaches the near
//   plane or its ground spans more than refinePx on screen, biggest first, at most maxTiles.
#include "camera.hpp"
#include "globe.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace iosmaps::core::flyover {
constexpr int kMinZ = 13, kMaxZ = 20;   // Apple serves style 98 at z13..z20 (z21 empty, probed 2026-12-01)
constexpr int kSplatStride = 20;        // bytes per splat corner (AppleFlyoverSource.SPLAT_STRIDE)
constexpr int kGroupFloats = 6;         // floats per splat layer (AppleFlyoverSource.GROUP_FLOATS)

// One decoded height layer (AppleFlyoverSource.Part): count corners of {east, north, height, u, v} float32, de-indexed
// triangles, plus its atlas: RGBA8 (BitmapFactory fallback) or tight Y + interleaved UV planes (HwAtlasDecoder).
struct Part {
    std::vector<float> verts;      // count * 5
    std::uint32_t count = 0;
    int width = 0, height = 0;
    bool yuv = false;
    std::vector<std::uint8_t> rgba, y, uv;
    float colour[6]{};             // yuv only: y offset, y scale, rv, gu, gv, bu (HwAtlasDecoder.matrix, BT.601 limited)
};

struct Tile {
    TileKey key;
    double lat = 0, lon = 0, ground = 0;   // tile centre (degrees) and ellipsoid height (m) the heights are relative to
    std::vector<Part> parts;
    std::vector<std::uint8_t> splats;      // splatVerts * 20 B: east/north/height f32, RGBA u8, group u8, 3 pad
    std::uint32_t splatVerts = 0;
    std::vector<float> groups;             // kGroupFloats per splat layer: c, p, firstVert, vertCount, zMin, zMax
    std::size_t bytes() const;             // CPU payload bytes (pending-upload accounting)
};

std::vector<TileKey> selectTiles(const globe::View& v, double cx, double cy, int maxTiles = 64, double refinePx = 1000.0);

struct Frame { double origin[3], east[3], north[3], up[3]; };
// h = height of the tile's local zero above the ellipsoid (the tile ground minus the shared datum).
Frame tileFrame(double latDeg, double lonDeg, double h);
// viewProj * [east north up origin] in double, rounded to float (column-major).
void tileMvp(const globe::View& v, const Frame& f, float out[16]);
// The camera eye in the tile's local decoder metres (splat sorting).
void eyeLocal(const globe::View& v, const Frame& f, float out[3]);
// The Mercator square `square` as an (east0, north0, east1, north1) rectangle in the local metres of a tile centred at
// latDeg/lonDeg (fade clip of a replaced tile, LiveFlyover glFrame step 5).
void squareInTile(const TileKey& square, double latDeg, double lonDeg, float out[4]);
// Mercator tile centre in degrees (AppleFlyoverSource.decodeLayers clat/clon).
void tileCentre(const TileKey& k, double& latDeg, double& lonDeg);
// Splat corners for the GPU: bytes 16..19 become half(alphaConcentration), half(alphaPreFactor) of the corner's layer
// (Apple's splat_vertex hands both to the fragment stage as halves), so no per-tile uniform array is needed.
std::vector<std::uint8_t> gpuSplats(const Tile& t);
std::uint16_t toHalf(float v);
}  // namespace iosmaps::core::flyover
