// traffic.cpp — see traffic.hpp.
#include "traffic.hpp"
#include <map>
#include <tuple>
extern "C" {   // core-app/navcam/src/traffic_join.rs, same field order
struct TrafficRange { std::uint32_t first, count; };
struct TrafficRoads { const float* xy; std::size_t points; const TrafficRange* sections; std::size_t sectionCount; const TrafficRange* roads; std::size_t roadCount;
                      const std::uint32_t* origin; std::size_t origins; const TrafficRange* originSections; const float* z; };
struct TrafficStroke { std::uint32_t speed, side, road; TrafficRange points; };
struct TrafficStrokes;
TrafficStrokes* traffic_join(const std::uint8_t* skeleton, std::size_t skeletonBytes, const std::uint8_t* live, std::size_t liveBytes, const TrafficRoads* roads, std::size_t* misfits);
std::uint32_t traffic_look(std::uint32_t speed, std::uint32_t roadType, std::uint32_t zoom, bool raised, float* width);
const TrafficStroke* traffic_strokes(const TrafficStrokes*, const float** xy, const float** z, std::size_t* points, std::size_t* count);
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
                          roads.origin.data(), origins.size() == sections.size() ? roads.origin.size() : 0, origins.data(),
                          roads.z.size() * 2 == roads.xy.size() ? roads.z.data() : nullptr};
    TrafficStrokes* joined = traffic_join(skeleton.data(), skeleton.size(), live.data(), live.size(), &in, &out.misfits);
    if (!joined) return out;
    out.readable = true;
    const float *xy = nullptr, *z = nullptr;
    std::size_t points = 0, count = 0;
    const TrafficStroke* list = traffic_strokes(joined, &xy, &z, &points, &count);
    out.xy.assign(xy, xy + 2 * points);
    if (z) out.z.assign(z, z + points);
    out.list.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* type = attrValue(roads.attrs[list[i].road + 1], 1);
        out.list.push_back({list[i].speed, list[i].side, type ? *type : 0, list[i].points.first, list[i].points.count});
    }
    traffic_free(joined);
    return out;
}
namespace { constexpr std::uint32_t kSpeed = 1000, kRaised = 1001; }   // our own attribute numbers on kind-7 features, never sent to the stylesheet
std::vector<StrokeRun> runs(const Strokes& strokes) {
    std::map<std::tuple<int, std::uint32_t>, StrokeRun> groups;   // (3 - speed, road type)
    for (const auto& s : strokes.list) {
        auto& g = groups[{3 - int(s.speed), s.roadType}];
        if (g.attrs.empty()) g.attrs = {{1, s.roadType}, {kSpeed, s.speed}, {kRaised, strokes.z.empty() ? 0u : 1u}};
        g.shapes.push_back({s.first, s.count});
    }
    std::vector<StrokeRun> out;
    for (auto& [key, g] : groups) out.push_back(std::move(g));
    return out;
}
StyledTile style(const MeshStyle& mesh, int zoom) {
    StyledTile out;
    out.features = mesh.features.size();
    std::uint32_t order = 0;
    for (const auto& f : mesh.features) {
        const auto& a = mesh.attrs[f.attrs];
        const auto *road = attrValue(a, 1), *speed = attrValue(a, kSpeed), *raised = attrValue(a, kRaised);
        float width = 0;
        const auto argb = road && speed ? traffic_look(*speed, *road, std::uint32_t(zoom < 0 ? 0 : zoom), raised && *raised, &width) : 0u;
        ++order;
        if (!argb || !f.indexCount) { ++out.invisible; continue; }
        out.batches.push_back({DrawBatch::Kind::Line, f.firstIndex, f.indexCount, argb, width / 2, order, 7});
    }
    return out;
}
}  // namespace iosmaps::core::traffic
