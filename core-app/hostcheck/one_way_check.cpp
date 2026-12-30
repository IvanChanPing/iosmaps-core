// SCRIPTLOOKUP_OK: same shape as sat_fade_check.cpp in this folder
// One way arrows: where they stand on a street (label_layout.hpp arrowSpots) and that joined pieces keep the way the traffic runs (mesh.cpp).
#include "label_layout.hpp"
#ifndef SPOTS_ONLY   // the runner has no Apple stylesheet: there only the places are checked
#include "mesh.hpp"
#include "vmp4.hpp"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
using namespace iosmaps::core;
namespace {
int bad = 0;
void want(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
}
int main(int n, char** v) {
    std::vector<float> at;
    arrowSpots(400, 100, 275, at); want(at.size() == 2 && at[0] < .05f && at[1] > .95f, "name fits: an arrow near either end");
    arrowSpots(150, 100, 275, at); want(at.empty(), "name fits, no room beside it: none");
    arrowSpots(80, 100, 275, at); want(at.size() == 1 && at[0] == .5f, "name too long: one arrow in the middle");
    arrowSpots(80, 0, 275, at); want(at.size() == 1 && at[0] == .5f, "no name: one arrow in the middle");
    arrowSpots(3000, 0, 275, at); want(at.size() > 6, "long street without a name: several");
    arrowSpots(10, 0, 275, at); want(at.empty(), "shorter than the arrow: none");
#ifndef SPOTS_ONLY
    if (n > 1) {
        std::ifstream f(v[1], std::ios::binary); const std::vector<std::uint8_t> s{std::istreambuf_iterator<char>(f), {}};
        const std::shared_ptr<const style::Sheet> sheet(style::Sheet::parse(s.data(), s.size()));
        // Three pieces of a street from left to right; the middle one is drawn from right to left, with its traffic against the line.
        VectorTile t; t.lines.xy = {.1f, .5f, .3f, .5f, .5f, .5f, .3f, .5f, .5f, .5f, .8f, .5f}; t.lines.shapes = {{0, 2}, {2, 2}, {4, 2}};
        t.lines.attrs = {{}, {{1, 6}, {5, 1}}}; t.lines.shapeAttrs = {1, 1, 1};
        t.oneWays = {{0, 1, 0, "A St", 0, false, 1}, {1, 1, 0, "A St", 0, false, 2}, {2, 1, 0, "A St", 0, false, 1}};
        const auto run = [&] { const auto m = buildRoadMesh(t, sheet, 15); std::vector<int> x; std::size_t lines = 0;
            for (const auto& l : m.style->labels) if (l.arrow) { ++lines; for (unsigned i = 0; i < l.path.count; ++i) x.push_back(m.style->labelPoints[l.path.start + i].x); }
            return std::make_pair(lines, x); };
        auto [lines, x] = run(); want(lines == 1 && x.size() == 4 && x.front() < x.back() && std::is_sorted(x.begin(), x.end()), "three pieces make one line, left to right");
        for (auto& o : t.oneWays) o.way = 3 - o.way;
        std::tie(lines, x) = run(); want(lines == 1 && x.size() == 4 && std::is_sorted(x.rbegin(), x.rend()), "all turned round: right to left");
        t.oneWays[1].way = 3 - t.oneWays[1].way;
        std::tie(lines, x) = run(); want(lines == 3, "pieces that run against each other are not joined");
    }
#else
    (void)n; (void)v;
#endif
    std::printf("one_way_check %s\n", bad ? "FAIL" : "PASS"); return bad != 0;
}
