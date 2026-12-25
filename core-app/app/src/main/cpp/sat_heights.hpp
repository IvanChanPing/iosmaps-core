#pragma once
// sat_heights: the mountains of the satellite view (owner 2026-12-25 "Do 1-3": mountains in satellite like the iPhone).
// Reads Apple's height tiles (style 92, loaded by satelliteWorker) and answers how high the ground is at a place. The picture itself is raised in sat.vert.
//
// Read from iOS 24B156: VectorKit asks a height tile for every satellite square together with its photo (FlyoverLayerDataSource::constructRequests
// 0x1b75463d8) and builds the ground from it (HeightMeshBuilder::getHeightMesh 0x1b733dd04: grid on the WGS84 ellipsoid + height, edge skirts of
// square width / 64). Tile layout: GeoServices geo::codec::_readDTMRaster 0x192fa33e4 (chapter 170). Heights are metres above the WGS84 ellipsoid,
// the same zero as the Flyover city models. Tiles exist at zoom 7, 11 and in some regions 13; neighbours share their edge row (checked 2026-12-25).
// OURS: the picture's zero level is the ground under the middle of the screen, so the camera rides over the mountains; the ground rises while the map
// is tilted from 0 to 10 degrees (a map seen from straight above stays exactly as it was) and is flat above 800 km. Maths: navcam/src/heights.rs.
// Verification: map-layers/render (mountain_render on the build box), log lines "satellite mountains" and "satellite heights".
#include "camera.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

extern "C" {
double satellite_relief_strength(double pitch, double altitudeMetres);   // 0 flat .. 1 full height
// The height that is drawn at zero: the ground under the middle of the screen, or more when the camera would be inside a mountain.
double satellite_relief_zero(double target, double belowEye, double eyeMetres, double strength);
}

namespace iosmaps::core::globe { struct View; }
namespace iosmaps::core {
struct HeightRaster {
    std::uint32_t width = 0, height = 0;   // 0 = no heights here
    float low = 0, high = 0;               // lowest and highest of `metres`
    std::vector<float> metres;             // rows from north to south
    // Bilinear; right and down in 0..1 from the north-west corner, the first and last samples lie on the edges.
    float at(double right, double down) const;
};
// An unzipped style-92 tile. Throws DecodeError when it is broken.
HeightRaster decodeHeightTile(const std::uint8_t* data, std::size_t size);

struct SatRelief {
    static constexpr double kEdgeSkirt = 40075016.0 / 64;            // metres at zoom 0
    float strength = 0;                                              // 0 = the satellite ground is flat
    double zero = 0;                                                 // metres above the ellipsoid that are drawn at height 0
    std::map<TileKey, std::shared_ptr<const HeightRaster>> rasters;  // by map square, only the ones on the graphics chip
    void put(const TileKey& square, std::shared_ptr<const HeightRaster> tile) { rasters[square] = std::move(tile); ranges.clear(); }
    // Metres above the ellipsoid at a world place (0..1, y down) from the finest tile not deeper than `most`; false = none loaded.
    bool metres(double wx, double wy, double& out, int most = 25) const;
    // Metres the picture raises the ground there; 0 when flat or not loaded.
    double raised(double wx, double wy) const;
    // The place under a screen pixel: follows the line of sight down to the first ground it meets, so a tap on a steep face finds that face.
    // World 0..1, y down; false = sky.
    bool under(const globe::View& view, float px, float py, double& wx, double& wy) const;
    // Lowest and highest raised metres inside a square, never above 0 / below 0 (tile choice, globe::selectTiles).
    void bounds(const TileKey& square, double& low, double& high) const;
    mutable std::map<TileKey, std::pair<float, float>> ranges;       // bounds() asks for the same squares in every picture; cleared when a tile comes or goes
};
}  // namespace iosmaps::core
