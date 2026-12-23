// transit_check — build box check of transit.cpp on real tiles: builds a style-37 tile with the real stylesheet and draws its mesh with the
// formula of map.vert (position + 2 n (half width + height.y x K)), so the picture can be put next to navcam/examples/transit_picture.rs.
// usage: transit_check sheet.styl tile.bin z x y zoom pixels out.ppm [hill]   (hill = pretend the ground is a slope, checks the heights)
// Built by hand on the box (tiles and stylesheet are Apple's and not in the repo); command: tools-notes/transit/check.sh in the project notes.
#include "transit.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
using namespace iosmaps::core;
static std::vector<std::uint8_t> file(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int main(int argc, char** a) {
    if (argc < 9) return 2;
    const auto styl = file(a[1]), tile = file(a[2]);
    std::shared_ptr<const style::Sheet> sheet = style::Sheet::parse(styl.data(), styl.size());
    const TileKey key{std::atoi(a[3]), std::uint32_t(std::atoi(a[4])), std::uint32_t(std::atoi(a[5]))};
    const int zoom = std::atoi(a[6]), size = std::atoi(a[7]);
    std::vector<transit::Ground> ground;
    if (argc > 9) {   // 0 m in the west to 100 m in the east
        auto r = std::make_shared<ElevationRaster>();
        r->width = r->height = 2; r->scale = 1; r->samples = {0, 100, 0, 100};
        ground.push_back({key, r});
    }
    transit::Stats s;
    const auto m = transit::build(tile, key, sheet, ground, s);
    const auto styled = transit::style(*m.style, zoom);
    std::printf("readable %d lines %zu unstyled %zu strips %zu raised %zu vertices %zu features %zu gpu %zu KB, zoom %d: batches %zu\n", s.readable, s.lines, s.unstyled, s.strips,
                s.raised, m.vertices.size(), m.style->features.size(), m.gpuBytes() >> 10, zoom, styled.batches.size());
    std::size_t bad = 0;
    if (!ground.empty()) for (std::size_t i = 0; i < m.vertices.size(); ++i) {
        const float x = m.vertices[i].x / 32767.f * m.quant[0] + m.quant[2], h = m.heights[2 * i] / 32767.f * m.heightMetres;
        if (x >= 0 && x <= 1 && std::fabs(h - 100 * x) > 0.05f) ++bad;
    }
    if (!ground.empty()) std::printf("vertices off the slope: %zu\n", bad);
    for (const int z : {0, 9, 12, 13, 14, 15, 16, 18, 23}) std::printf("z%d:%zu ", z, transit::style(*m.style, z).batches.size());
    std::puts("");
    std::vector<unsigned char> img(3 * std::size_t(size) * size, 244);
    auto batches = styled.batches;
    std::stable_sort(batches.begin(), batches.end(), [](const auto& p, const auto& q) { return p.order < q.order; });
    const float point = float(std::exp2(key.z - zoom) / 512);   // tile units per screen point
    for (const auto& b : batches) {
        std::uint32_t base = 0;
        for (std::uint32_t i = b.first; i + 2 < b.first + b.count; i += 3) {
            for (const auto& c : m.chunks) if (i >= c.first && i < c.first + c.count) base = c.vertexOffset;
            float p[3][2];
            for (int k = 0; k < 3; ++k) {
                const auto v = m.indices[i + k] + base;
                const auto& q = m.vertices[v];
                const float w = 2 * (b.halfWidthPt + m.heights[2 * v + 1] / 32767.f * kOffsetRange) * point;
                p[k][0] = (q.x / 32767.f * m.quant[0] + m.quant[2] + q.nx / 32767.f * w) * size;
                p[k][1] = (1 - (q.y / 32767.f * m.quant[1] + m.quant[3] + q.ny / 32767.f * w)) * size;
            }
            const auto lo = [&](int k) { return std::clamp(int(std::floor(std::min({p[0][k], p[1][k], p[2][k]}))), 0, size); };
            const auto hi = [&](int k) { return std::clamp(int(std::ceil(std::max({p[0][k], p[1][k], p[2][k]}))), 0, size); };
            for (int y = lo(1); y < hi(1); ++y) for (int x = lo(0); x < hi(0); ++x) {
                const auto e = [&](int i, int j) { return (p[j][0] - p[i][0]) * (y + .5f - p[i][1]) - (p[j][1] - p[i][1]) * (x + .5f - p[i][0]); };
                const float u = e(0, 1), v = e(1, 2), w = e(2, 0);
                if ((u >= 0 && v >= 0 && w >= 0) || (u <= 0 && v <= 0 && w <= 0)) for (int c = 0; c < 3; ++c) img[3 * (std::size_t(y) * size + x) + c] = b.argb >> (16 - 8 * c) & 255;
            }
        }
    }
    std::ofstream out(a[8], std::ios::binary); out << "P6\n" << size << ' ' << size << "\n255\n"; out.write(reinterpret_cast<char*>(img.data()), std::streamsize(img.size()));
    return !s.readable || bad;
}
