// traffic.hpp — Apple's live traffic on the roads of one map tile (owner item 8). Reading and joining is Rust (core-app/navcam/src/traffic.rs,
// traffic_join.rs); this hands it the road lines of the style-20 tile and copies the strokes out. Runs on a tile worker.
// Checks: cargo test; tools/traffic_compare on the build box against Apple's own decoder and the reference join.
#pragma once
#include "camera.hpp"   // TileKey
#include "mesh.hpp"
#include "vmp4.hpp"
#include <cstdint>
#include <vector>
namespace iosmaps::core::traffic {
struct Stroke { std::uint32_t speed, side, roadType, first, count; };   // speed 0 (slowest) .. 3 (free); roadType = Apple road attribute 1
struct Strokes {
    std::vector<float> xy;          // tile units, y up, like ShapeLayer
    std::vector<float> z;           // metres per point, empty on a flat road tile
    std::vector<Stroke> list;       // ranges of points in xy, in the direction of travel
    std::size_t misfits = 0;        // pieces of the skeleton tile that do not fit this road tile
    bool readable = false;          // false: a traffic tile could not be read
};
// roads: decodeVectorTile(style-20 tile, or style 66 where streets are raised).lines; skeleton: style 22, same z/x/y; live: style 12, the zoom 8 or 12 tile above it.
Strokes join(const ShapeLayer& roads, const std::vector<std::uint8_t>& skeleton, const std::vector<std::uint8_t>& live);
// The strokes as groups of equal look for buildOffsetStrokeMesh (kind 7), free roads first so slow ones end up on top (order is OURS).
// offset: per point of strokes.xy the side of the road it lies on.
std::vector<OffsetRun> runs(const Strokes& strokes, std::vector<float>& offset);
// Colours and widths of a kind-7 tile at a style zoom (Apple's table, traffic_join.rs look). The styleMesh of this layer.
StyledTile style(const MeshStyle& mesh, int zoom);
// Accidents, roadwork and closures inside a map tile, from the same live tile; sizes and first zoom from the stylesheet (iOS
// TrafficIncidentLabelFeature::updateStyleAttributes 0x1b6bb848c). Empty when there are none or the list cannot be read (`readable`).
std::vector<TrafficIncident> incidents(const std::vector<std::uint8_t>& live, const TileKey& key, const style::Sheet& sheet, bool& readable);
}  // namespace iosmaps::core::traffic
