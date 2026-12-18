// flyover.cpp — see flyover.hpp. Claude 2026-12-18 (item 13c-S2). Host-checked by core-app/hostcheck/flyover_check.cpp.
#include "flyover.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <queue>
#include <utility>

namespace iosmaps::core::flyover {
namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDegM = 111320.0;          // AppleFlyoverSource: metres per degree used by the decoder
constexpr double kA = 6378137.0, kF = 1 / 298.257223563, kE2 = kF * (2 - kF);
constexpr double kRoofM = 450.0;            // LiveFlyover ROOF_M: culling box height (tallest NYC roofs)

double latOfY(double y) { return std::atan(std::sinh(kPi * (1 - 2 * y))); }   // Mercator 0..1 (y down) -> radians
}  // namespace

std::size_t Tile::bytes() const {
    std::size_t b = splats.size() + groups.size() * 4;
    for (const auto& p : parts) b += p.verts.size() * 4 + p.rgba.size() + p.y.size() + p.uv.size();
    return b;
}

void tileCentre(const TileKey& k, double& latDeg, double& lonDeg) {
    const double n = std::ldexp(1.0, k.z);
    lonDeg = (k.x + 0.5) / n * 360.0 - 180.0;
    latDeg = latOfY((k.y + 0.5) / n) * 180.0 / kPi;
}

std::vector<TileKey> selectTiles(const globe::View& v, double cx, double cy, int maxTiles, double refinePx) {
    std::vector<TileKey> out;
    if (!(v.distanceM > 0) || !(v.widthPx > 0) || maxTiles <= 0) return out;
    constexpr double kInf = std::numeric_limits<double>::infinity();
    const auto measure = [&](const TileKey& k) -> double {
        const double n = std::ldexp(1.0, k.z);
        double P[8][3], clip[8][4];
        int j = 0;
        for (const double h : {0.0, kRoofM})
            for (int ex = 0; ex < 2; ++ex)
                for (int ey = 0; ey < 2; ++ey) {
                    const double lat = latOfY((k.y + ey) / n), lon = 2 * kPi * ((k.x + ex) / n) - kPi;
                    globe::ecefFromLatLon(lat, lon, h, P[j]);
                    for (int r = 0; r < 4; ++r)
                        clip[j][r] = v.viewProj[r] * P[j][0] + v.viewProj[4 + r] * P[j][1] + v.viewProj[8 + r] * P[j][2] + v.viewProj[12 + r];
                    ++j;
                }
        for (const auto& pl : v.planes) {   // every corner outside one frustum plane = not visible
            bool allOut = true;
            for (int i = 0; i < 8 && allOut; ++i)
                if (pl[0] * P[i][0] + pl[1] * P[i][1] + pl[2] * P[i][2] + pl[3] >= 0) allOut = false;
            if (allOut) return -1;
        }
        for (int i = 0; i < 8; ++i) if (clip[i][3] <= 0 || clip[i][2] < 0) return kInf;   // reaches the near plane: split
        double span = 0;   // ground corners (first four) on screen, physical pixels
        for (int p = 0; p < 4; ++p)
            for (int q = p + 1; q < 4; ++q) {
                const double dx = (clip[p][0] / clip[p][3] - clip[q][0] / clip[q][3]) * v.widthPx / 2;
                const double dy = (clip[p][1] / clip[p][3] - clip[q][1] / clip[q][3]) * v.heightPx / 2;
                span = std::max(span, std::hypot(dx, dy));
            }
        return span;
    };
    using Entry = std::pair<double, TileKey>;
    const auto less = [](const Entry& a, const Entry& b) { return a.first < b.first; };
    std::priority_queue<Entry, std::vector<Entry>, decltype(less)> todo(less);
    const long n13 = 1L << kMinZ;
    const long tx = static_cast<long>(std::floor(cx * n13)), ty = std::clamp(static_cast<long>(std::floor(cy * n13)), 0L, n13 - 1);
    constexpr long kRadius = 4;   // LiveFlyover START_RADIUS
    for (long x = tx - kRadius; x <= tx + kRadius; ++x)
        for (long y = ty - kRadius; y <= ty + kRadius; ++y) {
            if (y < 0 || y >= n13) continue;
            const TileKey k{kMinZ, static_cast<std::uint32_t>(((x % n13) + n13) % n13), static_cast<std::uint32_t>(y)};
            const double s = measure(k);
            if (s >= 0) todo.push({s, k});
        }
    std::size_t count = todo.size();
    while (!todo.empty()) {
        const auto [span, k] = todo.top();
        todo.pop();
        if (k.z >= kMaxZ || span <= refinePx || count + 3 > static_cast<std::size_t>(maxTiles)) { out.push_back(k); continue; }
        --count;
        for (std::uint32_t d = 0; d < 4; ++d) {
            const TileKey c{k.z + 1, k.x * 2 + (d & 1), k.y * 2 + (d >> 1)};
            const double s = measure(c);
            if (s >= 0) { todo.push({s, c}); ++count; }
        }
    }
    return out;
}

