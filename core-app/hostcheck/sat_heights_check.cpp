// Host check of sat_heights.hpp: which height tile answers for a place, how far the ground is raised, and which squares reach into the picture.
#include "../app/src/main/cpp/sat_heights.hpp"
#include "../app/src/main/cpp/globe.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
using namespace iosmaps::core;
extern "C" bool height_numbers(const std::uint8_t*, std::size_t, std::uint16_t*, std::size_t) { return false; }   // the unpacker has its own tests (navcam/src/heights.rs)
static int bad = 0;
static void want(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
static std::shared_ptr<HeightRaster> slope(float west, float east) {   // rises evenly from west to east
    auto r = std::make_shared<HeightRaster>();
    r->width = r->height = 5; r->metres.resize(25);
    for (int i = 0; i < 25; ++i) r->metres[std::size_t(i)] = west + (east - west) * float(i % 5) / 4;
    return r;
}
int main() {
    SatRelief s; double m = 0;
    want(!s.metres(0.5, 0.5, m) && s.raised(0.5, 0.5) == 0, "no tiles: nothing known, nothing raised");
    s.put({7, 64, 45}, slope(1000, 2000));
    s.put({11, 1024, 720}, slope(1000, 1062.5f));   // the first 1/16 of the square above, in more detail
    const auto place = [](int z, double x, double y) { const double n = std::ldexp(1.0, z); return std::pair{x / n, y / n}; };
    auto [x, y] = place(7, 64.5, 45.5);
    want(s.metres(x, y, m) && std::abs(m - 1500) < .01, "middle of the coarse tile");
    s.put({11, 1024, 720}, slope(3000, 3000));
    auto [fx, fy] = place(11, 1024.5, 720.5);
    want(s.metres(fx, fy, m) && std::abs(m - 3000) < .01, "the finer tile wins where it is loaded");
    want(s.metres(fx, fy, m, 10) && m < 1100, "a coarse square does not use the finer tile");
    want(s.metres(fx + 1, fy, m) && std::abs(m - 3000) < .01, "once around the world is the same place");
    want(!s.metres(0.1, 0.1, m), "elsewhere nothing is known");
    want(s.raised(x, y) == 0, "flat while the strength is 0");
    s.strength = .5f; s.zero = 1400;
    want(std::abs(s.raised(x, y) - 50) < .01, "raised by strength times the height above zero");
    double low = 1, high = 1;
    s.bounds({7, 64, 45}, low, high);
    want(std::abs(low + 200) < .01 && std::abs(high - 300) < .01, "lowest and highest of a square");
    s.bounds({7, 3, 3}, low, high);
    want(low == 0 && high == 0, "bounds of an unknown square");
    // A pin in a valley below the middle of the screen (negative height) is seen; the far side of the Earth is still hidden.
    const double pi = 3.141592653589793; float px = 0, py = 0; bool seen = false;
    const globe::View near = globe::makeView(0.5215, 0.3555, 15, 900, 1600, 2.625f, 0.5, 0.6);
    const double lat = std::atan(std::sinh(pi * (1 - 2 * 0.3555))), lon = (0.5215 - 0.5) * 2 * pi;
    globe::project(near, lat, lon, 0, px, py, seen); want(seen, "a pin on level ground is seen");
    globe::project(near, lat, lon, -400, px, py, seen); want(seen, "a pin in a valley is seen");
    globe::project(near, lat, lon, 400, px, py, seen); want(seen, "a pin on a hill is seen");
    const globe::View far = globe::makeView(0.5215, 0.3555, 3, 900, 1600, 2.625f, 0, 0);
    globe::project(far, -lat, lon + pi, -400, px, py, seen); want(!seen, "the other side of the Earth is hidden");
    // A tap on a steep mountain (1,500 m high, about 1,000 m to the foot) finds the place that is drawn under the finger, on all faces the camera sees.
    SatRelief hill; hill.strength = 1; hill.zero = 0;
    auto cone = std::make_shared<HeightRaster>(); cone->width = cone->height = 129; cone->metres.resize(129 * 129); cone->high = 1500;
    const TileKey at{11, 1068, 728};
    for (int j = 0; j < 129; ++j) for (int i = 0; i < 129; ++i) cone->metres[std::size_t(j * 129 + i)] = std::max(0.f, 1500.f - 1.5f * 106.f * float(std::hypot(i - 64, j - 64)));
    hill.put(at, cone);
    const double cx = (at.x + .5) / 2048, cy = (at.y + .5) / 2048;
    const globe::View slope35 = globe::makeView(cx, cy, 14, 900, 1600, 2.625f, 0.4, 0.6);
    double worst = 0; int tried = 0;
    for (int py2 = 300; py2 <= 1300; py2 += 50) for (int px2 = 100; px2 <= 800; px2 += 50) {
        double wx = 0, wy = 0; if (!hill.under(slope35, float(px2), float(py2), wx, wy)) continue;
        float qx = 0, qy = 0; bool vis = false;
        globe::project(slope35, std::atan(std::sinh(pi * (1 - 2 * wy))), (wx - .5) * 2 * pi, hill.raised(wx, wy), qx, qy, vis);
        worst = std::max(worst, double(std::hypot(qx - float(px2), qy - float(py2)))); ++tried;
    }
    std::printf("     %d taps, worst %.2f pixels off\n", tried, worst);
    // globe::groundPoint alone is 2.8 pixels (7 m) off on level ground 1,500 m high: its latitude formula is for height 0 (latOf in globe.cpp).
    want(tried > 200 && worst < 3, "a tap on a steep mountain finds the place under the finger");
    // A summit just below the edge of the picture must be asked for: raised, it reaches in.
    const globe::View v = globe::makeView(0.5, 0.35, 14, 900, 1600, 2.625f, 0, 0.6);
    const auto flat = globe::selectTiles(v, 25), up = globe::selectTiles(v, 25, 0, [](const TileKey&, double& a, double& b) { a = 0; b = 3000; });
    want(up.size() > flat.size() && std::all_of(flat.begin(), flat.end(), [&](const TileKey& k) { return std::find(up.begin(), up.end(), k) != up.end(); }),
         "high ground adds squares and loses none");
    return bad ? 1 : 0;
}
