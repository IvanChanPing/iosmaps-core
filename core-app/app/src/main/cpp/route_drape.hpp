// route_drape.hpp — route lines on the raised map, at the height Apple gives the route: on its own road, over and under others.
// The rules live in Rust (core-app/navcam/src/drape.rs); this is the C++ door to them. Used by core.cpp for every line while the map
// is raised, and for the height of the navigation car. Checks: cargo test (rules), hostcheck/route_drape_check.cpp (depth on screen).
#pragma once
#include <cstddef>
#include <cstdint>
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
// Metres at lat/lon between two neighbouring route points: a line that is cut at the car starts there.
extern "C" float route_height_between(double aLat, double aLon, double aMetres, double bLat, double bLon, double bMetres, double lat, double lon);
// Slow traffic on a route line (core-app/navcam/src/route_traffic.rs). parts: Apple's class and the metre it begins at, in pairs. Adds a point
// wherever a colour starts or stops changing; along = metres from the route's start per point (startM = those of the first one).
struct RouteTraffic { double startM = 0; std::vector<std::int32_t> parts; bool operator==(const RouteTraffic&) const = default; };
void trafficPoints(const RouteTraffic& traffic, std::vector<double>& latLon, std::vector<float>& metres, std::vector<float>& along);
std::vector<std::uint32_t> trafficColours(const RouteTraffic& traffic, std::uint32_t own, const std::vector<float>& along);
// The arrows at the turns of a trip (core-app/navcam/src/route_arrows.rs). spans: metres from the route's start where the turn of each step starts and
// ends, in pairs; current: the step being driven; colours ARGB: inside and edge, then the same for the step being driven; picture: see NavMapLayer.
struct RouteArrows { std::vector<double> spans; int current = -1, picture = 0; bool all = true; float width = 0, point = 1; std::uint32_t colours[4]{}; };
struct ArrowCorner { float x, y, u, v, current; };
std::vector<ArrowCorner> routeArrows(const RouteArrows& arrows, const std::vector<float>& xy, const std::vector<float>& along);   // triangles, screen pixels
}  // namespace iosmaps::core