Frame tileFrame(double latDeg, double lonDeg, double h) {
    Frame f{};
    const double lat = latDeg * kPi / 180, lon = lonDeg * kPi / 180;
    const double sl = std::sin(lat), cl = std::cos(lat), so = std::sin(lon), co = std::cos(lon);
    const double w = std::sqrt(1 - kE2 * sl * sl);
    const double primeVertical = kA / w, meridian = kA * (1 - kE2) / (w * w * w);
    const double fe = primeVertical * kPi / 180 / kDegM;   // true east metres per decoder east metre
    const double fn = meridian * kPi / 180 / kDegM;        // true north metres per decoder north metre
    globe::ecefFromLatLon(lat, lon, h, f.origin);
    const double E[3] = {-so, co, 0}, N[3] = {-sl * co, -sl * so, cl}, U[3] = {cl * co, cl * so, sl};
    for (int i = 0; i < 3; ++i) { f.east[i] = E[i] * fe; f.north[i] = N[i] * fn; f.up[i] = U[i]; }
    return f;
}

void tileMvp(const globe::View& v, const Frame& f, float out[16]) {
    const double* cols[4] = {f.east, f.north, f.up, f.origin};
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) {
            double s = col == 3 ? v.viewProj[12 + row] : 0.0;
            for (int k = 0; k < 3; ++k) s += v.viewProj[4 * k + row] * cols[col][k];
            out[4 * col + row] = static_cast<float>(s);
        }
}

void eyeLocal(const globe::View& v, const Frame& f, float out[3]) {
    const double d[3] = {v.eye[0] - f.origin[0], v.eye[1] - f.origin[1], v.eye[2] - f.origin[2]};
    const double* axes[3] = {f.east, f.north, f.up};
    for (int a = 0; a < 3; ++a) {
        const double* x = axes[a];
        const double len2 = x[0] * x[0] + x[1] * x[1] + x[2] * x[2];
        out[a] = static_cast<float>((d[0] * x[0] + d[1] * x[1] + d[2] * x[2]) / len2);
    }
}

void squareInTile(const TileKey& s, double latDeg, double lonDeg, float out[4]) {
    const double n = std::ldexp(1.0, s.z), mLon = kDegM * std::cos(latDeg * kPi / 180);
    const auto east = [&](double x) {
        double d = x / n * 360.0 - 180.0 - lonDeg;
        d -= 360.0 * std::round(d / 360.0);
        return d * mLon;
    };
    const auto north = [&](double y) { return (latOfY(y / n) * 180 / kPi - latDeg) * kDegM; };
    out[0] = static_cast<float>(east(s.x)); out[2] = static_cast<float>(east(s.x + 1.0));
    out[1] = static_cast<float>(north(s.y + 1.0)); out[3] = static_cast<float>(north(s.y));
}

std::uint16_t toHalf(float v) {
    std::uint32_t b; std::memcpy(&b, &v, 4);
    const std::uint32_t sign = (b >> 16) & 0x8000u, abs = b & 0x7fffffffu;
    if (abs >= 0x47800000u) return static_cast<std::uint16_t>(sign | (abs > 0x7f800000u ? 0x7e00u : 0x7c00u));   // inf / NaN
    if (abs < 0x38800000u) return static_cast<std::uint16_t>(sign);   // below the half normal range: zero (c, p are ~1.5 / ~148)
    std::uint32_t h = ((abs - 0x38000000u) >> 13);
    const std::uint32_t rem = abs & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (h & 1))) ++h;
    return static_cast<std::uint16_t>(sign | h);
}

std::vector<std::uint8_t> gpuSplats(const Tile& t) {
    std::vector<std::uint8_t> out(t.splats);
    const std::size_t layers = t.groups.size() / kGroupFloats;
    for (std::size_t i = 0; i < t.splatVerts && (i + 1) * kSplatStride <= out.size(); ++i) {
        std::uint8_t* c = out.data() + i * kSplatStride;
        const std::size_t g = c[16];
        // Missing layer constants: Apple's observed c = 1.5, base 28 (AppleFlyoverSource's logged fallback).
        const float conc = g < layers ? t.groups[g * kGroupFloats] : 1.5f;
        const float pre = g < layers ? t.groups[g * kGroupFloats + 1] : static_cast<float>(std::pow(28.0, 1.5));
        const std::uint16_t hc = toHalf(conc), hp = toHalf(pre);
        c[16] = static_cast<std::uint8_t>(hc & 0xff); c[17] = static_cast<std::uint8_t>(hc >> 8);
        c[18] = static_cast<std::uint8_t>(hp & 0xff); c[19] = static_cast<std::uint8_t>(hp >> 8);
    }
    return out;
}
}  // namespace iosmaps::core::flyover
