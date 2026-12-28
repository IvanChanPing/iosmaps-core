// sat_heights.cpp: see sat_heights.hpp.
#include "sat_heights.hpp"
#include "elevation_raster.hpp"
#include "globe.hpp"
#include "vmp4.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" bool height_numbers(const std::uint8_t* data, std::size_t size, std::uint16_t* out, std::size_t count);   // navcam/src/heights.rs

namespace iosmaps::core {
float HeightRaster::at(double right, double down) const {
    const double px = std::clamp(right, 0.0, 1.0) * (width - 1), py = std::clamp(down, 0.0, 1.0) * (height - 1);
    const auto x0 = std::min(std::uint32_t(px), width - 2), y0 = std::min(std::uint32_t(py), height - 2);
    const float fx = float(px - x0), fy = float(py - y0);
    const float* a = metres.data() + std::size_t{y0} * width + x0;
    const float* b = a + width;
    return (a[0] * (1 - fx) + a[1] * fx) * (1 - fy) + (b[0] * (1 - fx) + b[1] * fx) * fy;
}

HeightRaster decodeHeightTile(const std::uint8_t* data, std::size_t size) {
    HeightRaster out;
    if (size <= 4) return out;
    const auto c = readTileChapter(data, size, 170);
    std::size_t p = 0;
    const auto need = [&](std::size_t n) { if (n > c.size() - p) throw DecodeError("height tile: too short"); };
    const auto number = [&] {
        std::uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) { need(1); const std::uint8_t b = c[p++]; v |= std::uint64_t(b & 127) << shift; if (b < 128) return v; }
        throw DecodeError("height tile: bad number");
    };
    if (c.empty()) return out;
    number(); number();
    float base, step;
    need(8); std::memcpy(&base, &c[p], 4); std::memcpy(&step, &c[p + 4], 4); p += 8;
    const std::uint64_t most = number(), w = number(), h = number();
    need(2); const int packing = c[p + 1]; p += 2;
    const std::uint64_t length = number();
    need(length);
    if (w < 2 || h < 2 || w > 2048 || h > 2048 || !std::isfinite(base) || !std::isfinite(step)) throw DecodeError("height tile: bad size");
    std::vector<std::uint16_t> numbers(w * h);
    if (packing == 1) {
        std::uint32_t pw = 0, ph = 0;
        if (!decodeGreyPng(c.data() + p, length, pw, ph, numbers) || pw != w || ph != h) throw DecodeError("height tile: bad picture");
    } else if (packing != 6 || !height_numbers(c.data() + p, length, numbers.data(), numbers.size())) {
        throw DecodeError("height tile: unknown packing");
    }
    const std::uint16_t none = most <= 255 ? 0xFF : 0xFFFF;   // no height known: iOS puts the ellipsoid there
    out.width = std::uint32_t(w); out.height = std::uint32_t(h);
    out.metres.resize(numbers.size());
    std::transform(numbers.begin(), numbers.end(), out.metres.begin(), [&](std::uint16_t n) { return n == none ? 0.f : base + step * float(n); });
    const auto range = std::minmax_element(out.metres.begin(), out.metres.end());
    out.low = *range.first; out.high = *range.second;
    return out;
}

bool SatRelief::metres(double wx, double wy, double& out, int most) const {
    if (wy < 0 || wy > 1) return false;
    wx -= std::floor(wx);
    for (auto it = rasters.rbegin(); it != rasters.rend();) {   // finest zoom first
        const int z = it->first.z;
        const double n = std::ldexp(1.0, z);
        const TileKey k{z, std::uint32_t(std::min(wx * n, n - 1)), std::uint32_t(std::min(wy * n, n - 1))};
        if (z <= most) if (const auto found = rasters.find(k); found != rasters.end()) { out = found->second->at(wx * n - k.x, wy * n - k.y); return true; }
        it = std::make_reverse_iterator(rasters.lower_bound(TileKey{z, 0, 0}));
    }
    return false;
}

double SatRelief::raised(double wx, double wy) const {
    double m = 0;
    return strength > 0 && metres(wx, wy, m) ? (m - zero) * strength : 0;
}

bool SatRelief::under(const globe::View& view, float px, float py, double& wx, double& wy) const {
    double top = 0, bottom = 0;
    for (const auto& [k, r] : rasters) { top = std::max(top, (r->high - zero) * strength); bottom = std::min(bottom, (r->low - zero) * strength); }
    // Level by level from the highest ground down; at each level the line of sight is over one place. Is the ground there higher than the level?
    constexpr int kLevels = 256;
    double above = top, x = 0, y = 0;
    for (int i = 1; i <= kLevels; ++i) {
        double below = top + (bottom - top) * i / kLevels;
        if (!globe::groundPoint(view, px, py, x, y, below)) continue;   // the camera is below this level, or the line of sight never comes down to it
        if (i < kLevels && raised(x, y) < below) { above = below; continue; }
        for (int halve = 0; halve < 20; ++halve) {
            const double middle = (above + below) / 2;
            if (globe::groundPoint(view, px, py, x, y, middle) && raised(x, y) >= middle) below = middle; else above = middle;
        }
        return globe::groundPoint(view, px, py, wx, wy, below);
    }
    return false;
}

void SatRelief::bounds(const TileKey& square, double& low, double& high) const {
    low = high = 0;
    if (!(strength > 0)) return;
    auto known = ranges.find(square);
    if (known == ranges.end()) {
        // One tile answers for the whole square, edges included: its far edges would otherwise ask the neighbouring tile, which may not be loaded.
        const HeightRaster* tile = nullptr;
        int up = 0;
        for (; up <= square.z && !tile; ++up)
            if (const auto found = rasters.find({square.z - up, square.x >> up, square.y >> up}); found != rasters.end()) { tile = found->second.get(); break; }
        if (!tile) return;
        const double n = std::ldexp(1.0, up), x = square.x - double(square.x >> up) * n, y = square.y - double(square.y >> up) * n;
        constexpr int kSteps = 8;
        std::pair<float, float> r{1e9f, -1e9f};
        for (int j = 0; j <= kSteps; ++j)
            for (int i = 0; i <= kSteps; ++i) {
                const float m = tile->at((x + double(i) / kSteps) / n, (y + double(j) / kSteps) / n);
                r.first = std::min(r.first, m); r.second = std::max(r.second, m);
            }
        if (ranges.size() > 4096) ranges.clear();
        known = ranges.emplace(square, r).first;
    }
    low = std::min(0.0, (known->second.first - zero) * strength); high = std::max(0.0, (known->second.second - zero) * strength);
}
}  // namespace iosmaps::core
