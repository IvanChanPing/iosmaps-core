#pragma once
// scene — turns a decoded tile into draw-ready vertices + an ordered batch list for vk_renderer (iOS Maps Core, slice 1).
// Vertex = 4 floats: x, y (tile units, y up), nx, ny (unit normal in tile units; zero for fills).
// Fills use stencil winding (nonzero): Stencil batch = triangle fans per ring, Cover batch = the tile quad (vertices 0..5)
// drawn where the stencil is non-zero (and resets it). Lines are per-segment quads extruded in pixels by the shader.
// Slice 2: colours, widths and draw order come from Apple's stylesheet (style.hpp); see buildStyledScene.
#include "style.hpp"
#include "vmp4.hpp"
#include <cmath>
#include <algorithm>
#include <array>
#include <string>
#include <cstdint>
#include <vector>

namespace iosmaps::core {
struct DrawBatch {
    // Fill: plain triangles in the batch colour, no stencil (base-tile areas since the globe fix; mesh.cpp appendGridFill).
    enum class Kind : std::uint8_t { Stencil, Cover, Line, LineMask, LineCover, Fill };
    Kind kind;
    std::uint32_t first, count;   // vertices
    std::uint32_t argb;           // Cover / Line colour
    float halfWidthPt;            // Line / LineMask / LineCover: half width in points, multiplied by screen density
    // Slice 3: draw order across tiles. pass 0 = areas, 1 = road casing, 2 = road fill; order = Apple's PID 104 of the
    // batch's first feature. The renderer stable-sorts each road pass over ALL drawn tiles by order (iOS sorts render items
    // per pass, ggl::CommandBuffer::stableSortRenderItems); areas never overlap across tiles so they draw tile by tile.
    std::uint32_t order = 0;
    std::uint8_t pass = 0;
    // Flat detail uses passes 3 surface / 4 lane / 5 crosswalk, with terrain in pass 0 below base polygons.
    // Purpose: carry source-local paint mapping and metre-derived widths to the existing Vulkan draw owner.
    // Contract: defaults preserve base/road batches; neither field changes or uploads geometry. Actions detail check.
    std::array<float, 4> stripe{};
    bool widthInTileUnits = false;
    bool ownColours = false;   // flat buildings: every corner carries its building's own colour (building_look.hpp)
    bool lit = false;   // street areas: the 3D view shades them by the way they face (street_light.hpp, stored per vertex)
    // Purpose: bound each building's stencil/cover/outline raster work to its own extent, including cache reload.
    // Invocation: kind3 style batches -> physicalScissor. Contract: tile XY, CPU metadata only; GPU stays8-byte/UInt16.
    // Verification: Actions courtyard/cache bounds plus full-content software-Vulkan tour.
    std::array<float,4> bounds{};
    bool bounded = false;
    // Line / LineCover: dash period in points (PID 300 equal on/off, mesh.cpp styleMesh); 0 = solid. The renderer turns it
    // into the map.frag stripe along tile x (exact for east-west lines such as the globe latitude lines; OURS).
    float dashPeriodPt = 0;
    // Railways (kind 6, mesh.cpp): the painted share of that period, measured along the line itself; 0 = the equal dashes along tile x above.
    float dashShare = 0;
    // Borders: one batch per dash of the pattern; where in the period this one ends (0 = at the end of it), and which one it is.
    float dashEnd = 0;
    std::uint8_t dashPart = 0;
    // Height test only, nothing moves on the screen: metres this batch counts as higher, more for what is painted later (mesh.cpp riseInOrder).
    // Apple's lawn, courts and sand lie at exactly the same height, so rounding decided which one won, triangle by triangle.
    float rise = 0;
    // Lane lines of the street detail (kind 2, mesh.cpp): dash periods over the whole length of the line's Apple mesh, 0 = solid (map.vert turns
    // the distance stored per vertex into the map.frag stripe), and the sideways shift of each half of a double line, in tile units.
    float runPeriods = 0, sideOffset = 0;
    // Zooming (joinZooms, mesh.cpp): `paired` = the look one whole style zoom below and above is known too; alpha 0 = not drawn at that zoom.
    // Like Apple, widths follow the exact zoom between this one and the next (getRoadWidths 0x1b65216c8), and so do colours whose style says so
    // (PID 108, RoadStyle::layout 0x1b6b8b168). Everything else would step at a whole zoom; it fades instead (owner 2026-12-24), see lookAt.
    bool paired = false, zoomColour = false;
    bool once = false;   // a line that must blend once per pixel when it is see-through (mask, then cover)
    std::uint32_t argbPrev = 0, argbNext = 0;
    float halfWidthNextPt = 0, sideOffsetNext = 0;
    std::uint32_t floor = 0;   // indoor maps: place in MeshStyle::floors + 1; only drawn while that floor is shown
};
inline bool shows(std::uint32_t argb) { return argb >> 24 != 0; }
inline std::uint32_t withAlpha(std::uint32_t argb, float share) { return (argb & 0xffffffu) | std::uint32_t(std::lround(float(argb >> 24) * share)) << 24; }
// Between two colours. One that is only on one side comes in during the first half, or goes out during the second, so nothing gets paler half way.
inline std::uint32_t mixColour(std::uint32_t from, std::uint32_t to, float t) {
    if (!shows(from)) return withAlpha(to, std::min(1.f, 2 * t));
    if (!shows(to)) return withAlpha(from, std::min(1.f, 2 - 2 * t));
    std::uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) out |= std::uint32_t(std::lround(float(from >> s & 255) * (1 - t) + float(to >> s & 255) * t)) << s;
    return out;
}
struct BatchLook { std::uint32_t argb; float half, side; };
// step = -1..1: where the fade between whole style zooms is, from the zoom below (-1) over this one (0) to the one above (1).
// part = 0..1: the exact zoom, from this whole style zoom to the next.
inline BatchLook lookAt(const DrawBatch& b, float step, float part) {
    if (!b.paired) return {b.argb, b.halfWidthPt, b.sideOffset};
    const bool follow = b.zoomColour && shows(b.argb) && shows(b.argbNext);
    const std::uint32_t here = follow ? mixColour(b.argb, b.argbNext, part) : b.argb;
    const std::uint32_t argb = step == 0 ? here : step < 0 ? mixColour(b.zoomColour && shows(b.argbPrev) && shows(here) ? here : b.argbPrev, here, 1 + step)
                                                           : mixColour(here, follow ? here : b.argbNext, step);
    return {argb, b.halfWidthPt + (b.halfWidthNextPt - b.halfWidthPt) * part, b.sideOffset + (b.sideOffsetNext - b.sideOffset) * part};
}
struct SceneGeometry {
    std::vector<float> vertices;
    std::vector<DrawBatch> batches;
    std::uint32_t background = 0;
    std::size_t polygonRings = 0, lineSegments = 0;
};
struct SceneStats {
    std::size_t polygonFeatures = 0, polygonUnmatched = 0, polygonInvisible = 0;
    std::size_t roadFeatures = 0, roadUnmatched = 0, roadInvisible = 0, baseLinesSkipped = 0;
    std::vector<std::string> roadClasses;   // "class=<attr 1> features=<n> fill=#rrggbb casing=#rrggbb z16 fill=... casing=..."
    std::vector<std::string> unmatchedPolygons;   // attribute list of every area feature no style matched (not drawn)
};
// base = style-1 tile (land/water/land-cover polygons and lines), roads = style-20 tile of the same key.
// zoom = integer style zoom (the tile zoom until the camera slice). Unmatched / fully transparent features are skipped and
// counted. Areas: PID 92 colour in PID 104 order, nonzero stencil fill. Roads: casing pass (PID 93, width 94 + 2 x 97) then
// fill pass (PID 92, width 94), both in PID 104 order; widths are points (JOURNAL "SLICE 2 design", assumption labelled).
SceneGeometry buildStyledScene(const VectorTile& base, const VectorTile& roads, const style::Sheet& sheet, int zoom,
                               SceneStats& stats);
