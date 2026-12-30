// Host check of sat_fade.hpp: the grey behind the map (0x7F) must never show where a photo was on screen, and a fade ends in time.
#include "../app/src/main/cpp/sat_fade.hpp"
#include <cmath>
#include <cstdio>
using namespace iosmaps::core;
struct P { TileKey geom, tex; };
static int bad = 0;
static void want(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
// Colour at one z6 square: each photo has the value of its zoom level, grey is -1000.
static float at(const SatFades<P>& f, TileKey k) {
    float c = -1000;
    f.each([&](const P& p, float a) { if (tileContains(p.geom, k)) c = c * (1 - a) + float(p.tex.z * 10) * a; });
    return c;
}
int main() {
    const TileKey spot{6, 20, 20}, z4{4, 5, 5}, z5{5, 10, 10};
    std::vector<P> four, five;
    for (unsigned y = 10; y < 12; ++y) for (unsigned x = 10; x < 12; ++x) five.push_back({{5, x, y}, {5, x, y}});
    four.push_back({z4, z4});
    SatFades<P> f;
    f.set(four, {}); want(at(f, spot) == 40 && !f.active(), "first photo appears at once");
    f.set(five, {}); want(at(f, spot) == 40 && f.active(), "zoom in starts with the old photo");
    float last = 40, step = 0; int n = 0;
    while (f.active() && n < 1000) { f.advance(1 / 90.); const float c = at(f, spot); step = std::max(step, std::fabs(c - last)); if (c < last - 1e-3f) want(false, "goes one way"); last = c; ++n; }
    want(std::fabs(last - 50) < 1e-3f && n >= 44 && n <= 47, "ends on the new photo after half a second"); want(step < .4f, "no jump on the way");
    f.set(four, {}); f.advance(1 / 90.); want(at(f, spot) > 49 && f.active(), "zoom out starts with the old photos");
    for (int i = 0; i < 20; ++i) f.advance(1 / 90.);
    const float mid = at(f, spot); f.set(five, {}); want(std::fabs(at(f, spot) - mid) < 1e-3f, "turning back half way does not jump");
    for (int i = 0; i < 100; ++i) f.advance(1 / 90.);
    want(at(f, spot) == 50 && !f.active() && !f.leaving(), "and ends clean");
    f.set({}, {z5}); f.advance(1); want(at(f, spot) == 50 && !f.active(), "old photo waits while there is none for the square");
    f.set({{z5, z4}}, {}); want(at(f, spot) == 50 && f.active(), "then fades to the stand-in"); for (int i = 0; i < 60; ++i) f.advance(1 / 90.);
    f.set({{z5, z5}}, {}); want(at(f, spot) == 40 && f.active(), "stand-in fades to the sharp photo");
    f.set({{{5, 2, 2}, {5, 2, 2}}}, {}); want(!f.leaving(), "photos that left the screen are dropped");
    for (int i = 0; i < 300; ++i) f.set(i % 2 ? four : five, {}); want(f.leaving() <= SatFades<P>::kMost, "never more than 64 old photos");
    f.clear(); want(!f.active() && at(f, spot) == -1000, "off is off");
    // Pole photos (keys 66 / 69) are no map squares: a square without a photo in the corner must not hold one, and one out of view goes at once.
    const TileKey corner{5, 0, 0}, pole{66, 7, 7};
    SatFades<P> g;
    g.set({{corner, corner}, {pole, pole}}, {}); g.set({{{6, 0, 0}, {6, 0, 0}}, {pole, pole}}, {{6, 1, 0}});
    want(g.leaving() == 1, "a pole photo that stays is not doubled");
    g.set({{{6, 0, 0}, {6, 0, 0}}}, {corner});
    bool poleLeft = false; g.each([&](const P& p, float) { poleLeft |= p.geom.z >= SatFades<P>::kFirstPole; });
    want(!poleLeft, "a pole photo out of view goes at once");
    std::printf(bad ? "sat_fade_check FAILED\n" : "sat_fade_check PASS\n"); return bad != 0;
}
