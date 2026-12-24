// puck.cpp — see puck.hpp.
#include "puck.hpp"
#include <cmath>
extern "C" {   // core-app/navcam/src/puck.rs, same field order
struct PuckView { double pointsPerM, bearing, pitch, cameraM, density; };
struct PuckVertex { float x, y; std::uint32_t rgba; float edge, half; };
void* puck_new();
void puck_hide(void*);
void puck_lost(void*);
void puck_location(void*, double now, double x, double y, double metres);
void puck_heading(void*, double now, double degrees, double accuracy);
bool puck_frame(void*, double now, const PuckView*, double place[3], const PuckVertex** triangles, std::size_t* count);
}
namespace iosmaps::core {
namespace { constexpr double kRad = 3.14159265358979323846 / 180; }
LocationPuck::LocationPuck() : puck_(puck_new()) {}
LocationPuck::~LocationPuck() = default;   // lives as long as the process (core.cpp static)
void LocationPuck::location(double nowS, double lat, double lon, double accuracyM) {
    if (!(std::fabs(lat) < 85.05)) return;
    lat_ = lat;
    puck_location(puck_, nowS, (lon + 180) / 360, 0.5 - std::asinh(std::tan(lat * kRad)) / (360 * kRad), accuracyM);
}
void LocationPuck::heading(double nowS, double degrees, double accuracyDeg) { puck_heading(puck_, nowS, degrees, accuracyDeg); }
void LocationPuck::hide() { puck_hide(puck_); }
void LocationPuck::lost() { puck_lost(puck_); }
bool LocationPuck::frame(double nowS, const Camera& cam, double& lat, double& lon, double& waitS, std::vector<MarkFrame::Corner>& triangles) {
    const PuckView view{cam.pixelsPerWorld / cam.density / (40075016.686 * std::cos(lat_ * kRad)), cam.bearing, cam.pitch, cam.distanceM, cam.density};
    double place[3];
    const PuckVertex* v = nullptr;
    std::size_t n = 0;
    if (!puck_frame(puck_, nowS, &view, place, &v, &n)) return false;
    lon = place[0] * 360 - 180;
    lat = std::atan(std::sinh((0.5 - place[1]) * 360 * kRad)) / kRad;
    waitS = place[2];
    triangles.reserve(n);
    for (std::size_t i = 0; i < n; ++i) triangles.push_back({v[i].x, v[i].y, v[i].rgba, v[i].edge, v[i].half});
    return true;
}
}  // namespace iosmaps::core
