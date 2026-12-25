#pragma once
// Purpose: a piece of a tile (fading, or standing in for a smaller one) draws only its own part of the tile. The graphics chip runs every corner
// point it is given, whatever the clip: on the phone 20+ fading pieces gave 7.6 million corner points a picture at zoom 14, 0.9 without (2026-12-25).
// The index list is cut into blocks of kTriangles with the box around each; blocks outside the piece are skipped, neighbours stay one draw.
// Invocation: preparePieces (mesh.cpp) on the local worker once the triangles are final; each() in VkRenderer's draw loop.
// Contract: no triangle that touches the piece is ever left out (the caller widens the square by the line width); build() and each() change neither order nor geometry.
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
    static constexpr float kRim = .125f;                            // view_cells.rs RIM: the 8 x 8 cells reach that far over the tile's edges
    std::vector<Box> boxes;                                         // box i = indices [i * kIndices, (i + 1) * kIndices)
    float low = 0, high = 0;                                        // lowest and highest street of the tile, in units of heightMetres
    template <class Mesh> void build(const Mesh& mesh) {   // Mesh = TileMesh (mesh.hpp holds one of these)
        constexpr std::int16_t lo = std::numeric_limits<std::int16_t>::min(), hi = std::numeric_limits<std::int16_t>::max();
        boxes.assign((mesh.indices.size() + kIndices - 1) / kIndices, Box{hi, hi, lo, lo});
        for (const auto& c : mesh.chunks) for (std::size_t i = c.first; i < std::size_t(c.first) + c.count; ++i) {
            const auto& v = mesh.vertices[std::size_t(c.vertexOffset) + mesh.indices[i]]; auto& b = boxes[i / kIndices];
            b.x0 = std::min(b.x0, v.x); b.y0 = std::min(b.y0, v.y); b.x1 = std::max(b.x1, v.x); b.y1 = std::max(b.y1, v.y); }
        low = high = 0;
        if constexpr (requires { mesh.heights[0]; }) if (!mesh.heights.empty()) {   // two numbers per corner, the first is the height
            low = 1; high = -1;
            for (std::size_t i = 0; i < mesh.heights.size(); i += 2) { const float h = mesh.heights[i] / 32767.f; low = std::min(low, h); high = std::max(high, h); }
        }
    }
    // Puts the triangles of [first, end) in order of place (32 x 32 cells, neighbours together), so a piece of the tile finds its own in few
    // blocks. Only for a range drawn in one look: there the order does not show. A triangle stays in its chunk, and in order within its cell.
    template <class Mesh> static void sort(Mesh& mesh, std::uint32_t first, std::uint32_t end) {
        std::vector<std::uint32_t> cell, sorted, at;
        for (const auto& c : mesh.chunks) {
            const std::uint32_t a = std::max(first, c.first), z = std::min(end, c.first + c.count);
            if (z <= a || z - a <= 2 * kIndices || (z - a) % 3) continue;
            const std::uint32_t n = (z - a) / 3; std::uint32_t* index = mesh.indices.data() + a;
            cell.resize(n); at.assign(1025, 0);
            for (std::uint32_t t = 0; t < n; ++t) {
                std::int32_t x = 0, y = 0;
                for (int k = 0; k < 3; ++k) { const auto& v = mesh.vertices[std::size_t(c.vertexOffset) + index[3 * t + k]]; x += v.x; y += v.y; }
                const std::uint32_t cx = std::uint32_t(x / 3 + 32768) >> 11, cy = std::uint32_t(y / 3 + 32768) >> 11;
                std::uint32_t key = 0; for (int i = 0; i < 5; ++i) key |= (cx >> i & 1) << (2 * i) | (cy >> i & 1) << (2 * i + 1);
                cell[t] = key; ++at[key + 1]; }
            for (int i = 0; i < 1024; ++i) at[i + 1] += at[i];
            sorted.resize(3 * std::size_t(n));
            for (std::uint32_t t = 0; t < n; ++t) std::copy(index + 3 * t, index + 3 * t + 3, sorted.data() + 3 * std::size_t(at[cell[t]]++));
            std::copy(sorted.begin(), sorted.end(), index);
        }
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
    // Cuts the same square down to the ground in sight: `reach` pixels either way from the camera (tile_fade.hpp viewReach). have = `box` holds a
    // piece already, else it is made from the view alone. false = nothing of the tile is cut off and there was no piece: draw it whole.
    static bool view(const TileKey& key, double cx, double cy, double reachX, double reachY, double pixelsPerWorld, const float quant[4],
                     double padX, double padY, bool have, float box[4]) {
        if (!(quant[0] != 0) || !(quant[1] != 0) || !std::isfinite(padX) || !std::isfinite(padY) || !(pixelsPerWorld > 0)) return have;
        const double n = std::exp2(key.z), rx = reachX / pixelsPerWorld * n + padX, ry = reachY / pixelsPerWorld * n + padY;
        double x = cx * n - key.x; x -= n * std::round((x - .5) / n);   // the nearest way round the world
        const double y = 1 - (cy * n - key.y);                          // the mesh's y runs north
        if (!have && x - rx <= 0 && x + rx >= 1 && y - ry <= 0 && y + ry >= 1) return false;
        const auto q = [&](double v, int i) { return std::clamp((v - quant[2 + i]) / quant[i] * 32767, -1e6, 1e6); };
        const double a = q(x - rx, 0), b = q(x + rx, 0), c = q(y - ry, 1), d = q(y + ry, 1);
        const float v[4] = {float(std::min(a, b) - 2), float(std::min(c, d) - 2), float(std::max(a, b) + 2), float(std::max(c, d) + 2)};
        if (!have) { std::copy(v, v + 4, box); return true; }
        box[0] = std::max(box[0], v[0]); box[1] = std::max(box[1], v[1]); box[2] = std::min(box[2], v[2]); box[3] = std::min(box[3], v[3]);
        return true;
    }
    // Calls draw(first, count) for the stretches of [first, end) with something in `box`.
    template <class Draw> void each(std::uint32_t first, std::uint32_t end, const float box[4], Draw&& draw) const {
        stretches(first, end, [box](const Box& b) { return !(b.x0 > box[2] || b.x1 < box[0] || b.y0 > box[3] || b.y1 < box[1]); }, draw);
    }
    // The cells of the tile the camera sees (view_cells.rs), for each(): a block is in when it touches one of them, widened by padX/padY tile units.
    // What reaches over the rim of the cells is always in.
    struct Seen {
        std::uint64_t cells; float x[2], y[2], padX, padY;   // cell number = position * [0] + [1]
        Seen(std::uint64_t c, const float quant[4], double px, double py) : cells(c) {
            constexpr float k = 8 / (1 + 2 * kRim);
            x[0] = quant[0] / 32767 * k; x[1] = (quant[2] + kRim) * k; y[0] = quant[1] / 32767 * k; y[1] = (quant[3] + kRim) * k;
            padX = float(px) * k + .01f; padY = float(py) * k + .01f;
        }
        bool operator()(const Box& b) const {
            const float a = b.x0 * x[0] + x[1], c = b.x1 * x[0] + x[1], d = b.y0 * y[0] + y[1], e = b.y1 * y[0] + y[1];
            const float x0 = std::min(a, c) - padX, x1 = std::max(a, c) + padX, y0 = std::min(d, e) - padY, y1 = std::max(d, e) + padY;
            if (!(x0 >= 0 && y0 >= 0 && x1 < 8 && y1 < 8)) return true;
            const std::uint64_t row = (0xffu >> (7 - int(x1))) & (0xffu << int(x0)) & 0xffu;
            for (int j = int(y0); j <= int(y1); ++j) if (cells >> (8 * j) & row) return true;
            return false;
        }
    };
    // As each(), for blocks that `seen` lets through; box = null: no piece, the whole tile.
    template <class Draw> void each(std::uint32_t first, std::uint32_t end, const float* box, const Seen& seen, Draw&& draw) const {
        stretches(first, end, [box, &seen](const Box& b) { return !(box && (b.x0 > box[2] || b.x1 < box[0] || b.y0 > box[3] || b.y1 < box[1])) && seen(b); }, draw);
    }
private:
    template <class In, class Draw> void stretches(std::uint32_t first, std::uint32_t end, In&& in, Draw&& draw) const {
        std::uint32_t from = 0, to = 0;   // the open stretch
        for (std::uint32_t i = first / kIndices; i * kIndices < end; ++i) {
            const auto& b = boxes[i];
            if (!in(b)) continue;
            const std::uint32_t a = std::max(first, i * kIndices), z = std::min(end, (i + 1) * kIndices);
            if (to > from && a <= to + kJoin * kIndices) { to = z; continue; }
            if (to > from) draw(from, to - from);
            from = a; to = z;
        }
        if (to > from) draw(from, to - from);
    }
};
} // namespace iosmaps::core
