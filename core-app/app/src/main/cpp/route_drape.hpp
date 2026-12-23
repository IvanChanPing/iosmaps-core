// route_drape.hpp — route lines on the raised map: they follow hills between the route's points and stay up on bridges.
// The rules live in Rust (core-app/navcam/src/drape.rs); this is the C++ door to them. Used by core.cpp for every line while the map
// is raised, and for the height of the navigation car. Checks: cargo test (rules), hostcheck/route_drape_check.cpp (depth on screen).
#pragma once
#include <cstddef>
#include <functional>
#include <vector>
namespace iosmaps::core {
struct DrapedLine { std::vector<double> latLon; std::vector<float> metres; };
// area: south, west, north, east of the loaded ground. ground: metres at lat/lon, NaN where not loaded. route: metres per point of
// latLon, or empty for a line without heights of its own.
DrapedLine drapeLine(const std::vector<double>& latLon, const std::vector<float>& route, const double area[4],
                     const std::function<float(double, double)>& ground);
// Height of the line at the spot nearest to lat/lon, NaN when it is further than `withinM` away: the car stands on its route
// (up on a bridge too), not on the ground below it.
float lineHeightNear(const DrapedLine& line, double lat, double lon, double withinM);
}  // namespace iosmaps::core
