#pragma once
// vertex_pool — Apple's VMP4 vertex chapter (tag 20) -> x,y points per shape, with curves flattened the way iOS does.
// Written fresh 2026-12-10 from the facts in projects/iosmaps-core/JOURNAL.md "FACTS SPEC" (Apple GeoServices 24B156
// decodeVertices and geo::codec::_createLOD / lineArcSplineFlatten / quadraticBezierFlatten; numbers are Apple's).
// Verification: the CI host check decodes real Apple tiles with this and with slice 1's earlier copy and requires
// bit-identical output.
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace iosmaps::core {
struct DecodeError : std::runtime_error { using std::runtime_error::runtime_error; };

// Reads one decompressed chapter: MSB-first bit fields and byte-aligned base-128 integers.
class BitReader {
public:
    BitReader(const std::uint8_t* data, std::size_t size);
    std::uint32_t bits(unsigned width);   // 0..32 bits
    std::uint32_t varuint();              // byte-aligned, at most 10 bytes, low 32 bits kept
    std::uint64_t varuint64();            // full tag31 shield kind, checked unsigned LEB128 representation
    std::size_t bitPosition() const { return at_; }
private:
    const std::uint8_t* data_;
    std::size_t bitCount_;
    std::size_t at_ = 0;                  // next bit
};

struct ShapeRange { std::uint32_t start = 0, count = 0; };   // in points
struct ShapePool {
    std::vector<float> xy;                // x,y pairs in tile units
    std::vector<ShapeRange> shapes;
    // Road point heights in metres, one per xy point (style-66 DaVinci centre-line roads), empty when the chapter has none.
    // GeoServices 24B156 decodeVerticesAfterPreamble 0x192f91d94 tail; a shape without heights (Apple FLT_MAX) gets 0, as
    // md::drape 0x1b69dd4fc passes 0 for a missing point. curvesWithHeights: heights present on a curved chapter (not mapped).
    std::vector<float> z;
    bool curvesWithHeights = false;
    // Curves pool only: per original point the index inside its smoothed shape where it lands (a control point: where its curve
    // starts), originShapes = the shapes before smoothing. GeoServices lineArcSplineFlatten 0x192f933b8 + _createLOD 0x192f90dfc.
    // Traffic tiles count original points (traffic.hpp).
    std::vector<std::uint32_t> origin;
    std::vector<ShapeRange> originShapes;
};

// fine = the tile's zoom is above 14 (curves flattened to 1/4096 of the tile there, else 1/1024).
ShapePool readVertexChapter(const std::uint8_t* data, std::size_t size, bool fine);
}  // namespace iosmaps::core
