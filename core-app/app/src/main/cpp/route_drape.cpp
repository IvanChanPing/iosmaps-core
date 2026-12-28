// route_drape.cpp — see route_drape.hpp.
#include "route_drape.hpp"
#include <algorithm>
#include <cmath>
extern "C" {   // core-app/navcam/src/drape.rs
std::size_t drape_points(const double* line, std::size_t points, const double* area, double spacing, std::size_t maxExtra, double* out, std::size_t capacity);
void drape_heights(const double* points, std::size_t count, const float* route, std::size_t routeCount, const float* ground, float* out);
// core-app/navcam/src/route_traffic.rs
std::size_t route_traffic_points(const double* line, std::size_t points, double start, const std::int32_t* parts, std::size_t count, double* out, std::size_t capacity);
void route_traffic_colours(const std::int32_t* parts, std::size_t count, std::uint32_t own, const float* along, std::size_t n, std::uint32_t* out);
// core-app/navcam/src/route_arrows.rs
iosmaps::core::ArrowCorner* route_arrows(const float* xy, const float* along, std::size_t points, const double* spans, std::size_t steps, std::size_t current, bool all,
                                         double width, double point, std::size_t* count);
void route_arrows_free(iosmaps::core::ArrowCorner* p, std::size_t count);
}
static_assert(sizeof(iosmaps::core::ArrowCorner) == 20, "Corner in route_arrows.rs");
namespace iosmaps::core {
DrapedLine drapeLine(const std::vector<double>& latLon, const std::vector<float>& route, const double area[4],
                     const std::function<float(double, double)>& ground) {
    constexpr double kSpacingM = 10;
    constexpr std::size_t kMaxExtra = 3000;
    DrapedLine out;
    const std::size_t n = latLon.size() / 2;
    if (n < 2) return out;
    const std::size_t capacity = 3 * n + kMaxExtra;
    std::vector<double> points(3 * capacity);
    const std::size_t count = drape_points(latLon.data(), n, area, kSpacingM, kMaxExtra, points.data(), capacity);
    const bool own = route.size() == n;
    std::vector<float> metres(count, NAN);
    out.latLon.resize(2 * count); out.metres.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double lat = points[3 * i], lon = points[3 * i + 1];
        out.latLon[2 * i] = lat; out.latLon[2 * i + 1] = lon;
        if (!own) metres[i] = lat >= area[0] && lat <= area[2] && lon >= area[1] && lon <= area[3] ? ground(lat, lon) : NAN;
    }
    drape_heights(points.data(), count, own ? route.data() : nullptr, own ? n : 0, metres.data(), out.metres.data());
    return out;
}
float lineHeightNear(const DrapedLine& line, double lat, double lon, double withinM) {
    const double perLat = 111195, perLon = perLat * std::cos(lat * 3.141592653589793 / 180);
    double best = withinM * withinM;
    float metres = NAN;
    for (std::size_t i = 0; i + 1 < line.metres.size(); ++i) {
        const double ay = (line.latLon[2 * i] - lat) * perLat, ax = (line.latLon[2 * i + 1] - lon) * perLon;
        const double dy = (line.latLon[2 * i + 2] - lat) * perLat - ay, dx = (line.latLon[2 * i + 3] - lon) * perLon - ax;
        const double len = dx * dx + dy * dy, t = len > 0 ? std::clamp(-(ax * dx + ay * dy) / len, 0.0, 1.0) : 0;
        const double d = (ax + t * dx) * (ax + t * dx) + (ay + t * dy) * (ay + t * dy);
        if (d <= best) { best = d; metres = line.metres[i] + (line.metres[i + 1] - line.metres[i]) * float(t); }
    }
    return metres;
}
void trafficPoints(const RouteTraffic& traffic, std::vector<double>& latLon, std::vector<float>& metres, std::vector<float>& along) {
    const std::size_t n = latLon.size() / 2, capacity = n + traffic.parts.size();
    const bool raised = metres.size() == n;
    std::vector<double> line(3 * n), out(4 * capacity);
    for (std::size_t i = 0; i < n; ++i) { line[3 * i] = latLon[2 * i]; line[3 * i + 1] = latLon[2 * i + 1]; line[3 * i + 2] = raised ? metres[i] : 0; }
    const std::size_t count = route_traffic_points(line.data(), n, traffic.startM, traffic.parts.data(), traffic.parts.size() / 2, out.data(), capacity);
    if (!count) return;
    latLon.resize(2 * count); along.resize(count);
    if (raised) metres.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        latLon[2 * i] = out[4 * i]; latLon[2 * i + 1] = out[4 * i + 1]; along[i] = float(out[4 * i + 3]);
        if (raised) metres[i] = float(out[4 * i + 2]);
    }
}
std::vector<std::uint32_t> trafficColours(const RouteTraffic& traffic, std::uint32_t own, const std::vector<float>& along) {
    std::vector<std::uint32_t> out(along.size());
    route_traffic_colours(traffic.parts.data(), traffic.parts.size() / 2, own, along.data(), along.size(), out.data());
    return out;
}
std::vector<ArrowCorner> routeArrows(const RouteArrows& a, const std::vector<float>& xy, const std::vector<float>& along) {
    if (a.spans.size() < 6 || along.size() * 2 != xy.size()) return {};
    std::size_t n = 0;
    ArrowCorner* p = route_arrows(xy.data(), along.data(), along.size(), a.spans.data(), a.spans.size() / 2, std::size_t(std::max(a.current, 0)), a.all, a.width, a.point, &n);
    std::vector<ArrowCorner> out(p, p + n);
    route_arrows_free(p, n);
    return out;
}
}  // namespace iosmaps::core
