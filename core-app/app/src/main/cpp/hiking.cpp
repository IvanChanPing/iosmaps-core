// hiking.cpp, see hiking.hpp.
#include "hiking.hpp"
#include "vmp4.hpp"
#include <cstring>
#include <map>
#include <memory>
extern "C" {   // core-app/navcam/src/contours.rs, same field order
struct ContourHead { std::uint32_t feet, boldEvery, lines, looks, attributes, strips, points; };
struct Contours;
Contours* contours_read(const std::uint8_t* data, std::size_t size, ContourHead* head);
void contours_lists(const Contours*, std::uint32_t* heights, std::uint32_t* look, std::uint32_t* counts, std::uint32_t* keys, std::uint32_t* values,
                    std::uint32_t* strips, std::uint32_t* lengths, float* xy);
void contours_free(Contours*);
bool hiking_region_at(const std::uint8_t* about, std::size_t aboutSize, const std::uint8_t* shapes, std::size_t shapesSize, float x, float y);   // regions.rs
}
namespace iosmaps::core::hiking {
std::vector<HeightLine> heightLines(const std::vector<std::uint8_t>& raw, bool feet) {
    std::vector<HeightLine> out;
    const auto data = raw.empty() ? std::vector<std::uint8_t>{} : readTileChapter(raw.data(), raw.size(), feet ? 161 : 164);
    if (data.empty()) return out;
    ContourHead head{};
    const std::unique_ptr<Contours, void (*)(Contours*)> c(contours_read(data.data(), data.size(), &head), contours_free);
    if (!c) throw DecodeError("height lines not readable");
    std::vector<std::uint32_t> heights(head.lines), look(head.lines), counts(head.looks), keys(head.attributes), values(head.attributes), strips(head.lines), lengths(head.strips);
    std::vector<float> xy(2 * std::size_t{head.points});
    contours_lists(c.get(), heights.data(), look.data(), counts.data(), keys.data(), values.data(), strips.data(), lengths.data(), xy.data());
    std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> looks(head.looks);
    std::size_t n = 0;
    for (std::size_t i = 0; i < counts.size(); ++i) for (std::uint32_t k = 0; k < counts[i]; ++k, ++n) looks[i].push_back({keys[n], values[n]});
    std::size_t strip = 0;
    auto at = xy.begin();
    out.reserve(head.lines);
    for (std::uint32_t i = 0; i < head.lines; ++i) {
        HeightLine line{heights[i], head.boldEvery && heights[i] % head.boldEvery == 0, looks[look[i]], {}};
        for (std::uint32_t s = 0; s < strips[i]; ++s) {
            const auto end = at + 2 * std::ptrdiff_t{lengths[strip++]};
            line.pieces.emplace_back(at, end);
            at = end;
        }
        out.push_back(std::move(line));
    }
    return out;
}
TileMesh build(const std::vector<std::uint8_t>& raw, std::shared_ptr<const style::Sheet> sheet, int zoom, bool feet) {
    VectorTile tile;
    auto& out = tile.lines;
    out.attrs.push_back({});
    std::map<AttrList, std::uint32_t> looks;
    for (const auto& line : heightLines(raw, feet)) {
        std::map<std::uint32_t, std::uint32_t> all(line.look.begin(), line.look.end());
        all[65659] = 1;   // the map shows hiking (StyleLogic 0x1b653ea7c)
        all[65660] = 4;   // with the topographic layer (HikingLogic 0x1b6640710)
        AttrList attrs(all.begin(), all.end());
        const auto [look, fresh] = looks.try_emplace(attrs, std::uint32_t(out.attrs.size()));
        if (fresh) out.attrs.push_back(std::move(attrs));
        const auto first = std::uint32_t(out.shapes.size());
        for (const auto& piece : line.pieces) {
            out.shapes.push_back({std::uint32_t(out.xy.size() / 2), std::uint32_t(piece.size() / 2)});
            out.shapeAttrs.push_back(look->second);
            out.xy.insert(out.xy.end(), piece.begin(), piece.end());
        }
        std::string text = std::to_string(line.height);
        if (text.size() > 3) text.insert(text.size() - 3, ",");
        tile.roadLabels.push_back({first, std::uint32_t(out.shapes.size()) - first, 0, text + (feet ? " ft" : " m")});
    }
    return buildHeightMesh(tile, std::move(sheet), zoom);
}
bool inHikingArea(const std::vector<std::uint8_t>& raw, float x, float y) {
    if (raw.empty()) return false;
    const auto about = readTileChapter(raw.data(), raw.size(), 168), shapes = readTileChapter(raw.data(), raw.size(), 169);
    return hiking_region_at(about.data(), about.size(), shapes.data(), shapes.size(), x, y);
}
ShadeLook shadeLook(const style::Sheet& sheet, int zoom) {
    const style::Attrs attrs{{5, 24}, {65536, 0}, {65537, 0}, {65605, 2}, {65617, 0}, {65659, 1}, {65660, 4}};
    ShadeLook out;
    const int style = sheet.match(attrs);
    if (style < 0) return out;
    const auto v = sheet.resolve(style, attrs, zoom);
    if (v.has(91) && !v.integer(91)) return out;
    if (v.colour(438, out.dark) && v.colour(92, out.bright)) out.strength = float(std::min(v.integer(194), 255u)) / 255;   // one byte: 204 = 0.8
    return out;
}
Shade shade(const std::vector<std::uint8_t>& raw) {
    Shade out;
    const auto d = raw.empty() ? std::vector<std::uint8_t>{} : readTileChapter(raw.data(), raw.size(), 158);
    std::size_t at = 0;
    const auto number = [&] {
        std::uint32_t v = 0;
        for (int shift = 0; shift < 35; shift += 7) { if (at >= d.size()) throw DecodeError("shaded ground cut off"); const auto b = d[at++]; v |= std::uint32_t(b & 127) << shift; if (b < 128) break; }
        return v;
    };
    if (d.empty()) return out;
    const auto kind = d[at++];
    number();
    at += number();   // a short list the drawing does not use
    if ((kind & 0xfd) == 0) return out;   // flat land, no picture
    number();
    if (at >= d.size()) throw DecodeError("shaded ground cut off");
    const auto format = d[at++];
    const std::size_t size = number();
    // Every tile seen so far is an ASTC file: 4 bytes mark, block size, then width, height, depth in 3 bytes each.
    if (format != 3 || size < 16 || size > d.size() - at || std::memcmp(d.data() + at, "\x13\xab\xa1\x5c", 4) != 0) throw DecodeError("shaded ground: picture kind " + std::to_string(format));
    const auto* h = d.data() + at;
    out.block = h[4];
    out.width = std::uint32_t(h[7] | h[8] << 8 | h[9] << 16);
    out.height = std::uint32_t(h[10] | h[11] << 8 | h[12] << 16);
    const std::size_t need = std::size_t((out.width + out.block - 1) / std::max(1u, out.block)) * ((out.height + out.block - 1) / std::max(1u, out.block)) * 16;
    if (h[4] != h[5] || !out.block || size - 16 != need) throw DecodeError("shaded ground: picture size");
    out.astc.assign(h + 16, h + size);
    return out;
}
}  // namespace iosmaps::core::hiking
