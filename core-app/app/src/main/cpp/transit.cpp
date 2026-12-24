// transit.cpp — see transit.hpp.
#include "transit.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
extern "C" {   // core-app/navcam/src/transit_layout.rs, same field order
struct TransitTile;
struct TransitLayout;
struct TransitLine { std::uint32_t system, rgb, first, count, badge, text; std::uint64_t muid; std::uint32_t name, systemName; };
struct TransitPlace { std::uint32_t piece, line; float offset; };
struct TransitLook { float width, gap, outline; std::uint32_t group, mergeColour, mergeOver, selected; };
struct TransitStrip { std::uint32_t line, first, count; float ends[4]; };
struct TransitStation { std::uint64_t muid; float x, y, from, to; std::uint32_t first, count, name; std::uint64_t parent; std::uint32_t row, rows, sign, signs; };
struct TransitTransfer { std::uint32_t point, points; float from, to; std::uint32_t first, count; };
struct TransitMark { std::uint32_t station, white, line; float dir[2], offset, length; };
TransitTile* transit_read(const std::uint8_t* systems, std::size_t systemsBytes, const std::uint8_t* network, std::size_t networkBytes, std::uint32_t* curves);
const TransitLine* transit_lines(const TransitTile*, const std::uint32_t** attrs, std::size_t* count);
TransitLayout* transit_layout(const TransitTile*, const TransitLook* looks, std::size_t count, float point, float slide);
const TransitStrip* transit_strips(const TransitLayout*, const float** xy, const float** offset, std::size_t* count);
const TransitTransfer* transit_transfers(const TransitTile*, const float** xy, std::size_t* count);
const TransitStation* transit_stations(const TransitTile*, std::size_t* count);
const TransitMark* transit_marks(const TransitLayout*, std::size_t* count);
const TransitPlace* transit_places(const TransitLayout*, std::size_t* count);
std::size_t transit_track(const TransitTile*, std::size_t piece, float* xy, std::size_t room);
const std::uint32_t* transit_stops(const TransitTile*, std::size_t station, std::size_t* count);
std::size_t transit_pieces(const TransitTile*);
void transit_layout_free(TransitLayout*);
void transit_free(TransitTile*);
}
namespace iosmaps::core::transit {
namespace {
// Our own attribute numbers on kind-8 features, never sent to the stylesheet. Widths are hundredths of a point.
constexpr std::uint32_t kZoom = 2000, kGroup = 2001, kFill = 2002, kEdge = 2003, kWidth = 2004, kOutline = 2005;
// Walks between stations lie over all lines: iOS gives them the last places in the lines' layer (0x1b7400d04, sort keys -3 and -2; taken as unsigned).
constexpr std::uint32_t kTransferGroup = 10000;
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
// How a station looks: icon size per label zoom (0 = no dot) and rank. iOS LabelIconStyleGroup::update 0x1b68ebaf0: PID 170 = what is shown
// (6 = dots, 7 = badge), 189 = size step; TransitNodeLabelFeature::newIconPart 0x1b73c7a84 adds the step (table 0x1b7739d30) to the normal
// size 4 (LabelManager). The dot art starts at size 2.
// `named`: bit z = the name is shown at label zoom z (PID 214, default on, only where a dot is drawn). `sign`: icon size of the station sign.
using SignSizes = std::array<std::uint8_t, 24>;
struct StationLook { StationMark mark; std::uint32_t named = 0; SignSizes sign{}; };
// A line is selected: 65550 = 4 (this value from the stylesheet), 65538 = 1 on that line and its stations (iOS TransitTileData::setSelectedLines
// 0x1b6ffae9c).
enum class Pick : std::uint32_t { None, Other, This };
void pick(std::map<std::uint32_t, std::uint32_t>& a, Pick p) { if (p != Pick::None) { a[65550] = 4; a[65538] = p == Pick::This; } }
void stationLook(const style::Sheet& sheet, Pick chosen, std::map<std::uint32_t, std::uint32_t> a, StationLook& look) {
    auto& [out, named, sign] = look;
    for (const auto& [k, v] : {std::pair<std::uint32_t, std::uint32_t>{65536, 0}, {65537, 0}, {65549, 2}, {65550, 0}, {65594, 0}, {65605, 2}, {65612, 1}, {65617, 0}}) a[k] = v;
    pick(a, chosen);
    const style::Attrs attrs(a.begin(), a.end());
    const int s = sheet.match(attrs);
    out.rank = 0xFFFF;
    if (s < 0) return;
    constexpr int kSteps[] = {-1, 2, -2, 3, -3, 4, 5, 1, -4};
    for (int z = 0; z < int(out.size.size()); ++z) {
        const auto v = sheet.resolve(s, attrs, z);
        if (v.has(157)) out.rank = v.integer(157);
        const auto shown = v.integer(170), step = v.integer(189);
        if ((shown != 6 && shown != 7) || (v.has(91) && v.integer(91) == 0)) continue;
        const int size = 4 + (step >= 1 && step <= 9 ? kSteps[step - 1] : 0);
        if (shown == 7) { sign[std::size_t(z)] = std::uint8_t(std::clamp(size, 1, 4)); continue; }
        if (!v.has(214) || v.integer(214)) named |= 1u << z;
        out.size[std::size_t(z)] = std::uint8_t(std::clamp(size, 2, 5));
    }
}
struct StationName { std::string text; style::Attrs attrs; float x = 0, y = 0, from = 0, to = 0, reach = 0; std::uint64_t place = 0; std::shared_ptr<const StationSign> sign; };
struct Free { void operator()(TransitTile* t) const { transit_free(t); } void operator()(TransitLayout* l) const { transit_layout_free(l); } };
}  // namespace

TileMesh build(const std::vector<std::uint8_t>& tile, const TileKey& key, std::shared_ptr<const style::Sheet> sheet, const std::vector<Ground>& ground,
               std::uint64_t selected, const BadgeArt& art, Stats& stats) {
    const auto systems = readTileChapter(tile.data(), tile.size(), 128), network = readTileChapter(tile.data(), tile.size(), 129);
    std::vector<OffsetRun> runs;
    std::vector<float> xy, z, offset;
    std::vector<StationMark> marks;
    std::vector<BadgeRow> rows;
    std::vector<StationName> stationNames;
    std::vector<TransitLineInfo> infos;
    std::vector<TransitTrack> tracks;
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
        const auto lineIs = [&](std::uint32_t i) { return !selected ? Pick::None : lines[i].muid == selected ? Pick::This : Pick::Other; };
        const auto anyIs = [&](const std::uint32_t* list, std::size_t n) { return !selected ? Pick::None : std::any_of(list, list + n, [&](auto i) { return lines[i].muid == selected; }) ? Pick::This : Pick::Other; };
        // App side of the match (values from the stylesheet's match graph): standard map, day, 65549 = 2, 65550 = 0 nothing selected.
        std::vector<std::pair<int, style::Attrs>> styles;
        for (std::size_t i = 0; i < count; ++i) {
            std::map<std::uint32_t, std::uint32_t> a;
            for (std::uint32_t k = 0; k < lines[i].count; ++k) a[numbers[lines[i].first + 2 * k]] = numbers[lines[i].first + 2 * k + 1];
            for (const auto& [k, v] : {std::pair<std::uint32_t, std::uint32_t>{65536, 0}, {65537, 0}, {65549, 2}, {65550, 0}, {65605, 2}, {65617, 0}}) a[k] = v;
            // Owner 2026-12-24: bus lines (kinds 200 and 700) only when that very bus was tapped. Apple's stylesheet draws them all.
            if (const auto kind = a.find(37); kind != a.end() && (kind->second / 100 == 7 || kind->second / 100 == 2) && lineIs(std::uint32_t(i)) != Pick::This) {
                styles.emplace_back(-1, style::Attrs{});
                continue;
            }
            pick(a, lineIs(std::uint32_t(i)));
            style::Attrs attrs(a.begin(), a.end());
            const int s = sheet->match(attrs);
            stats.unstyled += s < 0;
            styles.emplace_back(s, std::move(attrs));
        }
        const double metres = 40075016.686 / std::exp2(key.z) / std::cosh(3.141592653589793 * (1 - 2 * (key.y + 0.5) / std::exp2(key.z)));
        std::size_t stops = 0;
        const TransitStation* stations = transit_stations(read.get(), &stops);
        std::vector<StationMark> looksOf(stops);
        std::vector<Pick> onLine(stops, Pick::None);
        std::map<std::vector<std::uint32_t>, StationLook> known;   // many stations share their attributes
        std::vector<std::pair<std::size_t, const StationLook*>> signed_;   // stations with a name and a sign
        std::vector<std::pair<std::size_t, std::uint32_t>> named;   // stations with a name, and the zooms it is shown at
        for (std::size_t i = 0; i < stops; ++i) {
            const auto& s = stations[i];
            const std::uint32_t* at = numbers + s.first;
            std::size_t calls = 0;
            const auto* call = transit_stops(read.get(), i, &calls);
            onLine[i] = std::max(anyIs(call, calls), anyIs(numbers + s.row, s.rows));
            std::vector<std::uint32_t> kind(at, at + 2 * std::size_t{s.count});
            kind.push_back(std::uint32_t(onLine[i]));
            const auto [it, fresh] = known.try_emplace(std::move(kind));
            if (fresh) { std::map<std::uint32_t, std::uint32_t> a; for (std::uint32_t k = 0; k < s.count; ++k) a[at[2 * k]] = at[2 * k + 1]; stationLook(*sheet, onLine[i], std::move(a), it->second); }
            const auto& look = it->second;
            auto& m = looksOf[i] = look.mark;
            const bool here = s.name != 0xFFFFFFFFu && s.x >= 0 && s.x < 1 && s.y >= 0 && s.y < 1;
            if (here && look.named) named.push_back({i, look.named});
            if (here && std::any_of(look.sign.begin(), look.sign.end(), [](auto v) { return v != 0; })) signed_.push_back({i, &look});
            const double n = std::exp2(key.z);
            m.muid = s.muid; m.place = s.parent ? s.parent : s.muid; m.from = s.from; m.to = s.to;
            m.lon = (key.x + double(s.x)) / n * 360 - 180;
            m.lat = std::atan(std::sinh(3.141592653589793 * (1 - 2 * (key.y + 1 - double(s.y)) / n))) * 180 / 3.141592653589793;
            ++stats.stations; stats.plain += std::all_of(m.size.begin(), m.size.end(), [](auto v) { return v == 0; });
        }
        // Badges: the look of the LINE says from which zoom (iOS LabelLineStyleGroup 0x1b6911148: PID 128 on, default yes; 121 first zoom).
        const auto names = readTileChapter(tile.data(), tile.size(), 10);
        const auto textAt = [&](std::uint32_t at) {
            std::string s;
            for (std::size_t k = at; k < names.size() && names[k] && s.size() < 64; ++k) s.push_back(char(names[k]));
            return s;
        };
        for (const auto& [i, zooms] : named) {
            const auto& s = stations[i];
            StationName n;
            n.text = textAt(s.name);
            if (n.text.empty()) continue;
            std::map<std::uint32_t, std::uint32_t> a;
            for (std::uint32_t k = 0; k < s.count; ++k) a[numbers[s.first + 2 * k]] = numbers[s.first + 2 * k + 1];
            for (const auto& [k, v] : {std::pair<std::uint32_t, std::uint32_t>{65536, 0}, {65537, 0}, {65549, 2}, {65550, 0}, {65605, 0}, {65617, 0}}) a[k] = v;
            pick(a, onLine[i]);
            n.attrs.assign(a.begin(), a.end());
            n.x = s.x; n.y = s.y; n.place = s.parent ? s.parent : s.muid;
            int first = 0, end = 24;
            while (!(zooms >> first & 1)) ++first;
            for (end = first; end < 24 && (zooms >> end & 1);) ++end;
            n.from = std::max(float(first), s.from); n.to = std::min(float(end), s.to);
            constexpr float kReach[] = {2.5f, 3, 3.5f, 6};   // white mark with its edge, points (picture()); the largest at these zooms
            n.reach = kReach[std::clamp(int(*std::max_element(looksOf[i].size.begin(), looksOf[i].size.end())), 2, 5) - 2];
            if (n.from < n.to) stationNames.push_back(std::move(n));
        }
        stats.names = stationNames.size();
        std::vector<std::uint32_t> badgeZooms(count), badgeRank(count);
        for (std::size_t i = 0; i < count; ++i) {
            if (styles[i].first < 0 || lines[i].badge == 0xFFFFFFFFu) continue;
            for (int z = 8; z < 24; ++z) {
                const auto v = sheet->resolve(styles[i].first, styles[i].second, z);
                float first = 0;
                v.number(121, first);
                if (float(z) >= first && !(v.has(128) && !v.integer(128)) && !(v.has(91) && !v.integer(91))) badgeZooms[i] |= 1u << z;
                if (z == 13) badgeRank[i] = v.has(157) ? v.integer(157) : 0xFFFF;
            }
        }
        using BadgeKey = std::tuple<std::uint32_t, std::string, std::uint32_t>;   // type, text, colour
        std::map<BadgeKey, std::shared_ptr<const Picture>> drawn;
        const float* walks = nullptr;
        std::size_t walkCount = 0;
        const TransitTransfer* transfers = transit_transfers(read.get(), &walks, &walkCount);
        std::vector<std::pair<int, style::Attrs>> walkStyles;   // attributes as for a line (iOS createFeatures 0x1b6fea4c4)
        for (std::size_t i = 0; i < walkCount; ++i) {
            std::map<std::uint32_t, std::uint32_t> a;
            for (std::uint32_t k = 0; k < transfers[i].count; ++k) a[numbers[transfers[i].first + 2 * k]] = numbers[transfers[i].first + 2 * k + 1];
            for (const auto& [k, v] : {std::pair<std::uint32_t, std::uint32_t>{65536, 0}, {65537, 0}, {65549, 2}, {65550, 0}, {65605, 2}, {65617, 0}}) a[k] = v;
            pick(a, selected ? Pick::Other : Pick::None);
            style::Attrs attrs(a.begin(), a.end());
            const int s = sheet->match(attrs);
            stats.unstyled += s < 0;
            walkStyles.emplace_back(s, std::move(attrs));
        }
        stats.transfers = walkCount;
        // Signs: one label per station with the zooms it is shown at; its badges = the lines in the tile's order, the same badge once, 8 at most
        // (iOS TransitNodeLabelFeature::newGraphicAnnotationPart 0x1b73c6c10, PID 132 default).
        for (const auto& [i, look] : signed_) {
            const auto& s = stations[i];
            auto sign = std::make_shared<StationSign>();
            sign->station = s.muid; sign->size = look->sign;
            sign->systems.assign(numbers + s.sign, numbers + s.sign + s.signs);
            StationName n;
            n.text = textAt(s.name);
            if (n.text.empty()) continue;
            std::map<std::uint32_t, std::uint32_t> a;
            for (std::uint32_t k = 0; k < s.count; ++k) a[numbers[s.first + 2 * k]] = numbers[s.first + 2 * k + 1];
            for (const auto& [k, v] : {std::pair<std::uint32_t, std::uint32_t>{65536, 0}, {65537, 0}, {65549, 2}, {65550, 0}, {65605, 0}, {65617, 0}}) a[k] = v;
            pick(a, onLine[i]);
            if (const auto mode = a.find(37); mode != a.end()) sign->mode = mode->second;
            for (std::uint32_t k = 0; k < s.rows && sign->row.size() < 8; ++k) {
                const auto line = numbers[s.row + k];
                const auto& l = lines[line];
                if (l.badge == 0xFFFFFFFFu) continue;
                // OURS: under a name every badge keeps its colour, also when another line is selected.
                const auto fill = !selected && styles[line].first >= 0 ? paintOf(*sheet, styles[line].first, styles[line].second, l.rgb, 16).fill : 0;
                const BadgeKey want{l.badge, l.text == 0xFFFFFFFFu ? std::string() : textAt(l.text), fill >> 24 ? fill : 0xFF000000u | l.rgb};
                const auto made = drawn.try_emplace(want);
                if (made.second) { if (art) made.first->second = art(std::get<0>(want), std::get<1>(want), std::get<2>(want)); stats.noPicture += !made.first->second; }
                const auto& picture = made.first->second;
                if (!picture) continue;
                auto key = "row:" + std::to_string(l.badge) + ":" + std::to_string(std::get<2>(want)) + ":" + std::to_string(picture->w) + "x" + std::to_string(picture->h) + ":" + std::get<1>(want);
                const auto same = std::find_if(sign->row.begin(), sign->row.end(), [&](const auto& b) { return b.key == key; });
                if (same == sign->row.end()) sign->row.push_back({std::move(key), picture, {l.muid}}); else same->lines.push_back(l.muid);
            }
            int first = 0, end = 24;
            while (!sign->size[std::size_t(first)]) ++first;
            for (end = first; end < 24 && sign->size[std::size_t(end)];) ++end;
            n.attrs.assign(a.begin(), a.end());
            n.x = s.x; n.y = s.y; n.place = s.parent ? s.parent : s.muid;
            n.from = std::max(float(first), s.from); n.to = std::min(float(end), s.to);
            n.sign = std::move(sign);
            if (n.from < n.to) { stationNames.push_back(std::move(n)); ++stats.signs; }
        }
        // Adds a strip of n points to a run; `side` = offset per point, null = none.
        const auto lay = [&](std::size_t run, const float* ends, const float* points, const float* side, std::uint32_t n) {
            OffsetStrip out{std::uint32_t(offset.size()), 0, {ends[0], ends[1], ends[2], ends[3]}};
            const auto add = [&](float x, float y, float o) {
                float h = 0;
                if (!ground.empty() && groundAt(ground, key, x, y, h)) ++stats.raised;
                xy.push_back(x); xy.push_back(y); z.push_back(h); offset.push_back(o); ++out.count;
            };
            for (std::uint32_t k = 0; k < n; ++k) {
                const float *b = points + 2 * std::size_t{k}, ob = side ? side[k] : 0;
                // More points on long straight pieces, so that they follow the hills: about every 20 m, 200 m in the tiles for a whole city
                // (those were up to 5 MB each and kept being dropped and built again, phone log 2026-12-24; OURS).
                if (k > 0 && !ground.empty()) {
                    const float *a = b - 2, oa = side ? side[k - 1] : 0;
                    const int steps = std::min(256, int(std::hypot(b[0] - a[0], b[1] - a[1]) * float(metres) / (key.z < 13 ? 200 : 20)));
                    for (int j = 1; j < steps; ++j) { const float t = float(j) / float(steps); add(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, oa + (ob - oa) * t); }
                }
                add(b[0], b[1], ob);
            }
            runs[run].strips.push_back(out);
        };
        for (std::size_t i = 0; i < count; ++i)
            infos.push_back({lines[i].muid, lines[i].name == 0xFFFFFFFFu ? std::string() : textAt(lines[i].name), lines[i].systemName == 0xFFFFFFFFu ? std::string() : textAt(lines[i].systemName),
                             lines[i].text == 0xFFFFFFFFu ? std::string() : textAt(lines[i].text), 0xFF000000u | lines[i].rgb});
        tracks.resize(transit_pieces(read.get()));
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            std::vector<float> track(transit_track(read.get(), i, nullptr, 0));
            transit_track(read.get(), i, track.data(), track.size());
            for (std::size_t k = 0; k + 1 < track.size(); k += 2)
                tracks[i].track.push_back({(key.x + double(track[k])) / std::exp2(key.z), (key.y + 1 - double(track[k + 1])) / std::exp2(key.z)});
        }
        const auto range = zoomsOf(key.z);
        for (int zoom = range.from; zoom <= range.to; ++zoom) {
            std::vector<Paint> paint(count);
            std::vector<TransitLook> looks(count);
            for (std::size_t i = 0; i < count; ++i) {
                if (styles[i].first >= 0) paint[i] = paintOf(*sheet, styles[i].first, styles[i].second, lines[i].rgb, zoom);
                paint[i].look.selected = lineIs(std::uint32_t(i)) == Pick::This;
                looks[i] = paint[i].look;
            }
            // Style zoom z shows the world 512 x 2^z points wide (camera.cpp styleZoom, pixelsPerWorld).
            const std::unique_ptr<TransitLayout, Free> laid(transit_layout(read.get(), looks.data(), count, float(std::exp2(key.z - zoom) / 512), float(25 / metres)));
            std::size_t found = 0;
            const TransitMark* placed = transit_marks(laid.get(), &found);
            for (std::size_t i = 0; i < found; ++i) {
                const auto& p = placed[i];
                auto m = looksOf[p.station];
                if (std::all_of(m.size.begin(), m.size.end(), [](auto v) { return v == 0; })) continue;
                m.zoom = zoom; m.white = p.white != 0; m.offset = p.offset; m.length = p.length; m.dir[0] = p.dir[0]; m.dir[1] = p.dir[1];
                m.argb = m.white ? 0xFFFFFFFFu : paint[p.line].fill >> 24 ? paint[p.line].fill : 0xFF000000u | lines[p.line].rgb;
                marks.push_back(m);
            }
            // One row per track piece (iOS TransitLineLabelFeature::newRootPart 0x1b7355aa8): lines of the first line's system, or at its place;
            // the same badge once; 8 at most (PID 132 default).
            std::size_t places = 0;
            const TransitPlace* place = transit_places(laid.get(), &places);
            for (std::size_t i = 0, next = 0; i < places; i = next) {
                for (next = i; next < places && place[next].piece == place[i].piece;) ++next;
                if (const auto piece = place[i].piece; piece < tracks.size())
                    for (std::size_t k = i; k < next; ++k) tracks[piece].sides.push_back({zoom, place[k].line, place[k].offset});
                BadgeRow row;
                const TransitPlace* main = nullptr;
                std::vector<BadgeKey> have;
                std::vector<std::uint64_t> muids;
                for (std::size_t k = i; k < next; ++k) {
                    const auto& p = place[k];
                    const auto& l = lines[p.line];
                    muids.push_back(l.muid);
                    if (!badgeZooms[p.line] || row.badges.size() >= 8) continue;
                    if (!main) { main = &p; row.rank = badgeRank[p.line]; }
                    if (l.system != lines[main->line].system && p.offset != main->offset) continue;
                    const BadgeKey want{l.badge, l.text == 0xFFFFFFFFu ? std::string() : textAt(l.text), paint[p.line].fill >> 24 ? paint[p.line].fill : 0xFF000000u | l.rgb};
                    if (std::find(have.begin(), have.end(), want) != have.end()) continue;
                    have.push_back(want);
                    const auto made = drawn.try_emplace(want);
                    if (made.second) { if (art) made.first->second = art(std::get<0>(want), std::get<1>(want), std::get<2>(want)); stats.noPicture += !made.first->second; }
                    if (made.first->second) row.badges.push_back({made.first->second, p.offset, badgeZooms[p.line]});
                }
                if (row.badges.empty()) continue;
                std::sort(muids.begin(), muids.end());
                for (const auto m : muids) row.lines = row.lines * 1099511628211ull ^ m;
                std::vector<float> track(transit_track(read.get(), place[i].piece, nullptr, 0));
                transit_track(read.get(), place[i].piece, track.data(), track.size());
                if (track.size() < 4) continue;
                for (std::size_t k = 0; k + 1 < track.size(); k += 2)
                    row.track.push_back({(key.x + double(track[k])) / std::exp2(key.z), (key.y + 1 - double(track[k + 1])) / std::exp2(key.z)});
                row.zoom = zoom;
                rows.push_back(std::move(row));
                ++stats.rows;
            }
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
                lay(at->second, s.ends, points + 2 * std::size_t{s.first}, offsets + s.first, s.count);
            }
            // OURS: shown by whole style zooms, square ends (iOS: round, PID 252).
            for (std::size_t i = 0; i < walkCount; ++i) {
                const auto& t = transfers[i];
                if (walkStyles[i].first < 0 || float(zoom) < t.from || float(zoom) >= t.to || t.points < 2) continue;
                const Paint p = paintOf(*sheet, walkStyles[i].first, walkStyles[i].second, 0xFFFFFF, zoom);
                if (!(p.look.width > 0)) continue;
                const auto width = std::uint32_t(std::lround(p.look.width * 100)), outline = std::uint32_t(std::lround(p.look.outline * 100));
                const auto [at, fresh] = of.try_emplace({kTransferGroup, p.fill, p.edge, width, outline}, runs.size());
                if (fresh) runs.push_back({{{kZoom, std::uint32_t(zoom)}, {kGroup, kTransferGroup}, {kFill, p.fill}, {kEdge, p.edge}, {kWidth, width}, {kOutline, outline}}, {}});
                constexpr float square[4] = {0, 0, 0, 0};
                lay(at->second, square, walks + 2 * std::size_t{t.point}, nullptr, t.points);
            }
        }
    }
    auto mesh = buildOffsetStrokeMesh(8, std::move(sheet), xy, z, offset, runs);
    if (!marks.empty() || !rows.empty() || !stationNames.empty() || !tracks.empty()) {
        auto own = std::make_shared<MeshStyle>(*mesh.style);
        own->stations = std::move(marks); own->badges = std::move(rows);
        own->lines = std::move(infos); own->tracks = std::move(tracks);
        for (auto& n : stationNames) {   // written by the map's own label engine, beside the dot (label_gpu.cpp)
            const auto at = [](float v, float scale, float middle) { return std::int16_t(std::lround(std::clamp((v - middle) / scale, -1.f, 1.f) * 32767)); };
            MeshLabel label;
            label.text = std::move(n.text); label.point = 1;
            // 85 = Apple's LabelMinZoom: zoomed out only the big stations are named, the others are just a dot.
            for (const auto& [k, v] : n.attrs) { if (k == 6) label.type = v; if (k == 10) label.rank = v; if (k == 85) label.minZoom = v; }
            label.attrs = std::uint32_t(own->attrs.size());
            label.style = own->sheet->match(n.attrs);
            own->attrs.push_back(std::move(n.attrs)); own->roadClass.push_back(0);
            label.path = {std::uint32_t(own->labelPoints.size()), 1};
            own->labelPoints.push_back({at(n.x, mesh.quant[0], mesh.quant[2]), at(n.y, mesh.quant[1], mesh.quant[3])});
            label.fromZoom = n.from; label.toZoom = n.to; label.dotPoints = n.reach; label.place = n.place; label.sign = std::move(n.sign);
            own->labels.push_back(std::move(label));
        }
        mesh.style = std::move(own);
    }
    return mesh;
}

