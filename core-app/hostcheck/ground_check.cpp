// Purpose: globe ground colours (item 5) on REAL Apple data, host side: decode style-58 z1 tiles (indexed meshes + depth
// scalar, chapter-155 material raster, chapter-154 climate rasters), resolve their real DvMt style-60 materials, build the
// iOS palette + water ramp (ground.cpp) and paint each tile the way DaVinci::ground_fragment does (climate palette
// bilinear lookup, alpha < 1 -> water ramp at interpolated depth). Writes one PPM per tile and prints colours at named
// places for comparison with the iOS simulator globe frame.
// Invocation: ground_check <tiles dir with s58-<z>-<x>-<y>.vmp4> <dvmt dir with <id16hex>.bin> <out dir> [style zoom]
// Contract: exits 1 on any decode/consistency failure; missing DvMt assets are reported, not fatal.
// Verification: run by hand on box (tmp/cx-ground-GpgROPRP + tmp/ground-mat/mat); no GPU, not the app's draw path.
#include "ground.hpp"
#include "vmp4.hpp"
#include "dv3d.hpp"
#include "tmesh.hpp"
#include "native_tile.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>

using namespace iosmaps;
namespace g = iosmaps::core::ground;
namespace fs = std::filesystem;

static std::vector<std::uint8_t> slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
static float sample(const ClimateRaster& r, float u, float v) {   // bilinear, clamp to edge, value / 255
    const float x = u * r.width - 0.5f, y = v * r.height - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - x0, fy = y - y0;
    const auto px = [&](int xi, int yi) {
        xi = std::clamp(xi, 0, r.width - 1); yi = std::clamp(yi, 0, r.height - 1);
        return r.pixels[std::size_t(yi) * r.width + xi] / 255.f;
    };
    return (px(x0, y0) * (1 - fx) + px(x0 + 1, y0) * fx) * (1 - fy) + (px(x0, y0 + 1) * (1 - fx) + px(x0 + 1, y0 + 1) * fx) * fy;
}
static std::array<float, 4> palette(const g::Palette& p, float x, float y) {   // texel coords, bilinear, clamp
    const int w = p.climate ? 3 : 1, h = p.climate ? 3 * p.stacks : p.stacks;
    x -= 0.5f; y -= 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - x0, fy = y - y0;
    std::array<float, 4> out{};
    for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
        const int xi = std::clamp(x0 + dx, 0, w - 1), yi = std::clamp(y0 + dy, 0, h - 1);
        const float wgt = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy);
        for (int c = 0; c < 4; ++c) out[c] += p.rgba[(std::size_t(yi) * w + xi) * 4 + c] * wgt;
    }
    return out;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::cerr << "usage: ground_check tiles dvmt out [zoom]\n"; return 2; }
    const fs::path tiles = argv[1], mats = argv[2], out = argv[3];
    const int zoom = argc > 4 ? std::atoi(argv[4]) : 1;
    fs::create_directories(out);
    std::map<std::uint64_t, std::unique_ptr<g::Material>> cache;
    const auto material = [&](std::uint64_t id) -> const g::Material* {
        auto it = cache.find(id);
        if (it != cache.end()) return it->second.get();
        char name[32]; std::snprintf(name, sizeof name, "%016llx.bin", static_cast<unsigned long long>(id));
        const auto bytes = slurp(mats / name);
        std::unique_ptr<g::Material> m;
        if (!bytes.empty()) m = std::make_unique<g::Material>(g::resolve(bytes.data(), bytes.size(), g::kGlobeClient, zoom));
        else std::cout << "  MISSING DvMt " << name << "\n";
        return (cache[id] = std::move(m)).get();
    };
    int failures = 0;
    for (const auto& e : fs::directory_iterator(tiles)) {
        const auto file = e.path().filename().string();
        int z, x, y;
        if (std::sscanf(file.c_str(), "s58-%d-%d-%d.vmp4", &z, &x, &y) != 3 || e.path().extension() != ".vmp4") continue;
        try {
            const auto raw = slurp(e.path());
            const auto ch100 = core::readTileChapter(raw.data(), raw.size(), 100);
            const auto ch155 = core::readTileChapter(raw.data(), raw.size(), 155);
            const auto ch154 = core::readTileChapters(raw.data(), raw.size(), 154);
            const auto meshes = read_surface_meshes(ch100.data(), ch100.size(), nullptr, true);
            const auto raster = decode_material_raster(ch155.data(), ch155.size());
            const ClimateRaster* T = nullptr; const ClimateRaster* A = nullptr;
            std::vector<ClimateRaster> climate;
            for (const auto& c : ch154) climate.push_back(decode_climate_raster(c.data(), c.size()));
            for (const auto& c : climate) { if (c.attribute == 153) T = &c; if (c.attribute == 154) A = &c; }
            std::cout << file << ": meshes " << meshes.size() << " raster " << raster.width << "x" << raster.height
                      << " ids " << raster.material_ids.size() << " stacks " << raster.stacks.size() << " climate";
            for (const auto& c : climate) {
                int lo = 255, hi = 0; for (auto v : c.pixels) { lo = std::min<int>(lo, v); hi = std::max<int>(hi, v); }
                std::cout << " [" << c.attribute << " " << c.width << "x" << c.height << " " << lo << ".." << hi << "]";
            }
            std::cout << "\n";
            std::vector<const g::Material*> ms;
            const g::Material* rampMat = nullptr;
            for (const auto id : raster.material_ids) { ms.push_back(material(id)); if (!rampMat && ms.back() && ms.back()->ramp) rampMat = ms.back(); }
            const auto pal = g::buildPalette(raster.stacks, ms, true);
            const auto ramp = rampMat ? g::buildRamp(*rampMat) : g::Ramp{};
            std::cout << "  palette climate=" << pal.climate << " ramp=" << (rampMat != nullptr) << "\n";
            const int W = 1024;
            std::vector<float> depth(std::size_t(W) * W, -1.f);
            std::vector<std::int32_t> owner(std::size_t(W) * W, -1);
            for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
                const auto& m = meshes[mi];
                std::size_t present = 0; float dmax = 0;
                for (float d : m.depth) { if (d > 0) ++present; dmax = std::max(dmax, d); }
                std::cout << "  mesh " << mi << " id 0x" << std::hex << m.material_id << std::dec << " vertices " << m.vertices.size() / 2
                          << " triangles " << m.indices.size() / 3 << " depth " << present << "/" << m.depth.size() << " max " << dmax << " m\n";
                if (m.material_id >= 256) {
                    const auto* d = material(m.material_id);
                    if (!d || !d->visible) { std::cout << "    (hidden direct material, not drawn)\n"; continue; }
                }
                for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {   // rasterise, pixel centres, y up -> row 0 north
                    float px[3], py[3], pd[3];
                    for (int k = 0; k < 3; ++k) {
                        const auto v = m.indices[t + k];
                        px[k] = m.vertices[v * 2] * W; py[k] = (1 - m.vertices[v * 2 + 1]) * W;
                        pd[k] = m.depth.empty() ? 0.f : m.depth[v];
                    }
                    const float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
                    if (area == 0) continue;
                    const int x0 = std::max(0, int(std::floor(std::min({px[0], px[1], px[2]})))), x1 = std::min(W - 1, int(std::ceil(std::max({px[0], px[1], px[2]}))));
                    const int y0 = std::max(0, int(std::floor(std::min({py[0], py[1], py[2]})))), y1 = std::min(W - 1, int(std::ceil(std::max({py[0], py[1], py[2]}))));
                    for (int yy = y0; yy <= y1; ++yy) for (int xx = x0; xx <= x1; ++xx) {
                        const float cx = xx + 0.5f, cy = yy + 0.5f;
                        const float w0 = ((px[1] - cx) * (py[2] - cy) - (px[2] - cx) * (py[1] - cy)) / area;
                        const float w1 = ((px[2] - cx) * (py[0] - cy) - (px[0] - cx) * (py[2] - cy)) / area;
                        const float w2 = 1 - w0 - w1;
                        if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                        const std::size_t at = std::size_t(yy) * W + xx;
                        depth[at] = w0 * pd[0] + w1 * pd[1] + w2 * pd[2];
                        owner[at] = std::int32_t(mi);
                    }
                }
            }
            const float c = float(0x2206) * 0 + 3.f / 255.f;   // shader half 0x2206 = 0.011765 (3/255)
            std::vector<std::uint8_t> rgb(std::size_t(W) * W * 3, 0);
            std::size_t uncovered = 0, water = 0;
            const auto colourAt = [&](int xx, int yy) -> std::array<float, 3> {
                const std::size_t at = std::size_t(yy) * W + xx;
                if (owner[at] < 0) { ++uncovered; return {1, 0, 1}; }
                const auto& m = meshes[std::size_t(owner[at])];
                if (m.material_id >= 256) { const auto* d = material(m.material_id); return d ? d->rgb : std::array<float, 3>{1, 0, 1}; }
                const int ri = raster.pixels[std::size_t(yy * raster.height / W) * raster.width + std::size_t(xx * raster.width / W)];
                const float u = (xx + 0.5f) / W, v = (yy + 0.5f) / W;
                std::array<float, 4> p;
                if (pal.climate && T && A) {
                    const float t = sample(*T, u, v), a = sample(*A, u, v);
                    p = palette(pal, (t - c) * 85.f + 1.5f, 3.f * ri + 1.5f + (a - c) * (a >= c ? 127.5f : 85.f));
                } else p = palette(pal, 0.5f, ri + 0.5f);
                if (p[3] < 0.99902f) { ++water; return g::rampColour(ramp, depth[at]); }
                return {p[0], p[1], p[2]};
            };
            for (int yy = 0; yy < W; ++yy) for (int xx = 0; xx < W; ++xx) {
                const auto col = colourAt(xx, yy);
                // Linear palette -> lit -> sRGB (item 5b). HOST APPROXIMATION: one flat dot 0.9063 (Codex replay) instead of the
                // per-pixel radial normal; ambient = 0.604 * linear sky20Grey +Z centre (207.5, 206.5, 207.5)/255.
                const float ambient[3] = {0.60400390625f * 207.5f / 255, 0.60400390625f * 206.5f / 255, 0.60400390625f * 207.5f / 255};
                for (int k = 0; k < 3; ++k) rgb[(std::size_t(yy) * W + xx) * 3 + k] =
                    std::uint8_t(std::lround(g::srgbFromLinear(col[k] * (0.70849609375f * 0.9063f + ambient[k])) * 255));
            }
            std::cout << "  uncovered px " << uncovered << " water px " << water << "\n";
            std::ofstream ppm(out / (file + ".ppm"), std::ios::binary);
            ppm << "P6\n" << W << " " << W << "\n255\n";
            ppm.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
            // Named places (lat, lon) -> this tile's pixel when inside it.
            struct Place { const char* name; double lat, lon; };
            const Place places[] = {{"Atlantic 27N 40W", 27, -40}, {"Atlantic 19S 29W", -19, -29}, {"Greenland 72N 42W", 72, -42},
                                    {"Amazon 5S 65W", -5, -65}, {"Sahara 25N 14E", 25, 14}, {"Bahamas shelf 25N 78W", 25, -78},
                                    {"Florida 28N 82W", 28, -82}, {"Mid-Atlantic ridge 30N 42W", 30, -42}};
            const double n = std::ldexp(1.0, z);
            for (const auto& pl : places) {
                const double wx = (pl.lon + 180) / 360 * n - x;
                const double s = std::sin(pl.lat * M_PI / 180);
                const double wy = (0.5 - std::log((1 + s) / (1 - s)) / (4 * M_PI)) * n - y;
                if (wx < 0 || wx >= 1 || wy < 0 || wy >= 1) continue;
                const int xx = int(wx * W), yy = int(wy * W);
                const std::size_t at = std::size_t(yy) * W + xx;
                char hex[8]; std::snprintf(hex, sizeof hex, "%02x%02x%02x", rgb[at * 3], rgb[at * 3 + 1], rgb[at * 3 + 2]);
                const int ri = raster.pixels[std::size_t(yy * raster.height / W) * raster.width + std::size_t(xx * raster.width / W)];
                std::cout << "  PLACE " << pl.name << " stack " << ri << " T " << (T ? sample(*T, (xx + .5f) / W, (yy + .5f) / W) * 255 : -1)
                          << " A " << (A ? sample(*A, (xx + .5f) / W, (yy + .5f) / W) * 255 : -1) << " depth " << depth[at] << " m -> " << hex << "\n";
            }
        } catch (const std::exception& ex) { std::cerr << file << ": " << ex.what() << "\n"; ++failures; }
    }
    return failures ? 1 : 0;
}
