// elevation_raster.cpp — see elevation_raster.hpp for the iOS functions this follows.
// PNG decoding: only what iOS's decoder accepts here (one grey channel, 8 or 16 bits); zlib is already linked by the app
// (CMake target_link_libraries ... z). No new dependency: a full PNG library was not needed for a 64 x 64 grey image.
#include "elevation_raster.hpp"
#include <zlib.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace iosmaps::core {
namespace {
std::uint32_t be32(const std::uint8_t* p) { return std::uint32_t{p[0]} << 24 | std::uint32_t{p[1]} << 16 | std::uint32_t{p[2]} << 8 | p[3]; }
template <class T> T le(const std::uint8_t* p) { T v; std::memcpy(&v, p, sizeof v); return v; }

// PNG (ISO/IEC 15948): signature, IHDR, IDAT* (one zlib stream), per-row filter byte 0..4, big-endian 16-bit samples.
bool decodeGreyPng(const std::uint8_t* d, std::size_t n, std::uint32_t& w, std::uint32_t& h, std::vector<std::uint16_t>& out) {
    static const std::uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (n < 8 || std::memcmp(d, sig, 8) != 0) return false;
    std::size_t at = 8;
    unsigned depth = 0;
    std::vector<std::uint8_t> idat;
    bool header = false;
    while (at + 12 <= n) {
        const std::uint32_t len = be32(d + at);
        if (len > n - at - 12) return false;
        const std::uint8_t* type = d + at + 4;
        const std::uint8_t* body = d + at + 8;
        if (!std::memcmp(type, "IHDR", 4)) {
            if (len < 13) return false;
            w = be32(body); h = be32(body + 4); depth = body[8];
            if (body[9] != 0 || body[12] != 0 || (depth != 8 && depth != 16) || w < 2 || h < 2 || w > 4096 || h > 4096) return false;
            header = true;
        } else if (!std::memcmp(type, "IDAT", 4)) {
            idat.insert(idat.end(), body, body + len);
        } else if (!std::memcmp(type, "IEND", 4)) {
            break;
        }
        at += 12 + std::size_t{len};
    }
    if (!header || idat.empty()) return false;
    const std::size_t bpp = depth / 8, stride = std::size_t{w} * bpp;
    std::vector<std::uint8_t> raw((stride + 1) * h);
    uLongf rawLen = static_cast<uLongf>(raw.size());
    if (uncompress(raw.data(), &rawLen, idat.data(), static_cast<uLong>(idat.size())) != Z_OK || rawLen != raw.size()) return false;
    std::vector<std::uint8_t> prev(stride, 0), cur(stride);
    out.resize(std::size_t{w} * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t* row = raw.data() + y * (stride + 1);
        const unsigned filter = row[0];
        for (std::size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
            int x = row[1 + i];
            switch (filter) {
                case 0: break;
                case 1: x += a; break;
                case 2: x += b; break;
                case 3: x += (a + b) / 2; break;
                case 4: { const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                          x += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; break; }
                default: return false;
            }
            cur[i] = static_cast<std::uint8_t>(x);
        }
        for (std::uint32_t x = 0; x < w; ++x)
            out[std::size_t{y} * w + x] = depth == 16 ? static_cast<std::uint16_t>(cur[2 * x] << 8 | cur[2 * x + 1]) : cur[x];
        std::swap(prev, cur);
    }
    return true;
}
}  // namespace

bool readElevationHeader(const std::uint8_t* data, std::size_t size, ElevationHeader& hd) {
    if (!data || size < 18) return false;
    hd.version = le<std::uint32_t>(data);
    hd.first = le<std::int16_t>(data + 4);
    hd.second = le<std::int16_t>(data + 6);
    hd.tileMetres = le<float>(data + 8);
    hd.bits = le<std::uint16_t>(data + 12);
    return true;
}

bool decodeElevationChapter(const std::uint8_t* data, std::size_t size, ElevationRaster& out) {
    out = ElevationRaster{};
    ElevationHeader hd;
    if (!readElevationHeader(data, size, hd) || hd.bits < 1 || hd.bits > 16) return false;
    const std::uint32_t pngLength = le<std::uint32_t>(data + 14);
    if (pngLength > size - 18) return false;
    ElevationRaster r;
    if (!decodeGreyPng(data + 18, pngLength, r.width, r.height, r.samples)) return false;
    // iOS createLayerData: scale = (i16 at +0xb48 - i16 at +0xb4a) / 2^(bits-1), offset = i16 at +0xb4a.
    // Wire mapping VERIFIED by the host probe tmp/bldgbase/elevprobe.cpp (2026-12-21, Amsterdam style-58 z15/16/17): iOS
    // +0xb48 = wire second (12000), +0xb4a = wire first (-12000) -> offset -12000, scale +0.732 m; raster vs the same tile's
    // chapter-100 ground heights at 113676/94833/25359 points: correlation +0.66/+0.74/+0.90, mean |diff| 0.39/0.34/0.28 m
    // (the opposite order gives -0.66/-0.74/-0.90). Samples sit near 16384 = 0 m.
    const int first = hd.second, second = hd.first;
    r.scale = static_cast<float>(first - second) / static_cast<float>(1u << (hd.bits - 1));
    r.offset = static_cast<float>(second);
    if (!std::isfinite(r.scale)) return false;
    out = std::move(r);
    return true;
}

bool ElevationRaster::metresAt(float u, float v, float& metres) const {
    if (!valid() || !(u >= 0.f && u <= 1.f && v >= 0.f && v <= 1.f)) return false;
    const float px = u * static_cast<float>(width - 1), py = (1.f - v) * static_cast<float>(height - 1);
    const auto x0 = static_cast<std::uint32_t>(std::min(px, static_cast<float>(width - 1)));
    const auto y0 = static_cast<std::uint32_t>(std::min(py, static_cast<float>(height - 1)));
    const std::uint32_t x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
    const float fx = px - static_cast<float>(x0), fy = py - static_cast<float>(y0);
    const auto s = [&](std::uint32_t x, std::uint32_t y) { return offset + scale * samples[std::size_t{y} * width + x]; };
    metres = (s(x0, y0) * (1 - fx) + s(x1, y0) * fx) * (1 - fy) + (s(x0, y1) * (1 - fx) + s(x1, y1) * fx) * fy;
    return std::isfinite(metres);
}
}  // namespace iosmaps::core
