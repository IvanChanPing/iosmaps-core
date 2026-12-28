// route_drape_check.cpp — host check: a route line and the car on hilly raised ground must not be hidden by that ground (owner 2026-12-23
// "route line is under the map"), must follow its height, stay on its road over another road, and still be hidden by something 12 m tall in front.
// Uses the app's own code: the Rust rules through route_drape.cpp and the camera / depth maths of globe.cpp. The ground's true depth at a
// pixel is found by walking that pixel's ray to the hilly surface. The depth of a stroke edge is computed as marks_gpu.cpp does.
// Build: see .github/workflows/build.yml.
#include "globe.hpp"
#include "route_drape.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>
using namespace iosmaps::core;
namespace {
constexpr double kLat = 40.7, kLon = -73.95, kRad = 3.14159265358979323846 / 180, kPerLat = 111195;
double origin[3], up[3], east[3], north[3];
double hill(double e, double n) { return 15 + 12 * std::sin(n / 95) * std::cos(e / 140); }   // up to 12 m, slopes up to 13 %
double latAt(double n) { return kLat + n / kPerLat; }
double lonAt(double e) { return kLon + e / (kPerLat * std::cos(kLat * kRad)); }
struct Hit { double w; float depth; };
// Depth and distance where the ray through ground point `hit` (from the eye) meets the hills.
Hit surface(const globe::View& v, const double hit[3]) {
    double d[3];
    for (int k = 0; k < 3; ++k) d[k] = hit[k] - v.eye[k];
    const auto above = [&](double t) {
        double q[3];
        for (int k = 0; k < 3; ++k) q[k] = v.eye[k] + d[k] * t - origin[k];
        const double e = q[0] * east[0] + q[1] * east[1] + q[2] * east[2], n = q[0] * north[0] + q[1] * north[1] + q[2] * north[2];
        return q[0] * up[0] + q[1] * up[1] + q[2] * up[2] + (e * e + n * n) / (2 * 6371000) - hill(e, n);
    };
    double a = 0, b = 1;
    for (int i = 1; i <= 2000; ++i) { b = i / 2000.0; if (above(b) <= 0) break; a = b; }
    for (int i = 0; i < 40; ++i) { const double m = (a + b) / 2; (above(m) > 0 ? a : b) = m; }
    double z = v.viewProj[14], w = v.viewProj[15];
    for (int k = 0; k < 3; ++k) { const double p = v.eye[k] + d[k] * b; z += v.viewProj[4 * k + 2] * p; w += v.viewProj[4 * k + 3] * p; }
    return {w, float(z / w)};
}
}  // namespace
int main() {
    globe::ecefFromLatLon(kLat * kRad, kLon * kRad, 0, origin);
    double q[3];
    globe::ecefFromLatLon(kLat * kRad, kLon * kRad, 1000, q);
    for (int k = 0; k < 3; ++k) up[k] = (q[k] - origin[k]) / 1000;
    const double el = std::hypot(up[0], up[1]);
    east[0] = -up[1] / el; east[1] = up[0] / el; east[2] = 0;
    north[0] = up[1] * east[2] - up[2] * east[1]; north[1] = up[2] * east[0] - up[0] * east[2]; north[2] = up[0] * east[1] - up[1] * east[0];
    int bad = 0;
    const auto need = [&](bool ok, const char* what) { if (!ok) { ++bad; std::printf("FAIL %s\n", what); } };
    const double area[4] = {latAt(-3000), lonAt(-3000), latAt(3000), lonAt(3000)};
    const auto ground = [](double la, double lo) { return float(hill((lo - kLon) * kPerLat * std::cos(kLat * kRad), (la - kLat) * kPerLat)); };

    // Route points about 25 m apart like Apple's driving routes (saved replies 2026-12-23), at the height of the road.
    std::vector<double> route;
    std::vector<float> own;
    for (int n = -600; n <= 1500; n += 24) { route.insert(route.end(), {latAt(n), lonAt(n * 0.3)}); own.push_back(float(hill(n * 0.3, n))); }
    const auto line = drapeLine(route, own, area, ground);
    double off = 0;
    for (std::size_t i = 0; i < line.metres.size(); ++i) off = std::max(off, double(std::fabs(line.metres[i] - ground(line.latLon[2 * i], line.latLon[2 * i + 1]))));
    need(line.metres.size() > 200 && off < 0.2, "line does not follow the hills");
    // For 30 m the raster shows a road 5 m lower that runs under this one: the line must not sink towards it (owner 2026-12-25).
    const auto over = drapeLine(route, own, area, [&](double la, double lo) { const double n = (la - kLat) * kPerLat; return ground(la, lo) - (n > 100 && n < 130 ? 5 : 0); });
    need(over.metres == line.metres, "line sinks where it crosses over another road");
    // The same road on a bridge above the hills: the line and the car stay on it.
    const auto bridge = drapeLine(route, std::vector<float>(own.size(), 40.f), area, ground);
    need(std::all_of(bridge.metres.begin(), bridge.metres.end(), [](float m) { return m == 40; }), "bridge height lost");
    need(lineHeightNear(bridge, latAt(100), lonAt(30 + 8), 20) == 40, "car not on the bridge");
    need(std::isnan(lineHeightNear(bridge, latAt(100), lonAt(30 + 60), 20)), "car taken by a route 60 m away");

    const float width = 1236, height = 2745, dens = 3;
    for (const double pitch : {0.0, 20.0, 45.0, 60.0, 70.0}) for (const double zoom : {16.5, 17.7, 18.6}) for (const double heading : {0.0, 17.0, 90.0}) {
        const double s = std::sin(kLat * kRad);
        const auto v = globe::makeView((kLon + 180) / 360, 0.5 - std::log((1 + s) / (1 - s)) / (4 * 180 * kRad), zoom, width, height, dens, heading * kRad, pitch * kRad);
        if (pitch * kRad > globe::maxPitch(v.centreZoomIos) + 1e-9) continue;   // the app does not tilt this far at this zoom
        std::vector<float> depth;
        const auto xy = globe::projectLineDegrees(v, line.latLon.data(), line.metres.data(), line.metres.size(), 20, &depth);
        int seen = 0, hidden = 0, unlifted = 0, through = 0;
        for (std::size_t i = 0; i < depth.size(); ++i) {
            const float x = xy[2 * i], y = xy[2 * i + 1];
            if (!(x > 0 && x < width && y > height * 0.2f && y < height)) continue;   // NaN separators too
            const float slope = globe::groundDepthSlope(v, y, depth[i]);
            // Stroke edges (18 px), and the ends of the car image (69 px = 23 dp before the tilt flattens it) at navigation zooms and tilts.
            const float car = float(69 * std::cos(pitch * kRad));
            struct Probe { float dx, dy, half; };
            for (const auto& [dx, dy, half] : {Probe{0, 0, 18}, {0, 18, 18}, {0, -18, 18}, {18, 0, 18}, {-18, 0, 18}, {0, car, car}, {0, -car, car}}) {
                if (half == car && (zoom < 17 || pitch > 60)) continue;
                double hit[3];
                if (y + dy >= height || !globe::groundRay(v, x + dx, y + dy, hit)) continue;
                const auto g = surface(v, hit);
                const float drawn = globe::liftDepth(v, y, depth[i], 1.5, half) + slope * dy;
                ++seen;
                hidden += drawn > g.depth;
                unlifted += depth[i] > g.depth;
                // A roof 12 m above the ground in front of this pixel must still hide the mark.
                double down = 0, len = 0, fwd = 0;
                for (int k = 0; k < 3; ++k) { const double d = hit[k] - v.eye[k]; down -= d * up[k]; len += d * d; fwd -= d * v.view[4 * k + 2]; }
                const double w = g.w - 12 * fwd / down;
                through += drawn <= float(-v.proj[10] + v.proj[14] / w);
            }
        }
        if (heading == 17) std::printf("pitch %.0f zoom %.1f: checked %d, hidden by the ground %d (before: %d), seen through a roof %d\n", pitch, zoom, seen, hidden, unlifted, through);
        need(seen > 50 && hidden == 0 && through == 0, "depth test");
    }
    std::printf("route_drape_check %s\n", bad ? "FAILED" : "passed");
    return bad != 0;
}
