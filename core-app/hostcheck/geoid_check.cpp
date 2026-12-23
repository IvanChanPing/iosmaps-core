// geoid_check.cpp — host check for geoid.cpp (route-line heights = Apple altitude + EGM96 undulation, like iOS).
// Expected values = Apple's own egm96.bin (VectorKit 24B156) decoded and interpolated the getUndulation way on 2026-12-23
// (tmp/egm96-check/dec.py); the standard EGM96 15' grid (PROJ egm96_15.gtx) agreed within 1.5 cm at every point.
// Build: g++ -std=c++20 -I<cpp> hostcheck/geoid_check.cpp <cpp>/geoid.cpp -lz ; run with the path to data/egm96_grid.bin.
#include "geoid.hpp"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

namespace iosmaps::core::diag { void log(const char* fmt, ...) { (void)fmt; } }
static std::vector<unsigned char> grid;
void geoid::gridBytes(const unsigned char*& data, std::size_t& size) { data = grid.data(); size = grid.size(); }

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: geoid_check <egm96_grid.bin>"); return 2; }
    std::ifstream in(argv[1], std::ios::binary);
    grid.assign(std::istreambuf_iterator<char>(in), {});
    struct Case { const char* name; double lat, lon, metres; };
    const Case cases[] = {{"0,0", 0, 0, 17.176}, {"Stockholm", 59.33, 18.07, 23.139}, {"NYC", 40.71, -74.0, -32.744},
                          {"Brooklyn", 40.695, -73.93, -32.666}, {"India low", 5, 78, -104.689}, {"PNG high", -5, 145, 70.404},
                          {"lon 286 = -74", 40.71, 286.0, -32.744}};
    int fail = 0;
    for (const auto& c : cases) {
        const float u = geoid::undulation(c.lat, c.lon);
        const bool ok = std::fabs(u - c.metres) < 0.05;
        std::printf("%-14s undulation=%8.3f expected=%8.3f %s\n", c.name, u, c.metres, ok ? "ok" : "FAIL");
        if (!ok) ++fail;
    }
    std::printf("geoid_check %s (%d failures)\n", fail ? "FAILED" : "passed", fail);
    return fail ? 1 : 0;
}
