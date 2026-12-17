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
    bool visible = true;     // key 11 (see header: inferred)
    bool tinted = false;
    std::array<std::array<float, 3>, 4> tint{};   // hot, cold, wet, dry: dHue deg, dSat, dVal
    bool ramp = false;
    std::vector<std::pair<float, std::array<float, 3>>> knots;   // depth metres ascending, rgb 0..1
};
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
struct GroundVertex { std::int16_t x, y; std::uint16_t depth, pad; };
static_assert(sizeof(GroundVertex) == 8, "8-byte ground vertex");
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
    std::size_t skippedDirect = 0, missingMaterials = 0, depthVertices = 0;
    std::size_t gpuBytes() const {
        return vertices.size() * sizeof(GroundVertex) + indices.size() * 2 + raster.size() + climate.size() + palette.size() + ramp.size();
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
}  // namespace iosmaps::core::ground
