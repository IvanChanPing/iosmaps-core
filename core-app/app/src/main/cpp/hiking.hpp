#pragma once
// hiking — the hiking map of the iPhone (owner 2026-12-25): height lines (style 90) and shaded ground (style 83), read from Apple's own tiles.
// Rules and sources: projects/iosmaps-core/map-layers/LAYERS.md, "Hiking map". The number lists are unpacked in core-app/navcam/src/contours.rs.
#include "mesh.hpp"
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
namespace iosmaps::core::hiking {
struct HeightLine {
    std::uint32_t height = 0;   // metres or feet, as asked for
    bool bold = false;          // every eighth line or so (the tile says which)
    std::vector<std::pair<std::uint32_t, std::uint32_t>> look;   // attributes for the style sheet: 177 = bold, 183 = zoom it gets thicker, 190 = ground
    std::vector<std::vector<float>> pieces;   // x, y pairs in tile units, y up
};
// raw = a tile of style 90. Empty: no height lines there. Throws DecodeError when they are not readable.
std::vector<HeightLine> heightLines(const std::vector<std::uint8_t>& raw, bool feet);
// The lines and their numbers as a mesh of kind 11. zoom = the tile's.
TileMesh build(const std::vector<std::uint8_t>& raw, std::shared_ptr<const style::Sheet> sheet, int zoom, bool feet);
// Is this place (tile units, y up) in one of Apple's hiking areas, where a pin or a place card brings up the hiking map? raw = a tile of style 88 (zoom 12).
bool inHikingArea(const std::vector<std::uint8_t>& raw, float x, float y);
// The shaded ground of a tile of style 83 as packed ASTC blocks (red = 0 dark slope .. 1 bright), first row = north edge. width 0 = none there.
struct Shade { std::uint32_t width = 0, height = 0, block = 0; std::vector<std::uint8_t> astc; };
Shade shade(const std::vector<std::uint8_t>& raw);
// How it is painted at a style zoom (style 11 of the sheet: 438 dark slopes, 92 bright ones, 194 strength, 91 shown). strength 0 = not at all.
struct ShadeLook { std::uint32_t dark = 0, bright = 0; float strength = 0; };
ShadeLook shadeLook(const style::Sheet& sheet, int zoom);
}  // namespace iosmaps::core::hiking
