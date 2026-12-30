#pragma once
// street_light.hpp: how bright Apple's 3D map paints each side of a street surface (owner 2026-12-25 "train track not standing up in 3D").
// VectorKit 24B156 DaVinci::ground_base_vertex: colour (linear) * (D + I), D = direct * sat(dot(L, N)), I = ambient * sky20Grey(N turned by the
// sun's azimuth). Values = Apple's scene-1152.styl "Lighting-Base", day, zoom 14 and up: key 3 azimuth 270, key 9 altitude 250 - 180 = 70 degrees,
// key 16 direct 180, key 15 ambient 222 (sRGB bytes). StyleTransitionToFlat: on a flat map the factor is 1, in 3D it is D + I (mixed by the shader).
// Level ground comes out at 1.02, a steep side facing away from the sun at about 0.6.
// N in tile units (x east, y north, z up, all in the same unit), per smooth group: faces that meet at less than 90 * (1 - 0.73) degrees
// (groundSettings.json normalsSharpnessBias of the street zooms) share one normal.
// Invocation: mesh.cpp buildDetailMesh, stored per vertex in TileMesh::heights. Verification: hostcheck/detail_check.cpp.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>
namespace iosmaps::core::street_light {
// VectorKit's sky20Grey cube (data/sky20grey.rgba, green), already linear: +X, -X, +Y, -Y, +Z, -Z, 8 x 8 each, top row first.
inline constexpr std::uint8_t kSky[384] = {
222,224,224,224,224,224,224,216,220,224,224,224,224,224,226,218,220,224,224,224,224,224,226,220,220,224,224,224,224,224,226,220,
220,224,224,224,224,224,226,216,220,224,224,224,224,224,222,212,220,224,224,224,222,220,218,212,220,224,224,224,222,216,216,212,
194,206,212,210,216,220,220,220,192,194,200,204,214,220,222,224,192,184,184,190,204,220,224,224,206,198,194,192,196,204,208,210,
220,220,218,210,202,198,192,194,224,224,224,224,220,218,212,210,224,224,224,224,224,224,222,220,226,224,224,224,224,224,224,220,
210,214,218,218,210,179,164,164,214,220,222,220,220,200,188,192,222,222,224,220,218,214,210,200,224,224,224,224,224,224,220,212,
224,224,224,224,224,224,226,226,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,224,220,222,222,220,220,222,222,222,
222,214,216,224,214,184,177,173,224,224,220,224,222,218,214,198,224,226,226,224,224,226,224,222,214,218,220,224,224,224,224,226,
198,210,220,224,224,224,224,224,214,218,222,224,224,224,224,224,214,218,220,224,224,226,226,224,212,210,214,216,216,220,220,220,
190,190,194,202,218,222,224,220,186,188,190,198,212,220,222,220,183,184,188,196,212,222,224,222,177,181,186,196,214,224,224,224,
173,177,184,198,218,224,224,224,170,183,196,208,220,224,224,224,171,192,214,220,222,222,222,222,181,202,218,220,218,216,220,220,
212,220,220,220,218,218,220,214,204,212,212,214,212,214,216,210,196,204,204,204,204,208,208,202,190,196,198,198,198,200,198,186,
200,208,212,212,212,214,212,202,216,222,224,224,224,224,224,220,220,224,224,224,224,224,224,220,220,224,224,224,224,224,224,220,
};
inline float sky(float x, float y, float z) {   // cube lookup, bilinear inside the face
    const float ax = std::abs(x), ay = std::abs(y), az = std::abs(z);
    int face; float s, t, m;
    if (ax >= ay && ax >= az) { face = x > 0 ? 0 : 1; s = x > 0 ? -z : z; t = -y; m = ax; }
    else if (ay >= az) { face = y > 0 ? 2 : 3; s = x; t = y > 0 ? z : -z; m = ay; }
    else { face = z > 0 ? 4 : 5; s = z > 0 ? x : -x; t = -y; m = az; }
    const float u = std::clamp((s / m + 1) * 4 - 0.5f, 0.f, 7.f), v = std::clamp((t / m + 1) * 4 - 0.5f, 0.f, 7.f);
    const int u0 = std::min(int(u), 6), v0 = std::min(int(v), 6);
    const float fu = u - float(u0), fv = v - float(v0);
    const auto at = [&](int a, int b) { return float(kSky[face * 64 + b * 8 + a]) / 255.f; };
    return (at(u0, v0) * (1 - fu) + at(u0 + 1, v0) * fu) * (1 - fv) + (at(u0, v0 + 1) * (1 - fu) + at(u0 + 1, v0 + 1) * fu) * fv;
}
inline float factor(double x, double y, double z) {   // unit normal -> D + I
    const float direct = 0.45641102f, ambient = 0.73046075f;           // linear(180 / 255), linear(222 / 255)
    const double sun = -0.34202014 * x + 0.93969262 * z;               // azimuth 270 (west), altitude 70
    return direct * float(std::clamp(sun, 0.0, 1.0)) + ambient * sky(float(y), float(-x), float(z));   // turned by (cos 270, sin 270)
}
// One factor per triangle corner. xy: 2 per corner, z: 1 per corner in units of zScale tile units.
inline std::vector<float> corners(const std::vector<float>& xy, const std::vector<float>& z, double zScale) {
    const std::size_t n = xy.size() / 2;
    std::vector<float> out(n, factor(0, 0, 1));
    if (z.size() != n || n % 3) return out;
    struct Face { std::array<double, 3> raw{}, unit{}; };
    std::vector<Face> faces(n / 3);
    bool level = true;
    for (std::size_t f = 0; f < faces.size(); ++f) {
        const std::size_t i = 3 * f;
        const double ax = double(xy[2 * i + 2]) - xy[2 * i], ay = double(xy[2 * i + 3]) - xy[2 * i + 1], az = (double(z[i + 1]) - z[i]) * zScale;
        const double bx = double(xy[2 * i + 4]) - xy[2 * i], by = double(xy[2 * i + 5]) - xy[2 * i + 1], bz = (double(z[i + 2]) - z[i]) * zScale;
        auto& a = faces[f];
        a.raw = {ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx};
        const double l = std::sqrt(a.raw[0] * a.raw[0] + a.raw[1] * a.raw[1] + a.raw[2] * a.raw[2]);
        if (l > 0) for (int k = 0; k < 3; ++k) a.unit[k] = a.raw[k] / l;
        level = level && (!(l > 0) || a.unit[2] > 0.99995);
    }
    if (level) return out;
    struct Key { float v[3]; bool operator==(const Key& o) const { return std::memcmp(v, o.v, sizeof v) == 0; } };
    struct Hash { std::size_t operator()(const Key& k) const { std::uint32_t b[3]; std::memcpy(b, k.v, sizeof b); return (b[0] * 73856093ull) ^ (b[1] * 19349663ull) ^ (b[2] * 83492791ull); } };
    std::unordered_map<Key, std::vector<std::uint32_t>, Hash> around;
    around.reserve(n / 2);
    for (std::size_t i = 0; i < n; ++i) around[{{xy[2 * i], xy[2 * i + 1], z[i]}}].push_back(std::uint32_t(i / 3));
    const double together = std::cos(90 * (1 - 0.73) * 3.141592653589793 / 180);
    for (std::size_t i = 0; i < n; ++i) {
        const auto& own = faces[i / 3].unit;
        std::array<double, 3> sum{};
        if (own[0] != 0 || own[1] != 0 || own[2] != 0)
            for (const auto f : around[{{xy[2 * i], xy[2 * i + 1], z[i]}}]) {
                const auto& o = faces[f];
                if (o.unit[0] * own[0] + o.unit[1] * own[1] + o.unit[2] * own[2] < together) continue;   // OURS: compared with this face, Apple chains neighbours
                for (int k = 0; k < 3; ++k) sum[k] += o.raw[k];
            }
        const double l = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        if (l > 0) out[i] = factor(sum[0] / l, sum[1] / l, sum[2] / l);
    }
    return out;
}
}  // namespace iosmaps::core::street_light
