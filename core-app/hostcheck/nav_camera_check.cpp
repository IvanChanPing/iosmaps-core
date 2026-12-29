// nav_camera host check: the Rust nav camera (navcam) through nav_camera.cpp and the app's real map camera (globe.cpp). A drive of 3 km north,
// right turn, 2 km east: at every step the car must land on the spot the camera chose, inside the free area between sign and pill, and the
// camera distance must survive the zoom conversion. A lane change with 2 lanes left is marked from 1000 to 1600 m: tilt 84 there.
#include "nav_camera.hpp"
#include "globe.hpp"
#include <cmath>
#include <cstdio>
#include <vector>
namespace iosmaps::core::diag { void log(const char*, ...) {} }
int main() {
    using namespace iosmaps::core;
    const double lat0 = 40.7, lon0 = -74, R = 6371008.8, d2r = 3.14159265358979323846 / 180, w = 1236, h = 2745, dens = 3, top = 510, bottom = 450, half = 78;
    std::vector<double> line;
    const auto add = [&](double e, double n) { line.push_back(lat0 + n / R / d2r); line.push_back(lon0 + e / (R * std::cos(lat0 * d2r)) / d2r); };
    for (int i = 0; i <= 300; ++i) add(0, 10 * i);
    for (int i = 1; i <= 200; ++i) add(10 * i, 3000);
    const double steps[] = {0, 17, 0, 0, 0, 300, 2, 3000, 0, 0, 500, 18, 2000, 0, 0};
    const double marks[] = {1000, 1600, 0x10064, 2};
    if (!nav::cameraUpdate(line.data(), 16).empty()) { std::puts("FAIL camera without a route"); return 1; }
    nav::cameraRoute(line.data(), line.size() / 2, steps, 3, marks, 1);
    int bad = 0, n = 0; double zoom = 17;
    for (int along = 0; along < 4990; along += 5) {
        const bool first = along < 3000; const int k = along / 10; const double t = (along % 10) / 10.0;
        const double la = line[2 * k] + (line[2 * k + 2] - line[2 * k]) * t, lo = line[2 * k + 1] + (line[2 * k + 3] - line[2 * k + 1]) * t;
        const double in[] = {la, lo, first ? 0.0 : 90.0, double(along), (first ? 3000.0 : 5000.0) - along, first ? 1.0 : 2.0, 0, 0, w, h, dens, top, bottom, half, zoom, 0};
        const auto o = nav::cameraUpdate(in, 16);
        if (o.size() < 10) { std::printf("FAIL no camera at %d\n", along); return 1; }
        const double s = std::sin(o[0] * d2r);
        const auto v = globe::makeView((o[1] + 180) / 360, 0.5 - std::log((1 + s) / (1 - s)) / (4 * 3.14159265358979323846), o[2], w, h, dens, o[3] * d2r, o[4] * d2r);
        float x = 0, y = 0; bool visible = false; globe::project(v, la * d2r, lo * d2r, 0, x, y, visible);
        const bool ok = visible && std::hypot(x - o[7], y - o[8]) < 12 && y > top && y < h - bottom && std::fabs(v.distanceM / o[9] - 1) < 1e-6
            && o[2] < 20.99 && (along < 1000 || along > 1600 || o[4] == 84);   // 20.99 = the map's closest zoom (camera.cpp)
        if (!ok && ++bad < 6) std::printf("BAD at %d: car %.0f,%.0f wanted %.0f,%.0f distance %.1f / %.1f tilt %.0f\n", along, x, y, o[7], o[8], v.distanceM, o[9], o[4]);
        if (along % 500 == 0 || (along > 2650 && along < 3000 && along % 50 == 0)) std::printf("%4d m: tilt %2.0f zoom %.2f heading %3.0f car %.0f,%.0f\n", along, o[4], o[2], o[3], x, y);
        zoom = o[2]; ++n;
    }
    std::printf("nav_camera_check %d positions, %d bad\n", n, bad);
    return bad ? 1 : 0;
}
