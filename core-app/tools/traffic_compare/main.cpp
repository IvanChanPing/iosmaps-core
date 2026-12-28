// traffic_compare — box tool: joins one Apple traffic tile set with the app's own code and prints the strokes as
// "speed side roadType lat,lon lat,lon ...". Usage: traffic_compare z x y roads.bin skeleton.bin live.bin
#include "traffic.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
static std::vector<std::uint8_t> read(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int main(int n, char** a) {
    using namespace iosmaps::core;
    if (n < 7) return 2;
    const int z = std::atoi(a[1]); const double x = std::atof(a[2]), y = std::atof(a[3]), tiles = std::ldexp(1.0, z);
    const auto roads = read(a[4]);
    const auto tile = decodeVectorTile(roads.data(), roads.size(), unsigned(z));
    const auto s = traffic::join(tile.lines, read(a[5]), read(a[6]));
    float lo = 0, hi = 0;
    for (std::size_t i = 0; i < s.z.size(); ++i) { lo = i ? std::min(lo, s.z[i]) : s.z[i]; hi = i ? std::max(hi, s.z[i]) : s.z[i]; }
    std::fprintf(stderr, "readable=%d strokes=%zu misfits=%zu curved=%d heights=%zu of %zu points, %.1f to %.1f m\n", s.readable, s.list.size(), s.misfits,
                 !tile.lines.origin.empty(), s.z.size(), s.xy.size() / 2, lo, hi);
    for (const auto& t : s.list) {
        std::printf("%u %u %u", t.speed, t.side, t.roadType);
        for (auto i = t.first; i < t.first + t.count; ++i)
            std::printf(" %.6f,%.6f", std::atan(std::sinh(M_PI * (1 - 2 * (y + 1 - s.xy[2 * i + 1]) / tiles))) * 180 / M_PI, (x + s.xy[2 * i]) / tiles * 360 - 180);
        std::puts("");
    }
}
