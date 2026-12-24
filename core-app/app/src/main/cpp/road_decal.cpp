// road_decal.cpp — see road_decal.hpp.
#include "road_decal.hpp"
#include <algorithm>
#include <array>
#include <cmath>
extern "C" {   // core-app/navcam/src/outline.rs
std::size_t decal_outline(const std::uint8_t* alpha, std::size_t w, std::size_t h, float* points, std::size_t pointRoom, std::uint32_t* lengths, std::size_t ringRoom);
}
namespace iosmaps::core {
DecalShape decalShape(const std::uint8_t* alpha, std::size_t width, std::size_t height) {
    constexpr std::size_t kPoints = 16384, kRings = 1024;
    std::vector<float> points(2 * kPoints);
    std::vector<std::uint32_t> lengths(kRings);
    const std::size_t rings = decal_outline(alpha, width, height, points.data(), kPoints, lengths.data(), kRings);
    std::vector<std::vector<float>> contours;
    std::size_t at = 0;
    for (std::size_t r = 0; r < rings; ++r) {
        auto& c = contours.emplace_back();
        for (std::uint32_t k = 0; k < lengths[r]; ++k, ++at) { c.push_back(points[2 * at] - 0.5f); c.push_back(0.5f - points[2 * at + 1]); }
    }
    DecalShape out;
    if (!contours.empty()) tessellateNonzero(contours, out.xy, out.triangles);
    return out;
}

void layDecals(std::vector<RoadDecal>& decals, const std::vector<SurfaceMesh>& surfaces) {
    constexpr float kLift = 0.02f;   // metres
    for (auto& d : decals) {
        // The road at the centre and at the four edges' middles; of several levels (bridges) the one nearest to Apple's own height.
        const float ax = d.cosine * d.width / 2, ay = d.sine * d.width / 2, bx = -d.sine * d.height / 2, by = d.cosine * d.height / 2;
        const std::array<std::array<float, 2>, 5> spot{{{d.x, d.y}, {d.x + ax, d.y + ay}, {d.x - ax, d.y - ay}, {d.x + bx, d.y + by}, {d.x - bx, d.y - by}}};
        std::array<float, 5> z;
        z.fill(NAN);
        const float reach = std::hypot(d.width, d.height) / 2;
        for (const auto& s : surfaces) {
            if (s.triangle_z.size() * 2 != s.triangles.size()) continue;
            for (std::size_t i = 0; i + 5 < s.triangles.size(); i += 6) {
                const float* t = &s.triangles[i];
                if (std::min({t[0], t[2], t[4]}) > d.x + reach || std::max({t[0], t[2], t[4]}) < d.x - reach ||
                    std::min({t[1], t[3], t[5]}) > d.y + reach || std::max({t[1], t[3], t[5]}) < d.y - reach) continue;
                const double area = (double(t[2]) - t[0]) * (double(t[5]) - t[1]) - (double(t[4]) - t[0]) * (double(t[3]) - t[1]);
                if (area == 0) continue;
                for (std::size_t k = 0; k < spot.size(); ++k) {
                    const double px = double(spot[k][0]) - t[0], py = double(spot[k][1]) - t[1];
                    const double u = (px * (double(t[5]) - t[1]) - (double(t[4]) - t[0]) * py) / area, v = ((double(t[2]) - t[0]) * py - px * (double(t[3]) - t[1])) / area;
                    if (u < -1e-6 || v < -1e-6 || u + v > 1 + 1e-6) continue;
                    const float here = float(s.triangle_z[i / 2] * (1 - u - v) + s.triangle_z[i / 2 + 1] * u + s.triangle_z[i / 2 + 2] * v) * s.z_div;
                    if (std::isnan(z[k]) || std::abs(here - d.z) < std::abs(z[k] - d.z)) z[k] = here;
                }
            }
        }
        if (!std::isnan(z[0])) d.z = z[0];
        const auto rise = [&](std::size_t a, std::size_t b) { return std::isnan(z[a]) || std::isnan(z[b]) ? 0.f : z[a] - z[b]; };
        d.slopeX = rise(1, 2); d.slopeY = rise(3, 4);
        float above = 0;   // a crest in the middle would stick through the flat shape
        for (std::size_t k = 1; k < 5; k += 2) if (!std::isnan(z[k]) && !std::isnan(z[k + 1])) above = std::max(above, std::abs(d.z - (z[k] + z[k + 1]) / 2));
        d.z += kLift + above;
    }
}

bool addRoadDecals(TileMesh& mesh, const std::map<std::uint64_t, std::shared_ptr<const DecalShape>>& shapes) {
    if (!mesh.style || mesh.style->kind != 2 || mesh.decals.empty() || mesh.heights.size() != 2 * mesh.vertices.size() || !(mesh.heightMetres > 0)) return false;
    std::map<std::uint64_t, std::vector<const RoadDecal*>> groups;
    for (const auto& d : mesh.decals) if (const auto it = shapes.find(d.material); it != shapes.end() && it->second && !it->second->triangles.empty()) groups[d.material].push_back(&d);
    if (groups.empty()) return false;
    const auto q16 = [](float v) { return static_cast<std::int16_t>(std::lrint(std::clamp(v, -1.f, 1.f) * 32767.f)); };
    auto style = std::make_shared<MeshStyle>(*mesh.style);   // read-only once shared
    const auto attrs = static_cast<std::uint32_t>(style->attrs.size());
    style->attrs.push_back({{100, kRoadDecal}});
    style->roadClass.push_back(0);
    std::size_t base = mesh.vertices.size();   // vertex the open chunk counts from
    const auto open = [&] { base = mesh.vertices.size(); mesh.chunks.push_back({static_cast<std::uint32_t>(mesh.indices.size()), 0, static_cast<std::uint32_t>(base)}); };
    open();
    for (const auto& [material, list] : groups) {
        const DecalShape& shape = *shapes.at(material);
        MeshFeature f;
        f.firstIndex = static_cast<std::uint32_t>(mesh.indices.size());
        f.attrs = attrs; f.rings = 1;
        for (const RoadDecal* d : list) {
            if (shape.xy.size() / 2 > 65536) break;
            if (mesh.vertices.size() - base + shape.xy.size() / 2 > 65536) open();
            const auto first = static_cast<std::uint32_t>(mesh.vertices.size() - base);
            for (std::size_t i = 0; i + 1 < shape.xy.size(); i += 2) {
                const float u = shape.xy[i], v = shape.xy[i + 1], lx = u * d->width, ly = v * d->height;
                const float x = d->x + d->cosine * lx - d->sine * ly, y = d->y + d->sine * lx + d->cosine * ly;
                mesh.vertices.push_back({q16((x - mesh.quant[2]) / mesh.quant[0]), q16((y - mesh.quant[3]) / mesh.quant[1]), 0, 0});
                mesh.heights.push_back(q16((d->z + u * d->slopeX + v * d->slopeY) / mesh.heightMetres)); mesh.heights.push_back(0);
            }
            for (const auto i : shape.triangles) mesh.indices.push_back(first + i);
            mesh.chunks.back().count += static_cast<std::uint32_t>(shape.triangles.size());
        }
        f.indexCount = static_cast<std::uint32_t>(mesh.indices.size()) - f.firstIndex;
        style->features.push_back(f);
        style->stripes.push_back({});
        style->materials.push_back(material);
    }
    mesh.style = std::move(style);
    return true;
}
}  // namespace iosmaps::core
