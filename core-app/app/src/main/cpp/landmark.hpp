#pragma once
// landmark — iOS 3D landmark models (item 13, owner 2026-12-17 "col buildins in 3d"), ported from the phone-verified old
// test app (iosmaps-native-test main 05be239: tile_wire.cpp read_landmarks, native_jni.cpp buildMesh, TreeAssets.java
// baseColour / firstTexture / atlas). APPLE facts (TREES_JOURNAL 2026-12-04, memory reference_apple_landmark_textures_astc):
//  - style-73 chapter 147 = u32 version, u16 renderable count, records: u8 flags, bit0 asset (u64 if version >= 0x11 else
//    u32) + key2 material map (u64 if version > 0x14 else u16) | else u16 local mesh, bit1 u64 feature id, bit4 u8, bit2 u16
//    count (else 1), bit3 inline transforms count x (10 f32: x, y, z, sx, sy, sz, qx, qy, qz, qw; + u16 if version >= 0x14).
//    Tile units, y up; scale = tile units per model unit (CN Tower ~1/1223 m at z15). Only kind-8 DVas models are placed.
//  - models: style-59 asset GET <endpoint>/<u64>/<version>?style=59&preflight=2 (signed like DvMt); renderer-core dvas.cpp.
//  - DvMt: sheet key 8 (kind 0 RGBA / kind 7 RGB) = base colour; texture table texture 0 = ASTC 8x8 file (diffuse).
// OURS (labelled, from the old app): always LOD 0; textured parts without a colour are white, untextured grey 0x808080;
// light = 0.83 ambient + 0.51 sun lambert towards ENU (-0.35, 0.45, 0.82) (landmark.vert); models stand on z = 0.
#include "../../../../../renderer-core/dv3d.hpp"
#include "../../../../../renderer-core/dvas.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace iosmaps::core::landmark {
// Chapter-147 payload -> placed landmark instances (kind-8 models with inline transforms). Throws iosmaps::DecodeError.
std::vector<iosmaps::TreeInstance> readLandmarks(const std::uint8_t* data, std::size_t size);
// DvMt material bytes: sheet base colour key 8 at `zoom` (ARGB), or `fallback`; texture 0 when it is an ASTC 8x8 file.
std::uint32_t baseColour(const std::vector<std::uint8_t>& dvmt, int zoom, std::uint32_t fallback);
std::vector<std::uint8_t> firstTexture(const std::vector<std::uint8_t>& dvmt);
// DvMt ids of every part bound to material map `map` (all LODs), in first-use order; empty if the model has no such map.
std::vector<std::uint64_t> modelMaterials(const iosmaps::DvasModel&, std::uint64_t map);

// 28-byte vertex (native_jni.cpp buildMesh): f32 x,y,z model units (z up), snorm8 normal + textured flag (127/0),
// unorm8 rgba colour, f32 atlas u,v.
struct Vertex { float x, y, z; std::int8_t nx, ny, nz, tex; std::uint8_t r, g, b, a; float u, v; };
static_assert(sizeof(Vertex) == 28, "28-byte landmark vertex");
struct Model {
    std::vector<Vertex> vertices;          // parts bound to the map only, each corner once
    std::vector<std::uint32_t> indices;    // triangles
    float lo[3]{}, hi[3]{};                // box around all of it, model units
    std::vector<std::uint8_t> atlas;       // ASTC 8x8 file (16-byte header + blocks), empty = untextured
    int atlasW = 0, atlasH = 0;
    std::size_t textured = 0, parts = 0;
    std::size_t gpuBytes() const { return vertices.size() * sizeof(Vertex) + indices.size() * (vertices.size() > 65535 ? 4 : 2) + (atlas.size() > 16 ? atlas.size() - 16 : 0); }
};
// materialIds[i] / argb[i] / textures[i] (ASTC file or empty) for each id of modelMaterials. Throws on a model that binds
// nothing for `map`.
// lod: DVas level of detail (0 = most detailed, clamped to the model's last level). Trees use 0..2 (step 5).
Model buildModel(const iosmaps::DvasModel&, std::uint64_t map, const std::vector<std::uint64_t>& materialIds,
                 const std::vector<std::uint32_t>& argb, std::vector<std::vector<std::uint8_t>> textures, int lod = 0);
// Terrain-on step 5 (trees): the model key's material-map half carries the level of detail in its top two bits (map ids are
// 0x1104..., so bits 62-63 are always 0). Landmarks use level 0, so their keys are unchanged.
inline std::uint64_t lodMap(std::uint64_t map, int lod) { return map | (std::uint64_t(lod & 3) << 62); }
inline std::uint64_t mapOf(std::uint64_t key) { return key & ((std::uint64_t(1) << 62) - 1); }
inline int lodOf(std::uint64_t key) { return int(key >> 62); }
}  // namespace iosmaps::core::landmark
