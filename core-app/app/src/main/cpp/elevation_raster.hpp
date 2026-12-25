#pragma once
// elevation_raster — iOS terrain elevation raster of a style-58 tile (chapter 101), used to put labels and pins on the
// raised ground (terrain-on step 3, owner 2026-12-20 "Yes" to adding the elevation tiles).
//
// iOS source (VectorKit 24B156, REA session engine-stage123/vectorkit, evidence er-*.json, journal 2026-12-21):
//  - md::DaVinciElevationRasterLayerDataSource::createLayerData 0x1b6a12d30 reads the decoded chapter fields (+0xb48 i16,
//    +0xb4a i16, +0xb4c tile metres, +0xb50 bits, +0xb54 PNG length, +0xb58 PNG bytes), decodes the PNG with
//    md::ElevationRaster::decodePngElevationRaster 0x1b6a1b46c (PNG signature, one grey channel), and stores
//    scale = (first - second) / 2^(bits-1) and offset = second  -> metres = offset + sample * scale.
//  - md::ElevationRaster::elevationInMetersAtWorldPoint 0x1b6605258: u = world x in tile 0..1 (outside -> no value),
//    px = u * (W-1), py = (1 - v) * (H-1) with v = world y (up) in tile, so row 0 is the north edge. Sampler 2 (labels,
//    PointLabelFeature::labelPointWithElevationUpdate 0x1b6a59b7c) = weighted four-neighbour (bilinear) sample.
// Wire layout (Codex/lev spec, verified on Amsterdam z15-17 tiles 2026-12-01, tmp/spr-re/RESULT.md): u32 version (16),
// i16 first, i16 second, f32 tile metres, u16 bits (16), u32 PNG length, PNG at byte 18 (64 x 64 grey 16-bit).
// Which wire i16 is iOS's "first" was settled by the host probe tmp/bldgbase/elevprobe.cpp (see the .cpp header).
#include <cstddef>
#include <cstdint>
#include <vector>

namespace iosmaps::core {
struct ElevationRaster {
    std::uint32_t width = 0, height = 0;
    float scale = 0, offset = 0;        // metres = offset + sample * scale
    std::vector<std::uint16_t> samples; // row-major, row 0 = north edge
    bool valid() const { return width >= 2 && height >= 2 && samples.size() == std::size_t{width} * height; }
    // Bilinear (iOS sampler 2) at tile-local u (east) / v (north, y up) in [0,1]; false outside the tile.
    bool metresAt(float u, float v, float& metres) const;
};
// Decodes an unwrapped chapter-101 payload (readTileChapter output). Returns false (raster left invalid) when the
// chapter is malformed or the PNG is not 8/16-bit single-channel non-interlaced.
bool decodeElevationChapter(const std::uint8_t* data, std::size_t size, ElevationRaster& out);
// A grey PNG of 8 or 16 bits as numbers, rows from the top (also the flat areas of the satellite height tiles, sat_heights.cpp).
bool decodeGreyPng(const std::uint8_t* data, std::size_t size, std::uint32_t& width, std::uint32_t& height, std::vector<std::uint16_t>& out);
// Header numbers as read (for the probe / logs).
struct ElevationHeader { std::uint32_t version = 0; std::int16_t first = 0, second = 0; float tileMetres = 0; std::uint16_t bits = 0; };
bool readElevationHeader(const std::uint8_t* data, std::size_t size, ElevationHeader& header);
}  // namespace iosmaps::core