// Slice 3: one tile per layer, because the base (style 1) and road (style 20) tiles of a view can be different levels
// (style 1 has no z13: a z13 view draws the z12 base tile and z13 road tiles). Same rules as buildStyledScene's halves.
SceneGeometry buildAreaTile(const VectorTile& base, const style::Sheet& sheet, int zoom, SceneStats& stats);
SceneGeometry buildRoadTile(const VectorTile& roads, const style::Sheet& sheet, int zoom, SceneStats& stats);
// Purpose: the globe cover for one area (F1, GLOBE_SPEC.md "21:40 phone build 2 diagnosis"). On the globe only the tile
// quad's four corners bend, so the flat quad (vertices 0..5) misses most stenciled samples (host: 81-93 % of a z1 tile)
// and leaves stencil behind for the next fill. OURS: cover with the paired Stencil's own triangles instead; each sample
// is painted once and reset by the first passing triangle (cover pipeline: NOT_EQUAL 0, pass ZERO).
// Invocation: vk_renderer layer-0 pass-0 loop, globe mode, a Cover directly after its Stencil. Contract: kind, colour,
// order and every other field stay the cover's. Verification: hostcheck/globe_check.cpp cover gate (zero missed pixels).
inline DrawBatch globeAreaCover(const DrawBatch& stencil, const DrawBatch& cover) {
    DrawBatch out = cover;
    out.first = stencil.first;
    out.count = stencil.count;
    return out;
}
}  // namespace iosmaps::core
