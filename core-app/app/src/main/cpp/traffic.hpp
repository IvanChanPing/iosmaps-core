// traffic.hpp — Apple's live traffic on the roads of one map tile (owner item 8). Reading and joining is Rust (core-app/navcam/src/traffic.rs,
// traffic_join.rs); this hands it the road lines of the style-20 tile and copies the strokes out. Runs on a tile worker.
// Checks: cargo test; tools/traffic_compare on the build box against Apple's own decoder and the reference join.
#pragma once
#include "vmp4.hpp"
#include <cstdint>
#include <vector>
namespace iosmaps::core::traffic {
struct Stroke { std::uint32_t speed, side, roadType, first, count; };   // speed 0 (slowest) .. 3 (free); roadType = Apple road attribute 1
struct Strokes {
    std::vector<float> xy;          // tile units, y up, like ShapeLayer
    std::vector<Stroke> list;       // ranges of points in xy, in the direction of travel
    std::size_t misfits = 0;        // pieces of the skeleton tile that do not fit this road tile
    bool readable = false;          // false: a traffic tile could not be read
};
// roads: decodeVectorTile(style-20 tile).lines; skeleton: style 22, same z/x/y; live: style 12, the zoom 8 or 12 tile above it.
Strokes join(const ShapeLayer& roads, const std::vector<std::uint8_t>& skeleton, const std::vector<std::uint8_t>& live);
}  // namespace iosmaps::core::traffic
