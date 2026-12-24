#pragma once
// road_decal — arrows and words painted on roads (STOP, ONLY, BUS, turn arrows, bikes) of Apple's detailed streets (style 58, chapter 100).
// APPLE (VectorKit 24B156 DaVinciDecalBuilder::buildBatch 0x1b6b72c0c): a decal has a centre, a rotation, a size and a DvMt material; its picture
// is laid on the road with u = x / width + 0.5, v = 0.5 - y / height in the turned frame. The materials show them from style zoom 18.
// OURS: the pictures are plain white shapes, so they are drawn as triangles with the other street paint instead of as textures.
#include <cstdint>
#include <map>
#include <memory>
#include <vector>
#include "../../../../../renderer-core/dv3d.hpp"
#include "mesh.hpp"
namespace iosmaps::core {
struct DecalShape { std::vector<float> xy; std::vector<std::uint32_t> triangles; };   // -0.5 .. 0.5 across and up, triples of points
DecalShape decalShape(const std::uint8_t* alpha, std::size_t width, std::size_t height);   // empty = nothing painted
// Height and slope of the road under each decal (z, slope), a finger's width above it so that the raised road does not hide it.
void layDecals(std::vector<RoadDecal>& decals, const std::vector<SurfaceMesh>& surfaces);
// Adds the mesh's decals whose shape is known as street areas, one per material; false = none. After saving: the file keeps the list, not these.
bool addRoadDecals(TileMesh& mesh, const std::map<std::uint64_t, std::shared_ptr<const DecalShape>>& shapes);
}  // namespace iosmaps::core
