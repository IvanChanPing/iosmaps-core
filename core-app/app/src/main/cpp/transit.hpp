// transit.hpp — Apple's train and bus lines of one style-37 tile (owner item 9, "ad ... trai lins"). Reading and the side by side layout are
// Rust (core-app/navcam/src/transit.rs, transit_layout.rs); this picks every line's look from the stylesheet, lays the tile out once for
// each whole zoom it is shown at, and puts the lines on the raised ground. Runs on the transit worker (core.cpp), shown in Map Modes > Transit.
// Station dots: which and where = transit_layout.rs; sizes, zooms and order = the stylesheet; the pictures are drawn here and shown as map
// pins by core.cpp. From zoom 15 on a station has the sign of its transit system instead, with its name and the badges of its lines: a label
// of the map's own label engine (text_engine.cpp, label_gpu.cpp); Apple's pictures of all systems are in assets/transit-signs.
// Line badges: rows and places are worked out here, the pictures come from CoreShields.kt (Apple's art, the line's colour and text).
// Checks: cargo test; tools-notes/transit/transit_cmp.py and tpic.py on the build box (Apple's own decoder, pictures).
#pragma once
#include "camera.hpp"   // TileKey
#include "mesh.hpp"
#include "scene.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>
namespace iosmaps::core::transit {
struct Ground { TileKey key; std::shared_ptr<const ElevationRaster> raster; };   // street tiles whose ground height is known
struct Stats { std::size_t lines = 0, unstyled = 0, strips = 0, raised = 0, stations = 0, plain = 0, rows = 0, transfers = 0, names = 0, signs = 0, noPicture = 0; bool readable = false, curves = false; };
// Draws a badge: type, text, colour 0xAARRGGBB; null = no art for it.
using BadgeArt = std::function<std::shared_ptr<const Picture>(std::uint32_t type, const std::string& text, std::uint32_t argb)>;
// A tile without transit chapters gives an empty mesh (readable = true).
// `selected`: id of the line to highlight, 0 = none: that line in its colour on top, all others grey (iOS TransitLogic::setSelectedLines).
TileMesh build(const std::vector<std::uint8_t>& tile, const TileKey& key, std::shared_ptr<const style::Sheet> sheet, const std::vector<Ground>& ground,
               std::uint64_t selected, const BadgeArt& art, Stats& stats);
// The batches of a kind-8 mesh at a style zoom: outlines first, then the lines, higher groups (Apple PID 104) on top.
StyledTile style(const MeshStyle& mesh, int zoom);
// Dots to show from the tiles in view, `key` with each: `zoom` = the zoom of the labels (camera.hpp labelZoom), `styleZoom` = that of the lines, pixelsPerWorld and
// density of the camera. In drawing order; a station that would touch one of a better rank is left out (OURS: iOS lets all labels compete).
struct Dot { const StationMark* mark; int size; };
// `taken` gets the room every shown station needs (world pixels).
struct Taken { double x, y; float reach; };
std::vector<Dot> dots(const std::vector<const MeshStyle*>& tiles, double zoom, int styleZoom, double pixelsPerWorld, float density, std::vector<Taken>& taken);
// Badges to show between the stations; x, y = world pixels. OURS: a row stands in the middle of one track piece and must fit on it.
struct Shown { std::shared_ptr<const Picture> picture; double x, y; };
std::vector<Shown> badges(const std::vector<const MeshStyle*>& tiles, double zoom, int styleZoom, double pixelsPerWorld, float density, double bearing, std::vector<Taken> taken);
// The lines a tap at world point x, y (0..1, y down) hits, the nearest first: iOS takes every line whose track is within 10 points
// (TransitLogic::getTransitLineMarkersForSelectionAtGroundPoint 0x1b6ee2b9c). OURS: or whose own place beside the track is, and that order.
std::vector<TransitLineInfo> linesAt(const std::vector<const MeshStyle*>& tiles, double x, double y, int styleZoom, double pointsPerWorld);
// The station in its middle, a white mark lying flat.
Picture picture(const StationMark& mark, int size, float density);
}  // namespace iosmaps::core::transit
