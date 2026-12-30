// transit_check — build box check of transit.cpp on real tiles: builds a style-37 tile with the real stylesheet and draws its mesh with the
// formula of map.vert (position + 2 n (half width + height.y x K)), so the picture can be put next to navcam/examples/transit_picture.rs.
// usage: transit_check sheet.styl tile.bin z x y zoom pixels out.ppm [hill|flat] [line id] [tap x] [tap y]   (hill = pretend the ground is a slope,
// checks the heights; line id = that line selected; tap = tile units 0..1 from the top left: prints the lines there)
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
    if (argc > 9 && a[9][0] == 'h') {   // 0 m in the west to 100 m in the east
        auto r = std::make_shared<ElevationRaster>();
        r->width = r->height = 2; r->scale = 1; r->samples = {0, 100, 0, 100};
        ground.push_back({key, r});
    }
    transit::Stats s;
    // Stand-in for CoreShields.kt: a box in the line's colour with a black rim, as wide as the text asks for.
    const float perPoint = float(size * std::exp2(key.z - zoom) / 512);
    const auto m = transit::build(tile, key, sheet, ground, argc > 10 ? std::strtoull(a[10], nullptr, 10) : 0, [&](std::uint32_t, const std::string& text, std::uint32_t argb) {
        auto p = std::make_shared<Picture>();
        p->w = int(std::max(11.f, 4.6f * float(text.size()) + 4) * perPoint); p->h = int(11 * perPoint);
        for (int i = 0; i < p->w * p->h; ++i) {
            const int x = i % p->w, y = i / p->w;
            const bool rim = x < 2 || y < 2 || x + 2 >= p->w || y + 2 >= p->h;
            for (int k = 0; k < 3; ++k) p->rgba.push_back(rim ? 0 : argb >> (16 - 8 * k) & 255);
            p->rgba.push_back(255);
        }
        return std::shared_ptr<const Picture>(p);
    }, s);
    const auto styled = transit::style(*m.style, zoom);
    if (argc > 12) for (const auto& l : transit::linesAt({m.style.get()}, (key.x + std::atof(a[11])) / std::exp2(key.z), (key.y + std::atof(a[12])) / std::exp2(key.z), zoom, 512 * std::exp2(zoom)))
        std::printf("line %llu %06x badge '%s' name '%s' system '%s'\n", static_cast<unsigned long long>(l.muid), l.argb & 0xFFFFFF, l.badge.c_str(), l.name.c_str(), l.system.c_str());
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
        if (!(b.argb >> 24)) continue;   // belongs to a neighbouring zoom only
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
    // Station dots on top, 1 pixel per screen point times the picture's scale; the map zoom is one more than the style zoom.
    const float scale = float(size) * point;
    std::vector<transit::Taken> taken;
    const auto shown = transit::dots({m.style.get()}, zoom + 1.01, zoom, 512 * std::exp2(zoom) * scale, scale, taken);
    std::size_t white = 0;
    for (const auto& d : shown) {
        const auto& k = *d.mark;
        const auto pic = transit::picture(k, d.size, scale);
        const double n = std::exp2(key.z), sn = std::sin(k.lat * 3.141592653589793 / 180);
        const double cx = ((k.lon + 180) / 360 * n - key.x) * size + k.dir[0] * k.offset * scale, cy = ((0.5 - std::log((1 + sn) / (1 - sn)) / (4 * 3.141592653589793)) * n - key.y) * size - k.dir[1] * k.offset * scale;
        const double turn = k.white ? std::atan2(-k.dir[1], k.dir[0]) : 0, c = std::cos(turn), s2 = std::sin(turn);
        const int r = pic.w + pic.h;
        white += k.white;
        for (int y = int(cy) - r; y <= int(cy) + r; ++y) for (int x = int(cx) - r; x <= int(cx) + r; ++x) {
            const double dx = x + .5 - cx, dy = y + .5 - cy;
            const int u = int(std::floor(dx * c + dy * s2 + pic.w * .5)), v = int(std::floor(-dx * s2 + dy * c + pic.h * .5));
            if (x < 0 || y < 0 || x >= size || y >= size || u < 0 || v < 0 || u >= pic.w || v >= pic.h) continue;
            const auto* q = &pic.rgba[4 * (std::size_t(v) * std::size_t(pic.w) + std::size_t(u))];
            for (int i = 0; i < 3; ++i) { auto& t = img[3 * (std::size_t(y) * size + x) + i]; t = static_cast<unsigned char>(q[i] + t * (255 - q[3]) / 255); }
        }
    }
    const double world = 512 * std::exp2(zoom) * scale, tiles = std::exp2(key.z);
    const auto badges = transit::badges({m.style.get()}, zoom + 1.01, zoom, world, scale, 0, taken);
    for (const auto& b : badges) {
        const int x0 = int(b.x - key.x * world / tiles - b.picture->w / 2), y0 = int(b.y - key.y * world / tiles - b.picture->h / 2);
        for (int y = 0; y < b.picture->h; ++y) for (int x = 0; x < b.picture->w; ++x) if (x + x0 >= 0 && y + y0 >= 0 && x + x0 < size && y + y0 < size)
            for (int i = 0; i < 3; ++i) img[3 * (std::size_t(y + y0) * size + std::size_t(x + x0)) + i] = b.picture->rgba[4 * (std::size_t(y) * b.picture->w + x) + i];
    }
    std::printf("badge rows %zu, badges shown %zu, transfers %zu, names %zu\n", s.rows, badges.size(), s.transfers, s.names);
    std::printf("stations %zu, no dots at any zoom %zu, marks %zu, shown %zu (white %zu)\n", s.stations, s.plain, m.style->stations.size(), shown.size(), white);
    std::ofstream out(a[8], std::ios::binary); out << "P6\n" << size << ' ' << size << "\n255\n"; out.write(reinterpret_cast<char*>(img.data()), std::streamsize(img.size()));
    return !s.readable || bad;
}
