#pragma once
// dv3d.hpp — PINE detailed street surface meshes from VMP4 tag 100 (see dv3d.cpp header for the full contract).
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace iosmaps {
struct SurfaceMesh {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> attributes;  // material style attributes (e.g. 5:19, 100:11)
    std::vector<float> triangles;                                     // x,y triplets in tile units, y up
    std::array<float, 4> mapping{};                                   // directional texture mapping (originX, originY, dirX, dirY)
    bool has_mapping = false;
    std::vector<std::vector<float>> lines;                            // mgcl polyline strips: x,y pairs in tile units, y up
    // Purpose: preserve source elevation without changing MAP's XY representation.
    // Invocation: read_surface_meshes; Contract: one local-tile Z per XY vertex,
    // including each polyline strip; metres = local Z * z_div (this tile's header).
    // Verification: verify_surface_z host probe on retained style-58 chapters.
    std::vector<float> triangle_z;
    std::vector<std::vector<float>> line_z;
    float z_div = 1;
    // Globe ground (Claude 2026-12-17, item 5): the _readMaterials u64 id (< 256 = index into the tile's chapter-155
    // material raster, else a direct DvMt style-60 material; Codex ground answer s.3/s.4). With read_surface_meshes(...,
    // indexed = true) list-B meshes come INDEXED instead of in `triangles`: vertices x,y (tile units, y up), indices into
    // them, and depth = metres per vertex from the flags-4 depth scalar (GeoServices 0x1905f88a4..8ac4: t = float(uint32(
    // bias + q)) * scale, powf(base, t) when base > 1; absent sample = 0), empty when the tile carries no depth.
    std::uint64_t material_id = 0;
    std::vector<float> vertices, depth;
    // Indexed (non-ECEF) output only: per-vertex tile-local Z, same height() contract as triangle_z (metres / z_div). Globe
    // ground hill shading (item 5b L2) computes Apple's smooth-group normals from (x, y, Z) (Codex light summary lines 4-6).
    std::vector<float> vertex_z;
    std::vector<std::uint32_t> indices;
    // ECEF coordinate mode (style-79 polar caps, dv3d.cpp): indexed vertices are x,y,z ECEF metres in ecef_xyz instead of
    // `vertices`; indices and depth refer to them.
    bool ecef = false;
    std::vector<float> ecef_xyz;
};
// iOS 3D trees / instanced library models (Claude 2026-12-04). One instance of a DVas model placed by the ch100 tail:
// GeoServices _readDaVinci3DData -> readRenderableTransforms 0x192f95a14 (u32 n, f32 scaleMin, f32 scaleMax, u16 rotBits,
// u16 scaleBits, varuint len, gcl::gpcc point cloud) -> dequantizePointCloud 0x192f94ed8 (attr0 = 3 Euler angles
// q/(2^rotBits-1)*2pi-pi, attr1 = scale smin+q*(smax-smin)/(2^scaleBits-1), attr2 = renderable index) -> used by
// _decodeDaVinciRenderables 0x190615ebc for renderables without inline transforms. Evidence: claude-review/rea-trees.
// x, y: tile units 0..1, y up. yaw: rotation about the vertical axis in radians (attr0[0]; attr0[1..2] are ~0 for every
// tree seen, so only yaw is applied - not Apple's full quaternion). sx, sy, sz: model scale in tile units (a DVas model is
// ~1 unit tall, so height in metres = sz * tile size in metres). assetKey / materialMapKey: u64 DVas model id and the
// u64 material-map id the model's materials are chosen by.
// Purpose: preserve source placement Z for terrain-mode trees and landmarks.
// Invocation: ch100/ch147 decode. Contract: z is absolute tile-local height;
// legacy six-float transport is unchanged, with Z appended separately in NXYP/11.
// Verification: real capture decoder and wire host checks.
struct TreeInstance { std::uint64_t assetKey = 0, materialMapKey = 0; float x = 0, y = 0, yaw = 0, sx = 0, sy = 0, sz = 0, z = 0; };
// Arrow or word painted on a road (ch100 decal list): centre and size in tile units (y up), z in metres, turned by cosine / sine; slopeX / slopeY =
// metres the road rises over the width and the height (0 from the decoder, core-app road_decal.cpp fills them).
struct RoadDecal { std::uint64_t material = 0; float x = 0, y = 0, z = 0, cosine = 1, sine = 0, width = 0, height = 0, slopeX = 0, slopeY = 0; };
struct TreeResult { std::vector<TreeInstance> instances; std::vector<RoadDecal> decals; std::string error; std::uint32_t points = 0, renderables = 0; };
// Decoded tag-100 chapter bytes (compression byte already removed). Throws DecodeError on malformed input.
// trees (optional): filled with the ch100 instanced library models; a decode failure sets trees->error and keeps the
// surface meshes.
std::vector<SurfaceMesh> read_surface_meshes(const std::uint8_t* data, std::size_t size, TreeResult* trees = nullptr,
                                             bool indexed = false);
}  // namespace iosmaps
