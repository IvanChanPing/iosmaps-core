#pragma once
// satellite — Satellite map mode support (item 13 prerequisite for Flyover). Ported from the phone-confirmed old test app
// (iosmaps-native-test SatelliteTiles.java + NativeTileClient.fetchSatellite, 2026-12-05 "It's good"):
//  - manifest style-7 record with scale 1, size 2 (gspe11 /tile), its version and covered zooms (apple_tiles.hpp);
//  - GET <base>?style=7&size=2&scale=1&v=<ver>&z=&x=&y= signed with the CDN accessKey (apple::satelliteRequest);
//  - body = JPEG (512 x 512 seen) or exactly 4 bytes = EMPTY (iOS RasterTileResourceDecoder 0x1b723fb88 four-byte branch;
//    createLayerData records the parent: an empty tile draws its parent's image);
//  - level = the highest covered zoom <= the wanted data level (satelliteLevelFor floor rule).
// Decode: Android NDK AImageDecoder (API 30+, minSdk 31) to RGBA8888 (iOS converts to RGB5551; OURS RGBA8, labelled).
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace iosmaps::core { struct HeightRaster; }
namespace iosmaps::core::satellite {
// City light photos (style 33) share the satellite containers under TileKey{kNightKeyBase + z, x, y}; map squares stay < 64, poles are 66 / 69.
constexpr int kNightKeyBase = 128, kNightMaxZoom = 7;
// Height tiles (style 92, sat_heights.hpp) likewise under TileKey{kHeightKeyBase + z, x, y}; such an Image has `heights` instead of a picture.
constexpr int kHeightKeyBase = 192, kHeightMinZoom = 7;
// Shaded ground of the hiking map (style 83, hiking.hpp) under TileKey{kShadeKeyBase + z, x, y}; then `block` = 8 and rgba holds packed ASTC 8x8 blocks.
constexpr int kShadeKeyBase = 256;
struct Image { int width = 0, height = 0, block = 0; std::vector<std::uint8_t> rgba; bool empty = false; std::shared_ptr<const HeightRaster> heights{}; };
// JPEG (any image AImageDecoder reads) -> RGBA8 rows top to bottom; a 4-byte body -> empty = true. Throws on failure.
// keepAlpha: the picture's own see-through part instead of 255 (road_decal.hpp).
Image decode(const std::uint8_t* data, std::size_t size, bool keepAlpha = false);
// Highest covered zoom <= z in the bit mask (bit z = covered); the lowest covered zoom if none is <= z; -1 if none.
int levelFor(std::uint32_t zooms, int z);
}  // namespace iosmaps::core::satellite
