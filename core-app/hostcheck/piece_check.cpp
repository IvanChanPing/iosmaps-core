// SCRIPTLOOKUP_OK: same shape as fade_check.cpp beside it (plain asserts, exit code), no library used
// A piece of a tile draws only its own part (cpp/piece_blocks.hpp): nothing that touches the piece may be left out, and most of the rest is.
#include "../app/src/main/cpp/piece_blocks.hpp"
#include <cstdio>
#include <random>
using namespace iosmaps::core;
struct V { std::int16_t x, y, nx, ny; };
struct C { std::uint32_t first, count, vertexOffset; };
struct M { std::vector<V> vertices; std::vector<std::uint32_t> indices; std::vector<C> chunks; };
int main() {
    std::mt19937 r(7); M m; int bad = 0; std::size_t drawn = 0, all = 0;
    // 40000 small triangles in runs of neighbours, like streets, in two index domains
    for (int d = 0; d < 2; ++d) {
        const auto base = std::uint32_t(m.vertices.size()); m.chunks.push_back({std::uint32_t(m.indices.size()), 0, base}); int x = 0, y = 0;
        for (int t = 0; t < 20000; ++t) {
            if (t % 300 == 0) x = int(r() % 60000) - 30000, y = int(r() % 60000) - 30000;
            x = std::clamp(x + int(r() % 200) - 100, -32000, 32000); y = std::clamp(y + int(r() % 200) - 100, -32000, 32000);
            for (int k = 0; k < 3; ++k) { m.indices.push_back(std::uint32_t(m.vertices.size()) - base); m.vertices.push_back({std::int16_t(x + int(r() % 90)), std::int16_t(y + int(r() % 90)), 0, 0}); }
        }
        m.chunks.back().count = std::uint32_t(m.indices.size()) - m.chunks.back().first;
    }
    PieceBlocks b; b.build(m); const float quant[4] = {.5f, .5f, .5f, .5f}; const TileKey key{12, 1205, 1539}; float box[4];
    if (PieceBlocks::square(key, key, quant, 0, 0, box)) ++bad, std::puts("the whole tile must not be cut");
    for (int n = 0; n < 200; ++n) {
        const int dz = 1 + int(r() % 4); const TileKey piece{12 + dz, (key.x << dz) + std::uint32_t(r() % (1u << dz)), (key.y << dz) + std::uint32_t(r() % (1u << dz))}; const double pad = n % 2 ? .01 : 0;
        if (!PieceBlocks::square(key, piece, quant, pad, pad, box)) { ++bad; continue; }
        const double s = std::exp2(dz), x0 = (piece.x - key.x * s) / s - pad, x1 = x0 + 1 / s + 2 * pad, y1 = 1 - (piece.y - key.y * s) / s + pad, y0 = y1 - 1 / s - 2 * pad;
        const std::uint32_t from = r() % 5000 * 3, to = std::uint32_t(m.indices.size()) - r() % 5000 * 3; std::vector<char> seen(m.indices.size());
        for (const auto& c : m.chunks) { const auto a = std::max(from, c.first), e = std::min(to, c.first + c.count); if (a < e) b.each(a, e, box, [&](std::uint32_t f, std::uint32_t k) {
            if (f < a || f + k > e || f % 3 || k % 3) ++bad; for (std::uint32_t i = f; i < f + k; ++i) { if (seen[i]) ++bad; seen[i] = 1; } drawn += k; }); }
        for (std::uint32_t i = from; i < to; i += 3) { ++all; double X0 = 2, X1 = -2, Y0 = 2, Y1 = -2; const std::uint32_t off = i < m.chunks[1].first ? 0 : m.chunks[1].vertexOffset;
            for (int k = 0; k < 3; ++k) { const auto& v = m.vertices[off + m.indices[i + k]]; const double x = v.x / 32767. * .5 + .5, y = v.y / 32767. * .5 + .5; X0 = std::min(X0, x); X1 = std::max(X1, x); Y0 = std::min(Y0, y); Y1 = std::max(Y1, y); }
            if (X1 >= x0 && X0 <= x1 && Y1 >= y0 && Y0 <= y1 && !seen[i]) ++bad; }
    }
    const double share = double(drawn) / 3 / double(all); std::printf("piece blocks: %d faults, %.1f %% of the corner points drawn\n", bad, 100 * share);
    return bad || share > .5 ? 1 : 0;
}