std::vector<Dot> dots(const std::vector<const MeshStyle*>& tiles, double zoom, int styleZoom, double pixelsPerWorld, float density, std::vector<Taken>& taken) {
    struct Stop { std::uint32_t rank; std::uint64_t muid; std::vector<Dot> dots; double x = 0, y = 0; float reach = 0; };
    std::vector<Stop> all;
    std::map<std::uint64_t, std::size_t> of;
    const auto label = std::size_t(std::clamp(int(std::floor(zoom)), 0, 23));
    for (const auto* tile : tiles) {
        if (!tile || tile->stations.empty()) continue;
        int from = 99, to = 0;
        for (const auto& m : tile->stations) { from = std::min(from, m.zoom); to = std::max(to, m.zoom); }
        const int use = std::clamp(styleZoom, from, to);
        std::map<std::uint64_t, std::size_t> mine;   // a station near an edge is in both tiles: the first one keeps it
        for (const auto& m : tile->stations) {
            if (m.zoom != use || !m.size[label] || zoom < m.from || zoom >= m.to) continue;
            auto it = mine.find(m.muid);
            if (it == mine.end()) {
                if (of.count(m.muid)) continue;
                const double s = std::sin(m.lat * 3.141592653589793 / 180);
                of[m.muid] = all.size();
                it = mine.emplace(m.muid, all.size()).first;
                all.push_back({m.rank, m.muid, {}, (m.lon + 180) / 360 * pixelsPerWorld, (0.5 - std::log((1 + s) / (1 - s)) / (4 * 3.141592653589793)) * pixelsPerWorld});
            }
            auto& stop = all[it->second];
            stop.dots.push_back({&m, m.size[label]});
            stop.reach = std::max(stop.reach, (std::fabs(m.offset) + m.length / 2 + (m.size[label] + 1) * 0.5f) * density);
        }
    }
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.rank != b.rank ? a.rank < b.rank : a.muid < b.muid; });
    std::vector<const Stop*> kept;
    for (const auto& s : all)
        if (std::none_of(kept.begin(), kept.end(), [&](const auto* k) { return std::hypot(k->x - s.x, k->y - s.y) < k->reach + s.reach; })) kept.push_back(&s);
    for (const auto* k : kept) taken.push_back({k->x, k->y, k->reach});
    std::vector<Dot> out;
    for (auto it = kept.rbegin(); it != kept.rend(); ++it) out.insert(out.end(), (*it)->dots.begin(), (*it)->dots.end());   // the best on top
    return out;
}

