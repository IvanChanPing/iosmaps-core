#pragma once
// ground — iOS DaVinci globe ground colours (item 5, Claude 2026-12-17): DvMt (style-60) materials -> the per-stack
// colour palette and the water depth ramp that VectorKit's DaVinci::ground_fragment samples.
// APPLE (read this session, JOURNAL "ITEM 5 GROUND COLOURS" 22:40Z):
//  - DvMt grammar (MaterialSheet::decodeMaterial; same as dvmt.cpp/TreeAssets): keys 9 zIndex (i32), 26 alpha (f32),
//    27 albedoFactorRGB (rgb), 30 RGB colour ramp (n x {f32 depth m, rgb}), 17 RGBA ramp, 31..34 climate tint
//    hot/cold/wet/dry (3 x f32 = dHue deg, dSat, dVal; builder +0x2e0..+0x328 -> getters +0x448..+0x4a8).
//    Variant = most specific material whose selectors all equal the client attributes (key = attr - 0x10000, absent = 0);
//    each key inherits through one-based parents, then the sheet; zoom ranges [start,end), last range end inclusive,
//    else the first range.
//  - md::MaterialRaster::updateStyleTextureIfNecessary 0x1b64d36bc (decompile read in full): per material RGB->HSV,
//    3 x 3 cells (rows wet/none/dry, columns cold/none/hot) h=H+col.h+row.h, s/v clamped, hue' = fmodf(h/60, 6) (a negative
//    hue' falls through to grey m,m,m), HSV->RGB; ramp materials ignore the tint; per stack the materials sorted by zIndex
//    composite over (0.0941, 0.6627, 0.949, a 0) as c = c(1-a) + src*a, a' = a'(1-a) + a*a; a ramp material in a stack sets
//    the cell alpha to 0 (the fragment then uses the water ramp). No tinted material in the raster -> one cell per stack.
//  - Colour-ramp texture builder 0x1b6d8fe08: 256 x 1, sample j = exp2(lerp(log2 0.01, log2 lastDepth, j/255)) metres,
//    interpolated between neighbouring knots in depth, last knot at 255.
// INFERRED (data, not a traced getter): key 11 (u8) = visible. The style-58 z1 tiles carry a direct-material mesh
// 0x11020c8e529619fc covering the whole tile (ocean included) whose light colour is plain white and whose sheet sets
// 11 = 0; the iOS globe frame is not white there, so 11 = 0 is treated as hidden (palette skips it, renderer skips the
// mesh). UNVERIFIED: "ramp" = the resolved material has key 30 or 17 (the type-5 byte's source is not mapped).
// Verification: hostcheck/ground_check.cpp renders real z1 style-58 tiles with real DvMt files and compares colours
// with the iOS simulator globe frame; on-device UNVERIFIED.
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace iosmaps::core::ground {
struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

// Client attribute values by DvMt selector key (0x10000 + key); absent keys read as 0.
using Client = std::vector<std::pair<int, int>>;
// Globe ground client: MapMode 0, light (key 1 = 0), Emphasis Explore (69 = 2), GroundMode DaVinci (81 = 1).
inline const Client kGlobeClient = {{0, 0}, {1, 0}, {69, 2}, {81, 1}};

struct Material {
    std::array<float, 3> rgb{1, 1, 1};
    float alpha = 1;
    int zIndex = 0;
    // Keys 22 and 21: a building's own colour keeps its hue, its brightness 0..1 lands in light[0]..light[1], its strength is scaled by about
    // strength[1] (DaVinci::colorCorrection, building_look.hpp).
    std::array<float, 2> light{1, 1}, strength{0, 0};
    bool visible = true;     // key 11 (see header: inferred)
    float width = 0.2f;      // key 10: line width in metres, 0.2 when the file has none (VectorKit layoutRibbons 0x1b6aae4ec)
    bool tinted = false;
    std::array<std::array<float, 3>, 4> tint{};   // hot, cold, wet, dry: dHue deg, dSat, dVal
    bool ramp = false;
    std::vector<std::pair<float, std::array<float, 3>>> knots;   // depth metres ascending, rgb 0..1
};
// Colour space (Codex tmp/codex-light-conflict-answer.md, VectorKit 24B156): DvMt kind-7 albedo (key 27) and kind-8 ramp knots
// are converted to LINEAR RGB on the CPU (0x1b68bd828: L(c) = c * 0.07739938 below 0.040449936, else
// powf(fma(c, 0.947867334, 0.0521327034), 2.4)); climate HSV adjustments, stack compositing, palette and ramp texels are all
// linear (texture bytes = truncate(255 * linear)); ground.frag lights in linear and encodes sRGB once on output.
float linearFromSrgb(float c);
float srgbFromLinear(float x);   // E(x): 12.92 x below 0.0031308, else 1.055 x^(1/2.4) - 0.055, clamped to 0..1
// Parses one DvMt file and resolves it for `client` at integer style zoom. Throws Error on malformed input.
Material resolve(const std::uint8_t* data, std::size_t size, const Client& client, int zoom);

// Palette texture contents: climate ? 3 x (3 * stacks) RGBA cells (stack i rows 3i..3i+2 = wet/none/dry, columns
// cold/none/hot) : 1 x stacks. Floats 0..1. mats[k] = material of raster material index k (nullptr = missing asset:
// skipped, like a material the manager has not loaded).
struct Palette { int stacks = 0; bool climate = false; std::vector<float> rgba; };
Palette buildPalette(const std::vector<std::vector<std::uint16_t>>& stacks, const std::vector<const Material*>& mats,
                     bool climateEnabled);

// Water ramp: 256 RGB samples over log2 depth [lo, hi] (lo = log2 0.01).
struct Ramp { float lo = 0, hi = 1; std::array<std::array<float, 3>, 256> rgb{}; };
Ramp buildRamp(const Material& m);
// Shader-equivalent ramp colour for an interpolated linear depth (u = saturate((log2 d - lo)/(hi - lo)), 0 for d <= 0),
// with linear filtering between samples.
std::array<float, 3> rampColour(const Ramp& r, float depthMetres);

// Purpose: one style-58 ground tile ready for VkGround (ground_gpu.hpp), built once on core's ground worker.
// Contract: iOS-small GPU form (rule 2026-12-10): 8-byte vertices (SNORM tile x, y in the quant box; half-float depth
// metres), UInt16 indices per mesh draw (vertexOffset per draw), R8 raster of stack indices (row 0 north), RG8 climate
// (r = attr 153, g = attr 154; empty = climate off), RGBA8 palette (Palette layout), 256 x 1 RGBA8 water ramp.
// Only raster-material meshes (id < 256) are kept; direct-material meshes are skipped (hidden ones per key 11; visible
// direct materials are not drawn yet, OURS, counted in skippedDirect).
// Item 5b L2 (hill shading): nx, ny = the vertex's smooth-group terrain normal packed like DaVinci ground (0x1b65f420c):
// half2 p = 0.5 + 0.2812623 * N.xy / (1 + N.z), N in the un-bent tile frame (x east, y north, z up). 12 bytes (iOS also
// carries a half2 normal per ground vertex).
struct GroundVertex { std::int16_t x, y; std::uint16_t depth, pad; std::uint16_t nx, ny; };
static_assert(sizeof(GroundVertex) == 12, "12-byte ground vertex");
// Apple's ground smooth normals (Codex light summary lines 5-7, VectorKit 24B156 0x1b65fe608..0x1b65ff274) for one indexed mesh:
// per triangle F = cross(B - A, C - A) (invalid when dot(F, F) < 1e-12); at each vertex the incident faces split into smooth
// groups wherever two edge-adjacent faces differ by more than 4.5 degrees or one is invalid; a group's normal = the sum of its
// raw crosses plus every other group at that vertex whose summed normal is within 3 degrees (bias 0.95), +Z when the squared
// length <= 1e-9. Each (vertex, group) becomes its own output vertex. xyz = 3 floats per input vertex (tile units).
struct SmoothNormals {
    std::vector<std::uint32_t> source;              // output vertex -> input vertex
    std::vector<std::array<float, 3>> normal;       // output vertex normal
    std::vector<std::uint32_t> indices;             // triangles on output vertices
};
SmoothNormals smoothNormals(const std::vector<float>& xyz, const std::vector<std::uint32_t>& indices);
// half2 packing of a unit normal (see GroundVertex).
void packNormal(const std::array<float, 3>& n, std::uint16_t& nx, std::uint16_t& ny);
// VectorKit 24B156 groundSettings.json groundElevationScale (14, 9, 7, 5, 3.25, 2.5, 1.5, 1.4, 1.35, 1.3, 1.25 x5, 1.15, 1 ...
// at levels 1..20) lerped at a continuous zoom (ElevationLogic 0x1b655b5dc).
float groundElevationScale(double zoom);
// Style-79 polar cap vertex (item 5c): ECEF position as SNORM16 in the tile's box (GroundTile::box), raster texture coordinate
// as UNORM16 (cube-face mapping, buildPoleTile), half-float depth metres. OURS: 16-bit box quantisation (~9 m steps on a
// 560 km cap cell, invisible at globe zooms) where GeoServices keeps float metres.
struct PoleVertex { std::int16_t x, y, z, w; std::uint16_t u, v; std::uint16_t depth, pad; };
static_assert(sizeof(PoleVertex) == 16, "16-byte pole vertex");
// Pole tiles share VkGround with style-58 tiles under TileKey{kPoleKeyBase + face, x, y} (style-58 levels stay < 64).
constexpr int kPoleKeyBase = 64;
struct GroundTile {
    std::vector<GroundVertex> vertices;
    std::vector<std::uint16_t> indices;
    struct Draw { std::uint32_t firstIndex = 0, indexCount = 0; std::int32_t vertexOffset = 0; };
    std::vector<Draw> draws;
    float quant[4] = {0.5f, 0.5f, 0.5f, 0.5f};   // tile = q * quant.xy + quant.zw (tile units, y up = north)
    int rasterW = 0, rasterH = 0; std::vector<std::uint8_t> raster;
    int climateW = 0, climateH = 0; std::vector<std::uint8_t> climate;
    int paletteW = 0, paletteH = 0; std::vector<std::uint8_t> palette;
    bool hasRamp = false; float rampLo = 0, rampHi = 1;
    std::array<std::uint8_t, 256 * 4> ramp{};
    std::size_t skippedDirect = 0, missingMaterials = 0, depthVertices = 0, normalSplits = 0;
    // Style-79 pole tile (buildPoleTile): vertices are in poleVertices, box = ECEF centre (0..2) + half extents (3..5) metres.
    bool ecef = false;
    std::vector<PoleVertex> poleVertices;
    double box[6] = {};
    std::size_t gpuBytes() const {
        return vertices.size() * sizeof(GroundVertex) + poleVertices.size() * sizeof(PoleVertex) + indices.size() * 2 +
               raster.size() + climate.size() + palette.size() + ramp.size();
    }
};
// DvMt asset bodies arrive gzip-compressed (magic 1f 8b, tmp/ground-mat/fetch.py); returns the bytes unchanged otherwise.
// Throws Error on a corrupt gzip stream or an inflated size over 16 MB.
std::vector<std::uint8_t> gunzipIfNeeded(std::vector<std::uint8_t> body);
// Material ids the tile's chapter-155 raster references (fetch these DvMt assets before buildGroundTile).
std::vector<std::uint64_t> groundMaterialIds(const std::uint8_t* vmp4, std::size_t size);
// Decodes the tile (chapters 100 indexed + depth, 155, 154) and builds palette + ramp. material(id) = resolved material or
// nullptr (missing asset: skipped like an unloaded material). Throws on malformed tiles.
GroundTile buildGroundTile(const std::uint8_t* vmp4, std::size_t size, const std::function<const Material*(std::uint64_t)>& material);
// Purpose: one style-79 polar cap cell (item 5c, owner "do al" list) for VkGround. APPLE (Codex summary 2026-12-17 lines 24-31,
// tmp/codex-globe-light-summary.md; layout tmp/codex-ecef-layout-answer.md): level-3 cube cells x, y in {3, 4} of face 2
// (north) / 5 (south); ch100 in ECEF metres (dv3d mode 1); ch155 raster, same palette/ramp path as style 58, no climate.
// Texture coordinate (0x1b65f3b24/3e64): XYZ = P / (a, a, b); face 2 q = (-X/Z, -Y/Z), face 5 q = (-Y/Z, -X/Z);
// S(t) = t >= 0 ? sqrt(1 + 3t)/2 : 1 - sqrt(1 - 3t)/2; uv = (8 S(q.x) - x, 1 - (8 S(q.y) - y)).
// Verification: real s79 cells decode to Codex's counts/bounds (tmp/poles/ecef_probe); on-device UNVERIFIED.
GroundTile buildPoleTile(const std::uint8_t* vmp4, std::size_t size, int face, int x, int y,
                         const std::function<const Material*(std::uint64_t)>& material);
}  // namespace iosmaps::core::ground
