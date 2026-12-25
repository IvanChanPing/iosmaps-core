#pragma once
// Purpose: a piece of a tile (fading, or standing in for a smaller one) draws only its own part of the tile. The graphics chip runs every corner
// point it is given, whatever the clip: on the phone 20+ fading pieces gave 7.6 million corner points a picture at zoom 14, 0.9 without (2026-12-25).
// The index list is cut into blocks of kTriangles with the box around each; blocks outside the piece are skipped, neighbours stay one draw.
// Invocation: build() on the local worker once the triangles are final (core.cpp localWorker); each() in VkRenderer's draw loop.
// Contract: no triangle that touches the piece is ever left out (the caller widens the square by the line width); order and geometry never change.
// A mesh without blocks draws whole, as before. OURS: block size and joined gaps. Verification: hostcheck/piece_check.cpp, tools-notes/hostmap.
#include "camera.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>
namespace iosmaps::core {
struct PieceBlocks {
    static constexpr std::uint32_t kIndices = 3 * 128, kJoin = 2;   // a gap of up to kJoin blocks is drawn along: cheaper than one more draw
    struct Box { std::int16_t x0, y0, x1, y1; };
    std::vector<Box> boxes;                                         // box i = indices [i * kIndices, (i + 1) * kIndices)
    template <class Mesh> void build(const Mesh& mesh) {   // Mesh = TileMesh (mesh.hpp holds one of these)
        constexpr std::int16_t lo = std::numeric_limits<std::int16_t>::min(), hi = std::numeric_limits<std::int16_t>::max();
        boxes.assign((mesh.indices.size() + kIndices - 1) / kIndices, Box{hi, hi, lo, lo});
        for (const auto& c : mesh.chunks) for (std::size_t i = c.first; i < std::size_t(c.first) + c.count; ++i) {
            const auto& v = mesh.vertices[std::size_t(c.vertexOffset) + mesh.indices[i]]; auto& b = boxes[i / kIndices];
            b.x0 = std::min(b.x0, v.x); b.y0 = std::min(b.y0, v.y); b.x1 = std::max(b.x1, v.x); b.y1 = std::max(b.y1, v.y); }
    }
    // The square `region` of tile `key` in the vertices' own numbers, widened by padX/padY tile units; false = the piece is the whole tile.
    static bool square(const TileKey& key, const TileKey& region, const float quant[4], double padX, double padY, float out[4]) {
        const int depth = region.z - key.z;
        if (depth <= 0 || !(quant[0] != 0) || !(quant[1] != 0) || !std::isfinite(padX) || !std::isfinite(padY)) return false;
        const double s = std::exp2(depth), x = region.x - key.x * s, y = region.y - key.y * s;   // rows count south, the mesh's y north
        const double a = ((x / s - padX) - quant[2]) / quant[0] * 32767, b = (((x + 1) / s + padX) - quant[2]) / quant[0] * 32767;
        const double c = ((1 - (y + 1) / s - padY) - quant[3]) / quant[1] * 32767, d = ((1 - y / s + padY) - quant[3]) / quant[1] * 32767;
        out[0] = float(std::min(a, b) - 2); out[1] = float(std::min(c, d) - 2); out[2] = float(std::max(a, b) + 2); out[3] = float(std::max(c, d) + 2);
        return true;
    }
    // Calls draw(first, count) for the stretches of [first, end) with something in `box`.
    template <class Draw> void each(std::uint32_t first, std::uint32_t end, const float box[4], Draw&& draw) const {
        std::uint32_t from = 0, to = 0;   // the open stretch
        for (std::uint32_t i = first / kIndices; i * kIndices < end; ++i) {
            const auto& b = boxes[i];
            if (b.x0 > box[2] || b.x1 < box[0] || b.y0 > box[3] || b.y1 < box[1]) continue;
            const std::uint32_t a = std::max(first, i * kIndices), z = std::min(end, (i + 1) * kIndices);
            if (to > from && a <= to + kJoin * kIndices) { to = z; continue; }
            if (to > from) draw(from, to - from);
            from = a; to = z;
        }
        if (to > from) draw(from, to - from);
    }
};
} // namespace iosmaps::core