// iOS MultipleShieldLabelPart::placeShieldsOnPath 0x1b67bb6e4: one after another along the track, each moved sideways onto its own line
// (TransitShieldIconLabelPart::layoutForStaging 0x1b6fcd5e8), upright on screen.
std::vector<Shown> badges(const std::vector<const MeshStyle*>& tiles, double zoom, int styleZoom, double pixelsPerWorld, float density, double bearing, std::vector<Taken> taken) {
    constexpr float kGap = 2.5f, kRepeat = 250;   // points: PID 227 of the transit lines, PID 226 default
    struct Candidate { const BadgeRow* row; double length; };
    std::vector<Candidate> all;
    const auto label = std::uint32_t(1) << std::clamp(int(std::floor(zoom)), 0, 23);
    for (const auto* tile : tiles) {
        if (!tile || tile->badges.empty()) continue;
        int from = 99, to = 0;
        for (const auto& r : tile->badges) { from = std::min(from, r.zoom); to = std::max(to, r.zoom); }
        const int use = std::clamp(styleZoom, from, to);
        for (const auto& r : tile->badges) {
            if (r.zoom != use || std::none_of(r.badges.begin(), r.badges.end(), [&](const auto& b) { return b.zooms & label; })) continue;
            double length = 0;
            for (std::size_t i = 1; i < r.track.size(); ++i) length += std::hypot(r.track[i][0] - r.track[i - 1][0], r.track[i][1] - r.track[i - 1][1]);
            all.push_back({&r, length});
        }
    }
    // Long pieces first; ties by place, so that the choice does not depend on the order the tiles arrived in.
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
        return std::tie(a.row->rank, b.length, a.row->lines, a.row->track[0]) < std::tie(b.row->rank, a.length, b.row->lines, b.row->track[0]); });
    std::map<std::uint64_t, std::vector<std::array<double, 2>>> centres;
    std::vector<Shown> out;
    for (const auto& candidate : all) {
        const BadgeRow* row = candidate.row;
        const double length = candidate.length * pixelsPerWorld;
        float width = -kGap * density;
        for (const auto& b : row->badges) if (b.zooms & label) width += float(b.picture->w) + kGap * density;
        if (width > length) continue;
        const auto at = [&](double t) {   // distance from the start, world pixels -> place and direction there
            for (std::size_t i = 1;; ++i) {
                const auto &a = row->track[i - 1], &b = row->track[i];
                const double d = std::hypot(b[0] - a[0], b[1] - a[1]) * pixelsPerWorld;
                if ((t <= d && d > 0) || i + 1 == row->track.size()) {
                    const double f = d > 0 ? t / d : 0;
                    return std::array<double, 4>{(a[0] + (b[0] - a[0]) * f) * pixelsPerWorld, (a[1] + (b[1] - a[1]) * f) * pixelsPerWorld,
                                                 d > 0 ? (b[0] - a[0]) * pixelsPerWorld / d : 1, d > 0 ? (b[1] - a[1]) * pixelsPerWorld / d : 0};
                }
                t -= d;
            }
        };
        const auto middle = at(length / 2);
        auto& same = centres[row->lines];
        if (std::any_of(same.begin(), same.end(), [&](const auto& c) { return std::hypot(c[0] - middle[0], c[1] - middle[1]) < kRepeat * density; })) continue;
        // A track that runs to the left on screen is read the other way round. Screen x of a direction (east, south) on the turned map.
        const double way = middle[2] * std::cos(bearing) + middle[3] * std::sin(bearing) < 0 ? -1 : 1;
        std::vector<Shown> mine;
        std::vector<Taken> room;
        double t = length / 2 - way * width / 2;
        bool free = true;
        for (const auto& b : row->badges) {
            if (!(b.zooms & label)) continue;
            const float w = float(b.picture->w);
            const auto p = at(t + way * w / 2);
            t += way * (w + kGap * density);
            // Right of the track: y runs down here, so (x, y) turned by a quarter to the right is (-y, x).
            const double x = p[0] - p[3] * b.offset * density, y = p[1] + p[2] * b.offset * density;
            const float reach = float(std::max(b.picture->w, b.picture->h)) / 2;
            free = free && std::none_of(taken.begin(), taken.end(), [&](const auto& o) { return std::hypot(o.x - x, o.y - y) < o.reach + reach; });
            mine.push_back({b.picture, x, y});
            room.push_back({x, y, reach});
        }
        if (!free) continue;
        same.push_back({middle[0], middle[1]});
        taken.insert(taken.end(), room.begin(), room.end());
        out.insert(out.end(), std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end()));
    }
    return out;
}

