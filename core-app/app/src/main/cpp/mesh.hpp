#pragma once
// mesh — build-once tile geometry for iOS Maps Core (2026-12-10, user: "build the tile once and store it so it never has to
// be built again"; "never convert it into anything more than" iOS's compact form).
//
// What it is: one decoded Apple tile (style 1 areas/lines or style 20 roads) turned ONCE into a compact GPU form that never depends
// on the zoom it is shown at:
//  - 8-byte vertex: position as two signed 16-bit normalized integers (R16G16_SNORM, mandatory vertex format in Vulkan,
//    spec "Mandatory Format Support: 16-bit Components") over the tile's own bounding box, plus a 16-bit normalized
//    direction for road width (zero for areas). iOS road vertices are 16 bytes with 2-byte positions (REA 24B156, DaVinci
//    RibbonVbo / ggl::Ribbon::DefaultVbo); this flat map needs no texture or elevation fields, so 8 bytes.
//  - roads: exactly 2 vertices per road point (left/right), shared through an index list, 6 indices per segment
//    (the iOS DaVinci ribbon contract), apart from shared boundary points duplicated between UInt16 chunks;
//    joins use the miter direction stored per point (limit 2 = scale 1/cos <= 2).
//  - areas: each feature's rings cut on a 64 x 64 tile grid and triangulated (libtess2 NONZERO), drawn directly as Fill
//    batches. iOS fills areas with indexed ear-clipped triangles, not stencil fans (REA 24B156 addFillForSection
//    0x1b75c7254 -> md::Triangulator::triangulate 0x1b733721c); the grid cut is OURS so the globe bend has short edges.
//  - EVERY feature the stylesheet matches is kept, visible at the build zoom or not, so a later zoom can show it.
// What changes with zoom (colour, width, casing, order, visibility) is NOT in the geometry: styleMesh() turns the small
// per-feature table into a draw-batch list for one style zoom. iOS does the same kind of split: VectorKit updates styles on
// tile data it already holds (md::PolygonRenderLayer<...>::updateStyles(PolygonTileData const*, ...), REA 2026-12-10).
// Disk: writeMesh/readMesh store the built tile so a revisit, a zoom back or a new surface never decodes or builds again.
#include "building_look.hpp"
#include "scene.hpp"
#include "style.hpp"
#include "vmp4.hpp"
#include "elevation_raster.hpp"
#include "../../../../../renderer-core/dv3d.hpp"
#include "../../../../../renderer-core/bldg142.hpp"
#include "piece_blocks.hpp"
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace iosmaps::core {
struct LabelData;
// 5 = geolines: globe latitude lines (style 66), globe only. 6 = droads: iOS DaVinci centre-line roads (style 66, with
// heights), used instead of layer 1 (style 20) in flat-map cells where street detail is demanded (core.cpp daVinciRoads).
// 7 = traffic: Apple's live speeds on the roads (traffic.hpp), only while the Traffic switch is on; never saved to disk.
// 8 = transit: train and bus lines (transit.hpp), only in Map Modes > Transit; never saved to disk.
// 9 = numbers: house numbers (house_numbers.hpp), zoomed in only; saved in a file of its own kind.
// 10 = indoor: floor plans (indoor.hpp), zoomed in only; Apple's tile itself is saved, not the built one.
// 11 = heights: height lines of the hiking map (hiking.hpp), only while it is on; Apple's tile is saved here too.
inline constexpr std::size_t kMeshLayers = 12;
/// The kind a layer's tiles carry on disk (readMesh refuses any other): latitude lines (5) are built and stored as roads (buildGeoLineMesh).
inline constexpr std::uint8_t diskKind(std::uint8_t layer) { return layer == 5 ? 1 : layer; }
inline constexpr const char* kMeshLayerNames[kMeshLayers] = {"base", "roads", "detail", "buildings", "pois", "geolines", "droads", "traffic", "transit", "numbers", "indoor", "heights"};
// Layers whose names are places: icon, colours of the icon, a tap opens the place card.
inline constexpr bool placeNames(std::uint8_t kind) { return kind == 4 || kind == 10; }
struct MeshVertex { std::int16_t x, y, nx, ny; };
static_assert(sizeof(MeshVertex) == 8, "8-byte vertex");

struct MeshFeature {
    std::uint32_t firstIndex = 0, indexCount = 0;   // range in the index list
    std::int32_t style = -1;                        // matched style index in MeshStyle::sheet
    std::uint32_t attrs = 0;                        // index into MeshStyle::attrs
    std::uint32_t source = 0;                       // feature number in the decoded tile (logs)
    std::uint32_t rings = 0;                        // positive = area rings; zero = line geometry (including base lines)
    std::uint32_t floor = 0;                        // kind 10: place in MeshStyle::floors + 1
};
// Purpose: persist source lettering and its path once, independently of zoom/style placement.
// Invocation: tile builders, atomic cache, renderer. Contract: 4-byte XY points use TileMesh::quant;
// attrs index the shared table, language/text/type stay source-authored; point distinguishes category-zero points from roads.
// Verification: Actions label round trip/restyle immutability; no glyph raster or GPU payload lives here.
struct LabelPoint { std::int16_t x, y; };
static_assert(sizeof(LabelPoint) == 4, "two-byte label positions");
struct StationSign;
struct MeshLabel {
    std::string text;
    std::uint32_t language = 0, attrs = 0, type = 0, rank = 99, minZoom = 0, point = 0;
    std::int32_t style = -1;
    std::uint64_t shield = 0; // original tag31 kind; isShield alone distinguishes references, including numerical kind0
    bool isShield = false; // source reference presence is distinct from the numerical kind, including0
    bool arrow = false;    // no text: the arrows of a one way street (text = its name); the path runs the way the traffic does
    ShapeRange path;  // range in MeshStyle::labelPoints; multilingual refs share the same source shape
    // Station names of a transit tile (kind 8, never on disk): map zooms the name is shown at, and the radius in points of the dot it stands beside.
    float fromZoom = 0, toZoom = 252, dotPoints = 0;
    std::uint64_t place = 0;   // Apple place id a tap on the name opens, 0 = found by name
    std::shared_ptr<const StationSign> sign;   // the name stands beside this sign, not beside a dot
    std::uint32_t floor = 0;   // kind 10: place in MeshStyle::floors + 1, 0 = on no floor
};
// The zoom-independent description styleMesh needs. Kept with the GPU tile after the vertices are uploaded.
// A station dot of a transit tile (kind 8 only, transit.hpp), at one whole zoom of the lines.
struct StationMark {
    double lat = 0, lon = 0;
    std::uint64_t muid = 0, place = 0;        // place: what a tap opens, the station it belongs to or itself (parts have no place of their own)
    std::int32_t zoom = 0;                    // style zoom the place beside the track belongs to
    std::uint32_t argb = 0, rank = 0;         // rank: Apple PID 157, lower first
    bool white = false;                       // the one mark of an interchange, else a dot in the line's colour
    float dir[2] = {1, 0}, offset = 0, length = 0;   // points along dir (east, north) from the station; a white mark is that much longer
    float from = 0, to = 100;                 // map zooms it is shown at
    std::array<std::uint8_t, 24> size{};      // icon size 2..5 by label zoom, 0 = no dot at that zoom (Apple shows a badge or nothing)
};
struct Picture { int w = 0, h = 0; std::vector<std::uint8_t> rgba; };   // premultiplied pixels, shown around its middle
// The sign of a station from zoom 15 on and the badges under its name (kind 8 only, transit.hpp).
struct StationSign {
    struct Badge { std::string key; std::shared_ptr<const Picture> picture; std::vector<std::uint64_t> lines; };   // key: the same badge at the same size; lines: their ids
    std::uint64_t station = 0;                // the station itself: several of one interchange have the same name
    std::vector<std::uint32_t> systems;       // sign numbers (attribute 49 of the transit systems), one sign each
    std::uint32_t mode = 0;                   // attribute 37 of the station: a plain sign when no system has one
    std::array<std::uint8_t, 24> size{};      // icon size 1..4 by label zoom, 0 = no sign
    std::vector<Badge> row;
};
// Badges of the lines on one track piece of a transit tile ("A" "C" "E"), at one whole zoom of the lines (transit.hpp).
struct BadgeRow {
    struct Badge { std::shared_ptr<const Picture> picture; float offset = 0; std::uint32_t zooms = 0; };   // points right of the track; bit z = shown at label zoom z
    std::int32_t zoom = 0;
    std::uint32_t rank = 0;
    std::uint64_t lines = 0;                              // equal = the same lines: such rows keep their distance
    std::vector<std::array<double, 2>> track;             // world 0..1, y down
    std::vector<Badge> badges;                            // left to right beside the track
};
// An accident, roadwork, closure and so on (kind 7 only, traffic.hpp).
struct TrafficIncident {
    double lat = 0, lon = 0;
    std::uint32_t kind = 0;                   // 1 accident, 2 roadwork, 3 road closed, 4 event, 5 hazard, 6 lane closed, 7 ramp closed
    float from = 0, to = 100;                 // map zooms it is shown at
    std::array<std::uint8_t, 24> size{};      // icon size by label zoom, 0 = not shown
    std::string street, info;                 // where, and what more Apple says; often the same or empty
    std::int64_t changed = 0;                 // last change, ms since 1970, 0 = unknown
};
// What a tap on a train or bus line needs (kind 8 only, transit.hpp).
struct TransitLineInfo { std::uint64_t muid = 0; std::string name, system, badge; std::uint32_t argb = 0; };
struct TransitTrack {
    struct Side { std::int32_t zoom; std::uint32_t line; float offset; };   // a line shown on it at a whole zoom of the lines, points right of the track
    std::vector<std::array<double, 2>> track;                               // world 0..1, y down
    std::vector<Side> sides;
};
// One floor of an indoor map (kind 10 only, indoor.hpp). ordinal: 0 = ground, usual = the floor its building shows first; building 0 = of the whole place.
struct IndoorFloor { std::uint64_t venue = 0, building = 0; int ordinal = 0, usual = 0; std::string name, shortName; };
struct MeshStyle {
    std::uint8_t kind = 0;                          // 0 = base, 1 = roads, 2 = flat style-58 detail, 3 = footprints, 4 = source13 points
    std::shared_ptr<const style::Sheet> sheet;      // the sheet the style indices belong to
    std::vector<MeshFeature> features;              // in index-list order
    std::vector<style::Attrs> attrs;                // distinct attribute lists, client attributes merged
    std::vector<std::uint32_t> roadClass;           // per attrs entry: value of attribute 1 (0 = none); for logs
    // Purpose: retain the legacy flat detail material contract independently of camera zoom.
    // Invocation: buildDetailMesh, disk reload and styleMesh; no geometry or texture rebuilding during styling.
    // Contract: kind 2 only, one affine stripe mapping per feature; widths use this tile's ground metres. Lane lines (rings 0) have no mapping:
    // stripes[i][0] is the length of their Apple mesh in tile units, TileMesh::heights carries the distance (mesh.cpp pushAlong).
    // Verification: Actions detail fixture and real style-58 captures. Elevated rendering is a separate content path.
    std::vector<std::array<float, 4>> stripes;
    float tileMetres = 1;
    // Kind 2 only: Apple's DvMt (style-60) material number per feature, 0 = none (saved with the tile), and how the street areas of each
    // material are drawn: [look, kLookBrowse ...][style zoom], ARGB 0 = not drawn (core.cpp colourStreets, not saved).
    std::vector<std::uint64_t> materials;
    struct StreetPaint {
        std::array<std::array<std::uint32_t, 24>, 3> argb{};
        std::array<std::array<std::uint16_t, 24>, 3> order{};   // Apple's draw order within the layer (core.cpp streetPaintOf)
        float stripe = 0;                                       // painted share of the material's stripe picture along the source mapping, 0 = plain
        // Lane lines only: width in metres, the dash repeat as a multiple of the width (picture height / width), and two stripes side by side.
        std::array<std::array<float, 24>, 3> width{};
        float repeat = 0;
        bool twin = false;
    };
    std::map<std::uint64_t, StreetPaint> streetPaint;
    std::shared_ptr<const BuildingLook> buildings;   // kind 3 only, core.cpp colourBuildings, not saved
    std::vector<std::array<float,4>> bounds; // kind3 only: one immutable tile-space bounding box per feature
    // Kind 2 only: the tile's chapter-101 terrain elevation raster (iOS DaVinciElevationRasterLayerDataSource), null when
    // absent. Read by VkLabels to put point labels / pins on the raised ground (elevation_raster.hpp).
    std::shared_ptr<const ElevationRaster> elevation;
    std::vector<MeshLabel> labels;
    std::vector<LabelPoint> labelPoints;
    std::vector<StationMark> stations;
    bool measured = false;   // kinds 1 and 6: TileMesh::heights carry the distance along each line (kAlongTiles), so uneven dashes can be drawn
    std::vector<BadgeRow> badges;
    std::vector<TransitLineInfo> lines;
    std::vector<TransitTrack> tracks;
    std::vector<TrafficIncident> incidents;
    std::vector<IndoorFloor> floors;
    std::shared_ptr<const void> places;   // kind 10: outlines of the places and buildings (navcam/src/venues.rs Places)
    // Purpose: publish optional platform lettering after drawable geometry, without a shared-field race.
    // Invocation: core's text result queue; only the render thread reads/writes these two members.
    // Contract: workers read immutable source metadata and return LabelData; no worker mutates this slot.
    // Verification: actual upload-before-text trace gate and Android surface/recovery/tour checks.
    mutable std::shared_ptr<const LabelData> text;
    mutable bool textFailed = false;
};
// Purpose: address arbitrarily large tiles with only UInt16 GPU indices.
// Invocation: mesh construction partitions triangles once; disk and renderer retain these ranges.
// Contract: index ranges are contiguous; each index addresses vertexOffset + local index.
// Verification: CI oversized mesh and disk round-trip checks reconstruct every triangle.
struct MeshChunk { std::uint32_t first = 0, count = 0, vertexOffset = 0; };
// Purpose: retain Apple heights/tiers in the same immutable tile as flat footprints.
// Invocation: source73 worker/cache/Vulkan. Contract: 12-byte vertices, two-byte XYZ, shared UInt16 domains;
// normal(0,0) identifies roofs, other normals are vertical walls. RGB alpha0 selects native standard-map colour.
// Verification: Actions courtyard/height/cache assertions and actual 3D tour captures; no display-time mesh work.
// z = ABSOLUTE source height, base = the section's iOS terrain elevation T (same SNORM scale, SolidMesh::heightScale);
// iOS DaVinci ground_base_vertex preserveHeight draws z - base*(1 - G) (solid.vert). bottom = 127 on footprint (wall
// bottom) vertices: solid.vert keeps them at or above the ground there (G * z), as iOS's depth-tested ground hides the rest.
// r,g,b = the building's own colour (a = 0: none, drawn as white), slot = its material (buildingMaterials).
struct SolidVertex { std::int16_t x,y,z,base; std::int8_t nx,ny; std::uint8_t r,g,b,a; std::int8_t bottom,slot; };
static_assert(sizeof(SolidVertex)==16,"building vertex with iOS section base");
struct SolidRun { std::uint32_t first=0,count=0; std::uint64_t material=0; };
struct SolidMesh {
    std::vector<SolidVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<MeshChunk> chunks;
    std::vector<SolidRun> runs;
    float heightScale=1; // metres = signed normalized Z * scale, common tile domain
};
struct TileMesh {
    std::shared_ptr<const MeshStyle> style;
    float quant[4] = {1, 1, 0, 0};                  // tile unit = q * quant[0|1] + quant[2|3], q = int16 / 32767
    std::vector<MeshVertex> vertices;
    // Street-detail ground heights (kind 2 only, else empty): two SNORM16 per vertex (height, 0), metres = h * heightMetres.
    // Source = style-58 ch100 triangle_z / line_z (absolute, same datum as buildings). GPU binding 1 (map.vert location 2).
    std::vector<std::int16_t> heights;
    float heightMetres = 0;
    std::vector<std::uint32_t> indices;             // widened CPU storage of chunk-local UInt16 values
    std::vector<MeshChunk> chunks;
    PieceBlocks blocks;                             // boxes around stretches of the index list, never saved (piece_blocks.hpp); empty = draws whole
    SolidMesh solid;
    // Style-73 chapter-147 landmarks (item 13, landmark.hpp readLandmarks): kind-8 DVas models placed in this tile (tile units,
    // y up). Persisted with the building tile (LDMK extension, mesh.cpp).
    std::vector<iosmaps::TreeInstance> landmarks;
    // Street detail only: arrows and words painted on the roads (road_decal.hpp), saved as a list; their triangles are added after saving.
    std::vector<iosmaps::RoadDecal> decals;
    // Build evidence (logged once; stored on disk).
    std::uint32_t featuresIn = 0, unmatched = 0, rings = 0, segments = 0;
    std::vector<std::string> unmatchedAttrs;        // per unmatched feature "k:v,k:v" (not stored on disk)
    // Build-only base-line evidence, separate from the existing polygon counters; geometry/attrs/rings persist normally.
    std::uint32_t baseLineFeatures = 0, baseLineUnmatched = 0;
    std::vector<std::string> unmatchedBaseLines;
    bool smallIndices() const { return true; }       // partitioned at build time, never widened on the GPU
    std::size_t flatBytes() const { return vertices.size()*sizeof(MeshVertex)+heights.size()*2+indices.size()*2; }
    std::size_t solidOffset() const { return solid.vertices.empty()?flatBytes():(flatBytes()+15)&~std::size_t{15}; }
    std::size_t gpuBytes() const { return solidOffset()+solid.vertices.size()*sizeof(SolidVertex)+solid.indices.size()*2; }
};
inline constexpr std::uint32_t kRoadDecal = 0xdeca;   // attribute 100 of the areas addRoadDecals adds (not an Apple number)
void partitionMesh(TileMesh& mesh);
// Sorts the triangles by place within neighbouring features of one look and builds mesh.blocks (piece_blocks.hpp). In memory only, after saving.
void preparePieces(TileMesh& mesh);
void partitionMesh(SolidMesh& mesh);
SolidMesh buildSolidMesh(const iosmaps::BuildingTopology&,const float quant[4]);
// The materials with the most buildings, slot 0 first, 0 = none. A building with another one uses slot 0.
std::array<std::uint64_t,kBuildingSlots> buildingMaterials(const std::vector<SolidRun>& runs);
inline std::uint8_t slotOf(const std::array<std::uint64_t,kBuildingSlots>& list,std::uint64_t material){
    for(std::size_t i=1;i<list.size();++i)if(material&&list[i]==material)return static_cast<std::uint8_t>(i);
    return 0;
}
// libtess2 NONZERO triangles of one area cell (solid_mesh.cpp, shared per-worker pool). contours/xy: x,y float pairs.
void tessellateNonzero(const std::vector<std::vector<float>>& contours, std::vector<float>& xy, std::vector<std::uint32_t>& triangles);
// Purpose: drop only the zero-height sliver parts seen in Central Park (s73 15/9651/12312: five 3-point parts, outline 32 raw
// units^2 = 4.8e-7 tile^2, roof 61 m), never real buildings whose ring heights are all 0: sea-level Virginia tiles
// (15/9451/12770, 15/9450/12771) carry 948 such parts, smallest outline 1133 raw^2 = 1.7e-5 tile^2, 3-26 m tall. The old rule
// (drop every part with all ring z == 0) removed all of them (owner report 2026-12-14, "Not loadin buildins").
// OUR rule from that data (area sliver test, as GIS sliver checks use area), not an iOS-confirmed rule.
// Invocation: buildFootprintMesh and buildSolidMesh per part. Contract: outerAreaTiles = |outer ring area| in tile units^2.
inline bool buildingSliver(bool anyZ,double outerAreaTiles){return !anyZ&&outerAreaTiles<=1e-6;}

// orderZoom: the zoom whose Apple draw order (PID 104) sorts the index list, so equal-looking neighbours stay adjacent and
// merge into one draw (the tile's own z). Throws style::StyleError like the stylesheet does.
TileMesh buildAreaMesh(const VectorTile& base, std::shared_ptr<const style::Sheet> sheet, int orderZoom);
TileMesh buildRoadMesh(const VectorTile& roads, std::shared_ptr<const style::Sheet> sheet, int orderZoom);
// Style-66 GeographicLineType (161) lines only, matched with client GroundMode 1 (mesh.cpp).
TileMesh buildGeoLineMesh(const VectorTile& lines, std::shared_ptr<const style::Sheet> sheet, int orderZoom);
// Layer 6 lines keep their distance along the line for dashes: stored 0..1 = 0..kAlongTiles tile widths (mesh.cpp pushAlong).
inline constexpr float kAlongTiles = 4;
// Layer 6: style-66 roads (no key-161 lines) matched with GroundMode 1, per-vertex heights + road labels (kind 6, mesh.cpp).
TileMesh buildDaVinciRoadMesh(const VectorTile& roads, std::shared_ptr<const style::Sheet> sheet, int orderZoom);
// Ready lines grouped by look, no stylesheet match (live traffic, kind 7): one feature per run, attrs as given, same stroke geometry as roads.
// xy = tile units (y up), z = metres per point or empty (flat), shapes = point ranges.
struct StrokeRun { AttrList attrs; std::vector<ShapeRange> shapes; };
TileMesh buildStrokeMesh(std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet, const std::vector<float>& xy, const std::vector<float>& z,
                         const std::vector<StrokeRun>& runs);
// The same with a sideways offset per point (transit lines, kind 8): offset in screen points, + = right of the drawing direction, kept in
// the second number of the height pair as offset / kOffsetRange (map.vert, map_globe.vert). ends = cut direction at both ends, 0,0 = square.
inline constexpr float kOffsetRange = 64;
struct OffsetStrip { std::uint32_t start, count; float ends[4]; };
struct OffsetRun { AttrList attrs; std::vector<OffsetStrip> strips; };
TileMesh buildOffsetStrokeMesh(std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet, const std::vector<float>& xy, const std::vector<float>& z,
                               const std::vector<float>& offset, const std::vector<OffsetRun>& runs);
// Purpose: retain source13 point anchors/attrs/names once, including unnamed POIs, without a per-tile GPU allocation.
// Invocation: local worker/cache; contract:4-byte XY and shared source metadata, colored artwork is a shared atlas.
// Verification: Actions real source13/cache fixture and actual POI submission counters/screenshots.
TileMesh buildPointMesh(const VectorTile& points,std::shared_ptr<const style::Sheet> sheet);
// Floor plans (kind 10, indoor.cpp): areas with their outlines and names, sorted by floor. shapeFloor by feature, pointFloor by point: place in floors + 1,
// 0 = on no floor and left out (the ground around an airport, which the base map has too).
TileMesh buildIndoorMesh(const VectorTile& tile, std::shared_ptr<const style::Sheet> sheet, int orderZoom, std::vector<IndoorFloor> floors,
                         const std::vector<std::uint32_t>& shapeFloor, const std::vector<std::uint32_t>& pointFloor, std::shared_ptr<const void> places);
// Height lines with their numbers (kind 11, hiking.cpp): one feature per look, lines only.
TileMesh buildHeightMesh(const VectorTile& lines, std::shared_ptr<const style::Sheet> sheet, int orderZoom);
TileMesh buildDetailMesh(const std::vector<iosmaps::SurfaceMesh>& surfaces, std::shared_ptr<const style::Sheet> sheet,
                         int orderZoom, double tileMetres, std::shared_ptr<const ElevationRaster> elevation = nullptr,
                         std::uint32_t ground = 0);   // client GroundMode 65617: 1 inside DaVinci coverage (item 16)
// Purpose: project existing Apple building topology into compact roof fills/courtyard-aware outlines, once per tile.
// Invocation: style73 worker/host checks. Contract: source rings,8-byte vertices/UInt16 chunks; source4023 standard
// footprint appearance, no expanded Java/terrain32 mesh. Verification: Actions real/synthetic footprint fixture.
TileMesh buildFootprintMesh(const iosmaps::BuildingTopology& topology,std::shared_ptr<const style::Sheet> sheet,int styleIndex=4023);

struct StyledTile {
    std::vector<DrawBatch> batches;                 // first/count are INDEX ranges
    std::size_t features = 0, invisible = 0, baseLineInvisible = 0;
    std::vector<std::string> roadClasses;           // "class=<attr 1> features=<n> fill=#.. casing=#.. z16 fill=#.. casing=#.."
};
// Areas: per visible feature one Fill batch (its own triangles, no stencil), stable-sorted by order.
// Lines in either source: casing pass then fill pass; opaque features with the same look and adjacent ranges share one batch;
// see-through ones blend once (DrawBatch::once). The looks one style zoom below and above come along (joinZooms).
// transit: the look of the whole map in Map Modes > Transit. iOS: map type 8 sets client attribute 65549 = 2 (VKMapView
// _applyMapDisplayStyle 0x1b674dba0) and the map is in the Muted emphasis (65605 = 0; water in the simulator's Transit map, 2026-12-23).
// Navigation (owner 2026-12-24, switch "Navigation Colors"): iOS sets MapMode 65536 = 3 (DaVinciNavigationMapEngineMode::didBecomeActive
// 0x1b75e40fc) with emphasis 65605 = 1. Here it changes the street detail (green areas) and the raised buildings; roads, water and names stay (why: styleMesh).
// Hiking map (hiking.hpp): like browsing, only the trails change (trailStyle).
inline constexpr int kLookBrowse = 0, kLookTransit = 1, kLookNav = 2, kLookHiking = 3;
StyledTile styleMesh(const MeshStyle& mesh, int zoom, int look = kLookBrowse);
// The looks of one tile at three whole style zooms as one list, for fading between them (scene.hpp lookAt). `now` gives the order and the counts.
StyledTile joinZooms(StyledTile below, StyledTile now, StyledTile above);
template <class Style> StyledTile styleAround(int zoom, Style&& at) {
    StyledTile now = at(zoom, true);
    StyledTile below = zoom > 0 ? at(zoom - 1, false) : now, above = zoom < 23 ? at(zoom + 1, false) : now;
    return joinZooms(std::move(below), std::move(now), std::move(above));
}
style::Attrs transitLook(style::Attrs attrs);   // a feature's attributes in Transit
style::Attrs lookAttrs(style::Attrs attrs, int look);
// A path Apple marks as a trail (attribute 185 = 2). The iPhone's Explore map always shows hiking (client 65659 = 1; 65660 = 3, or 4 on the hiking map), and in the
// light map only trails have styles for that: white with a soft dark edge. own = the style without it, kept when the sheet has none.
bool isTrail(const style::Attrs& attrs);
std::pair<int, style::Attrs> trailStyle(const style::Sheet& sheet, int own, const style::Attrs& attrs, bool hikingMap);
// A painted lane area of the street detail: attribute 100 = 18 (PavementArea) with marking colour 101 = 1. Bus lanes, bike lanes and others share
// these two numbers and one stylesheet colour (yellow e9c62d); only their material tells them apart, so they are coloured from streetPaint alone.
bool lanePavement(const style::Attrs& attrs);
// Style and attributes of a feature in a look (-1 = not drawn there); own = its normal style. Navigation: Apple styles land cover only for
// GroundMode 65617 = 1 (its detailed ground), so that is tried next; a feature with neither keeps its normal look (OURS), nothing disappears.
std::pair<int, style::Attrs> lookStyle(const style::Sheet& sheet, int own, const style::Attrs& attrs, int look);

// Disk form ("IMC2", little-endian, version 2), immutable UInt16 chunks plus required LBL1 for base/road labels-v1 producers.
// Detail's existing payload stays compatible. writeMesh flushes and synchronizes the
// temporary file before rename, then synchronizes the directory before acknowledging. readMesh validates ranges; mismatch
// returns false with a reason (the caller deletes the file and fetches again). "missing" = no such file.
bool writeMesh(const std::string& path, const TileMesh& mesh, std::string& error);
bool readMesh(const std::string& path, std::uint8_t kind, std::shared_ptr<const style::Sheet> sheet, TileMesh& out,
              std::string& error);
}  // namespace iosmaps::core
