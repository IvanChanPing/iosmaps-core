// geoid.cpp — port of md::GeoidModel (VectorKit 24B156). See geoid.hpp.
#include "geoid.hpp"
#include "diag.hpp"
#include <zlib.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace geoid {
namespace diag = iosmaps::core::diag;
namespace {
// GeoidModel fields: +0x18 rows, +0x1c cols, +0x20 latMin, +0x24 latMax, +0x28 lonMin, +0x2c lonMax, +0x30 latStep,
// +0x34 lonStep, +0x38 offset, +0x3c scale (loader 0x1b6be6dcc), values = int16 grid.
struct Model {
    int rows = 0, cols = 0;
    float latMin = 0, latMax = 0, lonMin = 0, lonMax = 0, latStep = 1, lonStep = 1, offset = 0, scale = 0;
    std::vector<std::int16_t> values;
};
std::once_flag once;
Model model;

float f32(const unsigned char* p) { float f; std::memcpy(&f, p, 4); return f; }
std::uint32_t u32(const unsigned char* p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }

void load() {
    const unsigned char* d = nullptr; std::size_t n = 0;
    gridBytes(d, n);
    if (!d || n < 52 || std::memcmp(d, "HGRD", 4) != 0) { diag::log("geoid grid missing or bad header bytes=%zu", n); return; }
    Model m;
    m.latMin = f32(d + 8); m.latMax = f32(d + 12); m.latStep = f32(d + 16);
    m.lonMin = f32(d + 20); m.lonMax = f32(d + 24); m.lonStep = f32(d + 28);
    m.offset = f32(d + 32); m.scale = f32(d + 36);
    m.rows = int(u32(d + 40)); m.cols = int(u32(d + 44));
    const std::uint32_t zlen = u32(d + 48);
    if (m.rows < 2 || m.cols < 2 || 52 + std::size_t(zlen) > n) { diag::log("geoid grid bad size rows=%d cols=%d", m.rows, m.cols); return; }
    m.values.resize(std::size_t(m.rows) * std::size_t(m.cols));
    uLongf out = uLongf(m.values.size() * 2);
    const int rc = uncompress(reinterpret_cast<Bytef*>(m.values.data()), &out, d + 52, uLong(zlen));
    if (rc != Z_OK || out != m.values.size() * 2) { diag::log("geoid grid inflate rc=%d bytes=%lu", rc, (unsigned long)out); return; }
    model = std::move(m);
    diag::log("geoid egm96 loaded %dx%d step %.2f offset %.3f scale %.6f", model.rows, model.cols, model.latStep, model.offset, model.scale);
}
}  // namespace

float undulation(double lat, double lon) {
    std::call_once(once, load);
    const Model& m = model;
    if (m.values.empty()) return 0.f;
    // getUndulation 0x1b6b20dfc: lat clamped just above latMin; lon wrapped with floor (frintm at 0x1b6b20e48), in [lonMin, lonMax)
    if (lat <= double(m.latMin)) lat = double(m.latMin) + 1e-12;
    if (!(lat > double(m.latMin) && lat <= double(m.latMax))) return 0.f;
    const double wrapped = lon - std::floor(lon * (1.0 / 360.0)) * 360.0;
    if (wrapped < double(m.lonMin) || wrapped >= double(m.lonMax)) return 0.f;
    const float fx = (float(wrapped) - m.lonMin) / m.lonStep;
    const float fy = (m.latMax - float(lat)) / m.latStep;
    const int ix = std::min(int(std::floor(fx)), m.cols - 2);
    const int iy = std::min(int(std::floor(fy)), m.rows - 2);
    const std::size_t i = std::size_t(ix) + std::size_t(iy) * std::size_t(m.cols);
    const float tx = fx - float(ix);
    const float top = float(m.values[i]) + tx * (float(m.values[i + 1]) - float(m.values[i]));
    const std::size_t j = i + std::size_t(m.cols);
    const float bottom = float(int(float(m.values[j]) + float(m.values[j + 1] - m.values[j]) * tx));   // iOS truncates this row
    return m.offset + m.scale * (top + (fy - float(iy)) * (bottom - top));
}
}  // namespace geoid