std::vector<TransitLineInfo> linesAt(const std::vector<const MeshStyle*>& tiles, double x, double y, int styleZoom, double pointsPerWorld) {
    constexpr double kNear = 10;
    struct Hit { double away; const TransitLineInfo* line; };
    std::vector<Hit> hits;
    for (const auto* tile : tiles) {
        if (!tile) continue;
        int from = 99, to = 0;
        for (const auto& t : tile->tracks) for (const auto& s : t.sides) { from = std::min(from, s.zoom); to = std::max(to, s.zoom); }
        if (from > to) continue;
        const int use = std::clamp(styleZoom, from, to);
        for (const auto& t : tile->tracks) for (std::size_t i = 1; i < t.track.size(); ++i) {
            const auto &a = t.track[i - 1], &b = t.track[i];
            const double dx = (b[0] - a[0]) * pointsPerWorld, dy = (b[1] - a[1]) * pointsPerWorld, d = std::hypot(dx, dy);
            if (!(d > 0)) continue;
            const double px = (x - a[0]) * pointsPerWorld, py = (y - a[1]) * pointsPerWorld;
            const double along = (px * dx + py * dy) / d, right = (py * dx - px * dy) / d, beyond = std::max({-along, along - d, 0.0});   // y runs down
            for (const auto& s : t.sides) {
                if (s.zoom != use || s.line >= tile->lines.size()) continue;
                const double own = std::hypot(right - s.offset, beyond);
                if (std::min(own, std::hypot(right, beyond)) < kNear) hits.push_back({own, &tile->lines[s.line]});
            }
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.away < b.away; });
    std::vector<TransitLineInfo> out;
    for (const auto& h : hits) if (std::none_of(out.begin(), out.end(), [&](const auto& l) { return l.muid == h.line->muid; })) out.push_back(*h.line);
    return out;
}

