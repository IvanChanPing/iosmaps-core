// traffic.cpp — see traffic.hpp.
#include "traffic.hpp"
extern "C" {   // core-app/navcam/src/traffic_join.rs, same field order
struct TrafficRange { std::uint32_t first, count; };
struct TrafficRoads { const float* xy; std::size_t points; const TrafficRange* sections; std::size_t sectionCount; const TrafficRange* roads; std::size_t roadCount;
                      const std::uint32_t* origin; std::size_t origins; const TrafficRange* originSections; };
struct TrafficStroke { std::uint32_t speed, side, road; TrafficRange points; };
struct TrafficStrokes;
TrafficStrokes* traffic_join(const std::uint8_t* skeleton, std::size_t skeletonBytes, const std::uint8_t* live, std::size_t liveBytes, const TrafficRoads* roads, std::size_t* misfits);
const TrafficStroke* traffic_strokes(const TrafficStrokes*, const float** xy, std::size_t* points, std::size_t* count);
void traffic_free(TrafficStrokes*);
}
namespace iosmaps::core::traffic {
Strokes join(const ShapeLayer& roads, const std::vector<std::uint8_t>& skeleton, const std::vector<std::uint8_t>& live) {
    Strokes out;
    std::vector<TrafficRange> sections, features(roads.attrs.empty() ? 0 : roads.attrs.size() - 1), origins;
    sections.reserve(roads.shapes.size());
    for (std::size_t i = 0; i < roads.shapes.size(); ++i) {
        sections.push_back({roads.shapes[i].start, roads.shapes[i].count});
        if (const auto a = roads.shapeAttrs[i]) {   // attribute list a belongs to line feature a - 1, whose shapes follow each other
            auto& f = features[a - 1];
            if (!f.count) f.first = static_cast<std::uint32_t>(i);
            ++f.count;
        }
    }
    for (const auto& s : roads.originShapes) origins.push_back({s.start, s.count});
    const TrafficRoads in{roads.xy.data(), roads.xy.size() / 2, sections.data(), sections.size(), features.data(), features.size(),
                          roads.origin.data(), origins.size() == sections.size() ? roads.origin.size() : 0, origins.data()};
    TrafficStrokes* joined = traffic_join(skeleton.data(), skeleton.size(), live.data(), live.size(), &in, &out.misfits);
    if (!joined) return out;
    out.readable = true;
    const float* xy = nullptr;
    std::size_t points = 0, count = 0;
    const TrafficStroke* list = traffic_strokes(joined, &xy, &points, &count);
    out.xy.assign(xy, xy + 2 * points);
    out.list.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* type = attrValue(roads.attrs[list[i].road + 1], 1);
        out.list.push_back({list[i].speed, list[i].side, type ? *type : 0, list[i].points.first, list[i].points.count});
    }
    traffic_free(joined);
    return out;
}
}  // namespace iosmaps::core::traffic
