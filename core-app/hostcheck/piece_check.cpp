// SCRIPTLOOKUP_OK: same shape as fade_check.cpp beside it (plain asserts, exit code), no library used
// A piece of a tile draws only its own part (cpp/piece_blocks.hpp): nothing that touches the piece may be left out, and most of the rest is.
#include "../app/src/main/cpp/piece_blocks.hpp"
#include <array>
#include <cstdio>
#include <map>
#include <random>
using namespace iosmaps::core;
struct V { std::int16_t x, y, nx, ny; };
struct C { std::uint32_t first, count, vertexOffset; };
struct M { std::vector<V> vertices; std::vector<std::uint32_t> indices; std::vector<C> chunks; std::vector<std::int16_t> heights; };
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
    // Sorting by place keeps every triangle, corner for corner, inside its chunk and inside the sorted range.
    const auto count = [&](std::uint32_t a, std::uint32_t z) { std::map<std::array<std::uint32_t, 3>, int> n; for (auto i = a; i < z; i += 3) ++n[{m.indices[i], m.indices[i + 1], m.indices[i + 2]}]; return n; };
    const std::uint32_t half = m.chunks[1].first, all3 = std::uint32_t(m.indices.size()), cut = half + 3000; const auto old = m.indices; const auto one = count(0, half), two = count(half, cut);
    PieceBlocks::sort(m, 0, cut);
    if (count(0, half) != one || count(half, cut) != two || !std::equal(old.begin() + cut, old.end(), m.indices.begin() + cut)) ++bad, std::puts("sorting lost or moved a triangle");
    if (old == m.indices) ++bad, std::puts("nothing was sorted");
    PieceBlocks::sort(m, cut, all3);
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
    // The view: every triangle that touches the ground in sight is drawn, with and without a piece, also across the date line.
    for (int n = 0; n < 300; ++n) {
        const double z = 12 + r() % 600 / 100., ppw = 256 * std::exp2(z) * 3, N = 4096, cx = (key.x + (r() % 1000) / 1000.) / N, cy = (key.y + (r() % 1000) / 1000.) / N, reach = 700, pad = .002;
        const double x0 = cx * N - key.x - reach / ppw * N, x1 = x0 + 2 * reach / ppw * N, y1 = 1 - (cy * N - key.y) + reach / ppw * N, y0 = y1 - 2 * reach / ppw * N;
        const TileKey piece{13, key.x * 2 + 1, key.y * 2}; bool have = n % 2 && PieceBlocks::square(key, piece, quant, pad, pad, box);
        const bool cut = PieceBlocks::view(key, cx + (n % 3) - 1, cy, reach, reach, ppw, quant, pad, pad, have, box); if (have && !cut) ++bad;
        std::vector<char> seen(m.indices.size(), !cut);
        if (cut) for (const auto& c : m.chunks) b.each(c.first, c.first + c.count, box, [&](std::uint32_t f, std::uint32_t k) { std::fill(seen.begin() + f, seen.begin() + f + k, 1); });
        for (std::uint32_t i = 0; i < m.indices.size(); i += 3) { double X0 = 2, X1 = -2, Y0 = 2, Y1 = -2; const std::uint32_t off = i < m.chunks[1].first ? 0 : m.chunks[1].vertexOffset;
            for (int k = 0; k < 3; ++k) { const auto& v = m.vertices[off + m.indices[i + k]]; const double x = v.x / 32767. * .5 + .5, y = v.y / 32767. * .5 + .5; X0 = std::min(X0, x); X1 = std::max(X1, x); Y0 = std::min(Y0, y); Y1 = std::max(Y1, y); }
            const bool inPiece = !have || (X1 >= .5 && X0 <= 1 && Y1 >= .5 && Y0 <= 1);
            if (inPiece && X1 >= x0 && X0 <= x1 && Y1 >= y0 && Y0 <= y1 && !seen[i]) ++bad; }
    }
    // The cells the camera sees (view_cells.rs): every triangle in one of them is drawn, the far rest is not.
    std::size_t cellDrawn = 0, cellAll = 0;
    for (int n = 0; n < 300; ++n) {
        std::uint64_t cells = 0; for (int k = 0; k < 1 + n % 9; ++k) cells |= 1ull << (r() % 64);
        const double pad = n % 2 ? .004 : 0; const PieceBlocks::Seen in(cells, quant, pad, pad); std::vector<char> seen(m.indices.size());
        for (const auto& c : m.chunks) b.each(c.first, c.first + c.count, nullptr, in, [&](std::uint32_t f, std::uint32_t k) { std::fill(seen.begin() + f, seen.begin() + f + k, 1); cellDrawn += k; });
        cellAll += m.indices.size();
        for (std::uint32_t i = 0; i < m.indices.size(); i += 3) { const std::uint32_t off = i < m.chunks[1].first ? 0 : m.chunks[1].vertexOffset;
            for (int k = 0; k < 3 && !seen[i]; ++k) { const auto& v = m.vertices[off + m.indices[i + k]];
                for (int e = 0; e < 4; ++e) { const int cx = int((v.x / 65534. + .5 + (e & 1 ? pad : -pad) + .125) * 6.4), cy = int((v.y / 65534. + .5 + (e & 2 ? pad : -pad) + .125) * 6.4);
                    if (cells >> (8 * cy + cx) & 1) { ++bad; break; } } } }
    }
    if (cellDrawn * 2 > cellAll) ++bad, std::puts("the cells cut too little");
    const double share = double(drawn) / 3 / double(all); std::printf("piece blocks: %d faults, %.1f %% of the corner points drawn\n", bad, 100 * share);
    return bad || share > .5 ? 1 : 0;
}
