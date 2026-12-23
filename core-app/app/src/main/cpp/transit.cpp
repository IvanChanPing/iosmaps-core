// transit.cpp — see transit.hpp.
#include "transit.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
extern "C" {   // core-app/navcam/src/transit_layout.rs, same field order
struct TransitTile;
struct TransitLayout;
struct TransitLine { std::uint32_t system, rgb, first, count; };
struct TransitLook { float width, gap, outline; std::uint32_t group, mergeColour, mergeOver; };
struct TransitStrip { std::uint32_t line, first, count; float ends[4]; };
TransitTile* transit_read(const std::uint8_t* systems, std::size_t systemsBytes, const std::uint8_t* network, std::size_t networkBytes, std::uint32_t* curves);
const TransitLine* transit_lines(const TransitTile*, const std::uint32_t** attrs, std::size_t* count);
TransitLayout* transit_layout(const TransitTile*, const TransitLook* looks, std::size_t count, float point, float slide);
const TransitStrip* transit_strips(const TransitLayout*, const float** xy, const float** offset, std::size_t* count);
void transit_layout_free(TransitLayout*);
void transit_free(TransitTile*);
}
namespace iosmaps::core::transit {
namespace {
// Our own attribute numbers on kind-8 features, never sent to the stylesheet. Widths are hundredths of a point.
constexpr std::uint32_t kZoom = 2000, kGroup = 2001, kFill = 2002, kEdge = 2003, kWidth = 2004, kOutline = 2005;
struct Zooms { int from, to; };
// Whole zooms one tile is laid out for: those it is shown at (data zooms 10, 13, 14, 15) and one more on each side for the change-over.
// The looks stay the same from zoom 18 on (stylesheet).
Zooms zoomsOf(int z) { return z >= 15 ? Zooms{14, 18} : z >= 13 ? Zooms{z - 1, z + 1} : Zooms{z - 1, 13}; }
struct Paint { TransitLook look{}; std::uint32_t fill = 0, edge = 0; };

// iOS TransitLine::_resolveStyle 0x1b6e9fa80. No fill in the style = the line's own colour; tints pull a colour toward white.
Paint paintOf(const style::Sheet& sheet, int styleIndex, const style::Attrs& attrs, std::uint32_t rgb, int zoom) {
    Paint p;
    const auto v = sheet.resolve(styleIndex, attrs, zoom);
    if (v.has(91) && v.integer(91) == 0) return p;
    p.fill = 0xFF000000u | rgb;
    v.colour(style::kFillColour, p.fill);
    v.colour(style::kCasingColour, p.edge);
    const auto tint = [&](std::uint32_t pid, std::uint32_t& argb) {
        float t = 0;
        if (!(argb >> 24) || !v.number(pid, t)) return;
        std::uint32_t out = argb & 0xFF000000u;
        for (int s = 0; s < 24; s += 8) {
            const float c = float(argb >> s & 255) / 255;
            out |= std::uint32_t(std::lround(std::clamp(1 + (c - 1) * t, 0.f, 1.f) * 255)) << s;
        }
        argb = out;
    };
    tint(276, p.fill); tint(277, p.edge);
    v.number(style::kWidth, p.look.width); v.number(264, p.look.gap); v.number(style::kCasingWidth, p.look.outline);
    p.look.group = v.integer(style::kOrder);
    p.look.mergeColour = v.integer(265);
    p.look.mergeOver = v.has(267) ? v.integer(267) : 0xFFFFFFFFu;
    if (!(p.fill >> 24) || !(p.look.width > 0)) p.look.width = 0;   // hidden
    return p;
}
// Height of the ground at a point of tile `key` (tile units, y up); false where no street tile is known.
bool groundAt(const std::vector<Ground>& ground, const TileKey& key, float x, float y, float& metres) {
    const double n = std::exp2(key.z), wx = (key.x + double(x)) / n, wy = (key.y + 1 - double(y)) / n;   // world 0..1, y down
    for (const auto& g : ground) {
        const double m = std::exp2(g.key.z), u = wx * m - g.key.x, v = g.key.y + 1 - wy * m;
        if (u >= 0 && u <= 1 && v >= 0 && v <= 1 && g.raster->metresAt(float(u), float(v), metres)) return true;
    }
    return false;
}
struct Free { void operator()(TransitTile* t) const { transit_free(t); } void operator()(TransitLayout* l) const { transit_layout_free(l); } };
}  // namespace

TileMesh build(const std::vector<std::uint8_t>& tile, const TileKey& key, std::shared_ptr<const style::Sheet> sheet, const std::vector<Ground>& ground,
               Stats& stats) {
    const auto systems = readTileChapter(tile.data(), tile.size(), 128), network = readTileChapter(tile.data(), tile.size(), 129);
    std::vector<OffsetRun> runs;
    std::vector<float> xy, z, offset;
    std::uint32_t curves = 0;
    std::unique_ptr<TransitTile, Free> read;
    stats.readable = systems.empty() || network.empty();
    if (!stats.readable) read.reset(transit_read(systems.data(), systems.size(), network.data(), network.size(), &curves));
    if (read) {
        stats.readable = true; stats.curves = curves != 0;
        const std::uint32_t* numbers = nullptr;
        std::size_t count = 0;
        const TransitLine* lines = transit_lines(read.get(), &numbers, &count);
        stats.lines = count;
        // App side of the match (values from the stylesheet's match graph): standard map, day, 65549 = 2, 65550 = 0 nothing selected.
        std::vector<std::pair<int, style::Attrs>> styles;
        for (std::size_t i = 0; i < count; ++i) {
            std::map<std::uint32_t, std::uint32_t> a;
            for (std::uint32_t k = 0; k < lines[i].count; ++k) a[numbers[lines[i].first + 2 * k]] = numbers[lines[i].first + 2 * k + 1];
            for (const auto& [k, v] : {std::pair<std::uint32_t, std::uint32_t>{65536, 0}, {65537, 0}, {65549, 2}, {65550, 0}, {65605, 2}, {65617, 0}}) a[k] = v;
            style::Attrs attrs(a.begin(), a.end());
            const int s = sheet->match(attrs);
            stats.unstyled += s < 0;
            styles.emplace_back(s, std::move(attrs));
        }
        const double metres = 40075016.686 / std::exp2(key.z) / std::cosh(3.141592653589793 * (1 - 2 * (key.y + 0.5) / std::exp2(key.z)));
        const auto range = zoomsOf(key.z);
        for (int zoom = range.from; zoom <= range.to; ++zoom) {
            std::vector<Paint> paint(count);
            std::vector<TransitLook> looks(count);
            for (std::size_t i = 0; i < count; ++i) {
                if (styles[i].first >= 0) paint[i] = paintOf(*sheet, styles[i].first, styles[i].second, lines[i].rgb, zoom);
                looks[i] = paint[i].look;
            }
            // Style zoom z shows the world 512 x 2^z points wide (camera.cpp styleZoom, pixelsPerWorld).
            const std::unique_ptr<TransitLayout, Free> laid(transit_layout(read.get(), looks.data(), count, float(std::exp2(key.z - zoom) / 512), float(25 / metres)));
            const float *points = nullptr, *offsets = nullptr;
            std::size_t strips = 0;
            const TransitStrip* list = transit_strips(laid.get(), &points, &offsets, &strips);
            stats.strips += strips;
            // One feature per look. OURS: inside a group lines are drawn look by look, iOS track piece by track piece.
            std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t>, std::size_t> of;
            for (std::size_t i = 0; i < strips; ++i) {
                const auto& s = list[i];
                const auto& p = paint[s.line];
                const auto width = std::uint32_t(std::lround(p.look.width * 100)), outline = std::uint32_t(std::lround(p.look.outline * 100));
                const auto [at, fresh] = of.try_emplace({p.look.group, p.fill, p.edge, width, outline}, runs.size());
                if (fresh) runs.push_back({{{kZoom, std::uint32_t(zoom)}, {kGroup, p.look.group}, {kFill, p.fill}, {kEdge, p.edge}, {kWidth, width}, {kOutline, outline}}, {}});
                OffsetStrip out{std::uint32_t(offset.size()), 0, {s.ends[0], s.ends[1], s.ends[2], s.ends[3]}};
                const auto add = [&](float x, float y, float o) {
                    float h = 0;
                    if (!ground.empty() && groundAt(ground, key, x, y, h)) ++stats.raised;
                    xy.push_back(x); xy.push_back(y); z.push_back(h); offset.push_back(o); ++out.count;
                };
                for (std::uint32_t k = s.first; k < s.first + s.count; ++k) {
                    const float *b = points + 2 * std::size_t{k}, ob = offsets[k];
                    if (k > s.first && !ground.empty()) {   // more points on long straight pieces, so that they follow the hills (about 20 m; OURS)
                        const float *a = b - 2, oa = offsets[k - 1];
                        const int steps = std::min(256, int(std::hypot(b[0] - a[0], b[1] - a[1]) * float(metres) / 20));
                        for (int j = 1; j < steps; ++j) { const float t = float(j) / float(steps); add(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, oa + (ob - oa) * t); }
                    }
                    add(b[0], b[1], ob);
                }
                runs[at->second].strips.push_back(out);
            }
        }
    }
    return buildOffsetStrokeMesh(8, std::move(sheet), xy, z, offset, runs);
}

StyledTile style(const MeshStyle& mesh, int zoom) {
    StyledTile out;
    out.features = mesh.features.size();
    std::uint32_t from = 99, to = 0;
    for (const auto& a : mesh.attrs) if (const auto* z = attrValue(a, kZoom)) { from = std::min(from, *z); to = std::max(to, *z); }
    const auto want = std::uint32_t(std::clamp(zoom, 0, 23));
    const auto use = std::min(std::max(want, from), std::max(from, to));
    for (const bool edge : {true, false}) for (const auto& f : mesh.features) {
        const auto& a = mesh.attrs[f.attrs];
        const auto n = [&](std::uint32_t key) { const auto* v = attrValue(a, key); return v ? *v : 0u; };
        if (n(kZoom) != use || !f.indexCount) { out.invisible += !edge; continue; }
        const float half = float(n(kWidth)) / 200, more = float(n(kOutline)) / 100;
        const auto argb = n(edge ? kEdge : kFill);
        if (!(argb >> 24) || (edge && !(more > 0))) continue;
        out.batches.push_back({DrawBatch::Kind::Line, f.firstIndex, f.indexCount, argb, edge ? half + more : half, n(kGroup) * 2 + (edge ? 0 : 1), 8});
    }
    return out;
}
}  // namespace iosmaps::core::transit