// Measured from Apple's own icons (Default_Icons-30752 key 65558, sizes 2..5, 1 pixel per point): a dot is the line's colour with a 1 point
// white ring; a white mark has a 1 point see-through black edge and, when round, a faint shadow below. OURS: drawn as shapes, not from the file.
Picture picture(const StationMark& mark, int size, float density) {
    constexpr float kDot[] = {1, 1, 2, 3.5f}, kRound[] = {1.5f, 2, 2.5f, 5}, kPill[] = {2, 3, 4, 5};   // radius of the inside, points
    const int i = std::clamp(size, 2, 5) - 2;
    const bool pill = mark.white && mark.length >= 3;   // iOS: under 3 points of lines side by side it is round
    const float r = mark.white ? pill ? kPill[i] : kRound[i] : kDot[i], half = pill ? mark.length / 2 : 0;
    Picture out;
    out.w = 2 * int(std::ceil((half + r + 2) * density)); out.h = 2 * int(std::ceil((r + 3) * density));
    out.rgba.resize(std::size_t(out.w) * std::size_t(out.h) * 4);
    for (int y = 0; y < out.h; ++y) for (int x = 0; x < out.w; ++x) {
        const float px = (x + .5f - out.w * .5f) / density, py = (y + .5f - out.h * .5f) / density;
        const auto cover = [&](float radius, float down) { return std::clamp((radius - std::hypot(std::max(std::fabs(px) - half, 0.f), py - down)) * density + .5f, 0.f, 1.f); };
        float c[4] = {0, 0, 0, 0};
        const auto put = [&](std::uint32_t argb, float a) { a *= float(argb >> 24) / 255; for (int k = 0; k < 3; ++k) c[k] = c[k] * (1 - a) + float(argb >> (16 - 8 * k) & 255) / 255 * a; c[3] = c[3] * (1 - a) + a; };
        if (mark.white) {
            if (!pill) put(0x55000000u, cover(r + 1, 1));
            put(pill ? 0x99000000u : 0x80000000u, cover(r + 1, 0));
            put(0xFFFFFFFFu, cover(r, 0));
        } else {
            put(0xFFFFFFFFu, cover(r + 1, 0));
            put(mark.argb, cover(r, 0));
        }
        for (int k = 0; k < 4; ++k) out.rgba[4 * (std::size_t(y) * std::size_t(out.w) + std::size_t(x)) + std::size_t(k)] = std::uint8_t(std::lround(c[k] * 255));
    }
    return out;
}

static StyledTile styleAtZoom(const MeshStyle& mesh, int zoom) {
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
        out.batches.back().once = true;
    }
    return out;
}
StyledTile style(const MeshStyle& mesh, int zoom) { return styleAround(std::clamp(zoom, 0, 23), [&](int z, bool) { return styleAtZoom(mesh, z); }); }
}  // namespace iosmaps::core::transit
