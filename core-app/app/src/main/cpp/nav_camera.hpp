#pragma once
// nav_camera: the turn-by-turn follow camera. The maths is the Rust library core-app/navcam (Apple's own camera table and framing,
// see its lib.rs); this file only converts between it and the map (screen pixels, app zoom). Called from the main thread only
// (NavMapLayer.kt). Phone: UNVERIFIED; the maths is checked by `cargo test` in navcam.
#include <cstddef>
#include <vector>
namespace iosmaps::core::nav {
// New route: lat/lng pairs; per step {polyline index, maneuver number, metres, ends on freeway 0/1, leads to freeway 0/1};
// marks = {from, to metres along the route, style attribute, lanes} of Apple's route reply (apple_directions.cpp cameraMarks).
void cameraRoute(const double* latLon, std::size_t points, const double* steps, std::size_t stepCount, const double* marks, std::size_t markCount);
// in = {lat, lng, course, along, toManeuver, step, arrived, flat, width px, height px, density, top px, bottom px, half puck px, app zoom,
// transport 0 car / 1 on foot / 2 bike};
// top / bottom = pixels covered by the sign and by the road pill. Out = {centre lat, lng, app zoom, bearing, tilt, rule, curviness,
// car x px, car y px, distance m}; empty = no camera (no route or no screen size).
// Places (lat/lng pairs) of the traffic alert on screen; none = the ordinary cameras.
void cameraIncident(const double* latLon, std::size_t points);
std::vector<double> cameraUpdate(const double* in, std::size_t count);
}  // namespace iosmaps::core::nav
