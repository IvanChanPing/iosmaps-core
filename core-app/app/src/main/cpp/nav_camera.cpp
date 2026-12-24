#include "nav_camera.hpp"
#include "diag.hpp"
#include "globe.hpp"
#include <cmath>
#include <cstdint>
#include <memory>

extern "C" {   // core-app/navcam/src/lib.rs, same field order
struct NavCam;
struct NavCamStep { std::int32_t endIndex, maneuver; double meters; std::uint8_t endsOnFreeway, toFreeway; };
struct NavCamInput { double lat, lng, course, along, toManeuver; std::int32_t step; std::uint8_t arrived, flat, transport;
                     double width, height, top, bottom, halfPuck, zoomIos; };
struct NavCamOutput { double centerLat, centerLng, distance, heading, pitch, puckX, puckY; std::int32_t rule; double sinuosity; };
struct NavCamMark { double from, to; std::uint32_t key, lanes; };
NavCam* navcam_new(const double* line, std::size_t points, const NavCamStep* steps, std::size_t stepCount, const NavCamMark* marks, std::size_t markCount);
std::int32_t navcam_update(NavCam*, const NavCamInput*, NavCamOutput*);
void navcam_incident(NavCam*, const double* places, std::size_t count);
const std::uint8_t* navcam_rule_name(std::int32_t rule, std::size_t* length);
void navcam_free(NavCam*);
}

namespace iosmaps::core::nav {
namespace {
struct Free { void operator()(NavCam* c) const { navcam_free(c); } };
std::unique_ptr<NavCam, Free> cam;
std::int32_t lastRule = -1;
}  // namespace

void cameraRoute(const double* latLon, std::size_t points, const double* steps, std::size_t stepCount, const double* marks, std::size_t markCount) {
    std::vector<NavCamStep> list;
    for (std::size_t i = 0; i < stepCount; ++i) {
        const double* s = steps + 5 * i;
        list.push_back({std::int32_t(s[0]), std::int32_t(s[1]), s[2], std::uint8_t(s[3] != 0), std::uint8_t(s[4] != 0)});
    }
    std::vector<NavCamMark> ranges;
    for (std::size_t i = 0; i < markCount; ++i) ranges.push_back({marks[4 * i], marks[4 * i + 1], std::uint32_t(marks[4 * i + 2]), std::uint32_t(marks[4 * i + 3])});
    cam.reset(navcam_new(latLon, points, list.data(), list.size(), ranges.data(), ranges.size()));
    lastRule = -1;
}

void cameraIncident(const double* latLon, std::size_t points) { navcam_incident(cam.get(), latLon, points); }

std::vector<double> cameraUpdate(const double* in, std::size_t count) {
    if (!cam || count < 16 || !(in[8] > 0 && in[9] > 0 && in[10] > 0)) return {};
    const double density = in[10];
    const NavCamInput i{in[0], in[1], in[2], in[3], in[4], std::int32_t(in[5]), std::uint8_t(in[6] != 0), std::uint8_t(in[7] != 0), std::uint8_t(in[15]),
                        in[8] / density, in[9] / density, in[11] / density, in[12] / density, in[13] / density,
                        globe::iosZoom(in[14], float(in[8]), float(density))};
    NavCamOutput o{};
    if (!navcam_update(cam.get(), &i, &o)) return {};
    // The library works on a plane; the map's ground leans up to 0.2 degrees against it (ellipsoid), which at 84 degrees tilt is 7 points on
    // the screen. So the map says which ground lies under the car's spot, and the centre moves by the difference to the car.
    constexpr double kPi = 3.14159265358979323846;
    const auto worldY = [](double lat) { return 0.5 - std::asinh(std::tan(lat * kPi / 180)) / (2 * kPi); };
    for (int k = 0; k < 3; ++k) {
        const auto view = globe::makeView((o.centerLng + 180) / 360, worldY(o.centerLat), globe::zoomForDistance(o.centerLat, o.distance, float(in[8]), float(in[9]), float(density)),
                                          float(in[8]), float(in[9]), float(density), o.heading * kPi / 180, o.pitch * kPi / 180);
        double x = 0, y = 0;
        if (!globe::groundPoint(view, float(o.puckX * density), float(o.puckY * density), x, y)) break;
        const double dx = (i.lng + 180) / 360 - x, cy = worldY(o.centerLat) + worldY(i.lat) - y;
        o.centerLng += (dx - std::round(dx)) * 360;
        o.centerLat = std::atan(std::sinh(kPi * (1 - 2 * cy))) * 180 / kPi;
    }
    const double zoom = globe::zoomForDistance(o.centerLat, o.distance, float(in[8]), float(in[9]), float(density));
    if (o.rule != lastRule) {   // one line per change of camera, uploaded with the core log
        lastRule = o.rule;
        std::size_t n = 0; const char* name = reinterpret_cast<const char*>(navcam_rule_name(o.rule, &n));
        diag::log("nav camera %.*s tilt=%.1f distance=%.0f zoom=%.2f heading=%.0f car=%.0f,%.0f curviness=%.2f toManeuver=%.0f", int(n), name,
                  o.pitch, o.distance, zoom, o.heading, o.puckX, o.puckY, o.sinuosity, i.toManeuver);
    }
    return {o.centerLat, o.centerLng, zoom, o.heading, o.pitch, double(o.rule), o.sinuosity, o.puckX * density, o.puckY * density, o.distance};
}
}  // namespace iosmaps::core::nav
