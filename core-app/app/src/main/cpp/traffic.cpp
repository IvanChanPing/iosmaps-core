// traffic.cpp — see traffic.hpp.
#include "traffic.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <zlib.h>
extern "C" {   // core-app/navcam/src/traffic_join.rs, same field order
struct TrafficRange { std::uint32_t first, count; };
struct TrafficRoads { const float* xy; std::size_t points; const TrafficRange* sections; std::size_t sectionCount; const TrafficRange* roads; std::size_t roadCount;
                      const std::uint32_t* origin; std::size_t origins; const TrafficRange* originSections; const float* z; };
struct TrafficStroke { std::uint32_t speed, side, road; TrafficRange points; };
struct TrafficStrokes;
TrafficStrokes* traffic_join(const std::uint8_t* skeleton, std::size_t skeletonBytes, const std::uint8_t* live, std::size_t liveBytes, const TrafficRoads* roads, std::size_t* misfits);
std::uint32_t traffic_look(std::uint32_t speed, std::uint32_t roadType, std::uint32_t zoom, bool raised, float* width, float* side);
const TrafficStroke* traffic_strokes(const TrafficStrokes*, const float** xy, const float** z, std::size_t* points, std::size_t* count);
void traffic_free(TrafficStrokes*);
struct TrafficIncidentIn { double lat, lon; std::uint32_t kind, from, to; std::int64_t changed; };   // traffic.rs Incident
struct TrafficIncidents;
TrafficIncidents* traffic_incidents(const std::uint8_t* live, std::size_t bytes, const TrafficIncidentIn** list, std::size_t* count, const std::uint32_t** lengths,
                                    const std::uint8_t** packed, std::size_t* packedBytes, std::size_t* raw);
void traffic_incidents_free(TrafficIncidents*);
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
std::vector<OffsetRun> runs(const Strokes& strokes, std::vector<float>& offset) {
    std::map<std::tuple<int, std::uint32_t>, OffsetRun> groups;   // (3 - speed, road type)
    offset.assign(strokes.xy.size() / 2, 0.f);
    for (const auto& s : strokes.list) {
        auto& g = groups[{3 - int(s.speed), s.roadType}];
        if (g.attrs.empty()) g.attrs = {{1, s.roadType}, {kSpeed, s.speed}, {kRaised, strokes.z.empty() ? 0u : 1u}};
        g.strips.push_back({s.first, s.count, {}});
        // Which side of the road; how far is the batch's sideOffset. Driving side 0 = right, 1 = left (live tiles of ten cities, 2026-12-25).
        std::fill_n(offset.begin() + s.first, s.count, s.side ? -kOffsetRange : kOffsetRange);
    }
    std::vector<OffsetRun> out;
    for (auto& [key, g] : groups) out.push_back(std::move(g));
    return out;
}
static StyledTile styleAtZoom(const MeshStyle& mesh, int zoom) {
    StyledTile out;
    out.features = mesh.features.size();
    std::uint32_t order = 0;
    for (const auto& f : mesh.features) {
        const auto& a = mesh.attrs[f.attrs];
        const auto *road = attrValue(a, 1), *speed = attrValue(a, kSpeed), *raised = attrValue(a, kRaised);
        float width = 0, side = 0;
        const auto argb = road && speed ? traffic_look(*speed, *road, std::uint32_t(zoom < 0 ? 0 : zoom), raised && *raised, &width, &side) : 0u;
        ++order;
        if (!argb || !f.indexCount) { ++out.invisible; continue; }
        out.batches.push_back({DrawBatch::Kind::Line, f.firstIndex, f.indexCount, argb, width / 2, order, 7});
        out.batches.back().once = true;
        out.batches.back().sideOffset = side;
    }
    return out;
}
StyledTile style(const MeshStyle& mesh, int zoom) { return styleAround(std::clamp(zoom, 0, 23), [&](int z, bool) { return styleAtZoom(mesh, z); }); }
std::vector<TrafficIncident> incidents(const std::vector<std::uint8_t>& live, const TileKey& key, const style::Sheet& sheet, bool& readable) {
    const TrafficIncidentIn* all = nullptr;
    const std::uint32_t* lengths = nullptr;
    const std::uint8_t* packed = nullptr;
    std::size_t count = 0, packedBytes = 0, raw = 0;
    struct Free { void operator()(TrafficIncidents* i) const { traffic_incidents_free(i); } };
    const std::unique_ptr<TrafficIncidents, Free> read(traffic_incidents(live.data(), live.size(), &all, &count, &lengths, &packed, &packedBytes, &raw));
    readable = read != nullptr;
    if (!count) return {};
    std::string text(raw <= (4u << 20) ? raw : 0, '\0');   // OURS: more than 4 MB can only be a broken tile; the icons show without texts then
    uLongf unpacked = uLongf(text.size());
    if (text.empty() || uncompress(reinterpret_cast<Bytef*>(text.data()), &unpacked, packed, uLong(packedBytes)) != Z_OK) unpacked = 0;
    std::vector<std::size_t> starts(3 * count + 1);
    for (std::size_t i = 0; i < 3 * count; ++i) starts[i + 1] = starts[i] + lengths[i];
    const auto words = [&](std::size_t i) {   // without blanks at the ends: Apple sends " " for no street
        if (starts[i + 1] > unpacked) return std::string();
        const auto s = text.substr(starts[i], lengths[i]);
        const auto a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    std::map<std::uint32_t, std::array<std::uint8_t, 24>> looks;   // by kind
    std::vector<TrafficIncident> out;
    const double n = std::exp2(key.z);
    for (std::size_t k = 0; k < count; ++k) {
        const auto& i = all[k];
        const double s = std::sin(std::clamp(i.lat, -85.05, 85.05) * 3.141592653589793 / 180);
        const double x = (i.lon + 180) / 360 * n, y = (0.5 - std::log((1 + s) / (1 - s)) / (4 * 3.141592653589793)) * n;
        if (std::floor(x) != double(key.x) || std::floor(y) != double(key.y)) continue;   // the live tile covers more than this map tile
        const auto [look, fresh] = looks.try_emplace(i.kind);
        if (fresh) {
            const style::Attrs attrs{{5, 3}, {6, 222}, {10, 13}, {65536, 0}, {65537, 0}, {65544, i.kind}, {65605, 2}, {65617, 0}, {65627, 2}};
            const int found = sheet.match(attrs);   // none for kinds without a look, such as plain slow traffic
            constexpr int kSteps[] = {-1, 2, -2, 3, -3, 4, 5, 1, -4};   // PID 189 on the normal size 4, as in transit.cpp stationLook
            for (int z = 0; found >= 0 && z < int(look->second.size()); ++z) {
                const auto v = sheet.resolve(found, attrs, z);
                if (v.has(91) && !v.integer(91)) continue;
                const auto step = v.integer(189);
                look->second[std::size_t(z)] = std::uint8_t(std::clamp(4 + (step >= 1 && step <= 9 ? kSteps[step - 1] : 0), 1, 9));
            }
        }
        if (std::none_of(look->second.begin(), look->second.end(), [](auto v) { return v != 0; })) continue;
        out.push_back({i.lat, i.lon, i.kind, float(i.from), i.to == 255 ? 100.f : float(i.to), look->second, words(3 * k), words(3 * k + 1), i.changed});
    }
    return out;
}
}  // namespace iosmaps::core::traffic
