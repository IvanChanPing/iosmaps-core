#pragma once
// indoor: floor plans of airports, malls and stations (map layer 10; Apple tiles of style 30). Owner 2026-12-25 "Indoor area too", "Build it from iOS".
// Like the iPhone (VectorKit 24B156; map-layers/LAYERS.md "Floors, read again"): from label zoom 16 Apple's stylesheet shows a simple plan, from style zoom 18 the
// rooms; every building shows one floor, its usual one until another is chosen; names belong to a floor; the floor button belongs to the place in the middle.
// A tile holds all floors (mesh.cpp buildIndoorMesh); the renderer and the labels leave out what is not shown, so a change of floor loads nothing.
#include "mesh.hpp"
#include <map>
#include <memory>
#include <string>
#include <vector>
namespace iosmaps::core {
// The floors chosen with the button: ordinal by place. A place that is not in here shows the usual floor of each building.
struct ShownFloors {
    std::map<std::uint64_t, int> chosen;
    bool shows(const IndoorFloor& f) const { const auto at = chosen.find(f.venue); return f.ordinal == (at == chosen.end() ? f.usual : at->second); }
};
namespace indoor {
// What to draw and to name of one tile (raw bytes; none = an empty tile). Throws DecodeError. Tile workers.
TileMesh build(const std::vector<std::uint8_t>& raw, const TileKey& key, std::shared_ptr<const style::Sheet> sheet);
struct Row { int ordinal; std::string name, shortName; };   // "Level 3", "L3"
struct Button { std::uint64_t venue = 0; int shown = 0, first = 0; std::vector<Row> rows; };   // rows: highest first; first = the floor a place opens on
// The floor button for the middle of the screen (world 0..1, y down); no rows = none. before = the place it belonged to last time.
Button button(const std::vector<std::shared_ptr<const MeshStyle>>& tiles, double x, double y, std::uint64_t before, const ShownFloors& floors);
}
}  // namespace iosmaps::core
