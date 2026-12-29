// house_numbers.cpp, see house_numbers.hpp.
#include "house_numbers.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <sstream>
extern "C" {   // core-app/navcam/src/house_numbers.rs
struct HouseNumbers;
HouseNumbers* numbers_new(const double (*places)[2], std::size_t count);
const std::uint8_t* numbers_ask(HouseNumbers*, std::size_t first, std::size_t count, std::size_t* bytes);
std::int64_t numbers_answer(HouseNumbers*, std::size_t first, std::size_t count, const std::uint8_t* reply, std::size_t bytes);
std::size_t numbers_list(HouseNumbers*, const std::uint32_t** buildings, const std::uint32_t** lengths, const std::uint8_t** text);
void numbers_free(HouseNumbers*);
}
namespace iosmaps::core::numbers {
namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kAsk = 400;   // buildings per request (tried live; 400 answers = 12.6 kB)
double latitudeOf(double y) { return std::atan(std::sinh(kPi * (1 - 2 * y))); }   // y = world 0..1, down
}
std::vector<std::array<float, 2>> buildings(const iosmaps::BuildingTopology& t, const TileKey& key) {
    std::vector<std::array<float, 2>> out;
    if (t.stream.empty() || t.xyScaleBits < 1 || t.xyScaleBits > 32) return out;
    const double scale = 1.0 / double(std::uint64_t{1} << (t.xyScaleBits - 1)), n = std::ldexp(1.0, key.z);
    const double metres = 40075016.686 / n * std::cos(latitudeOf((key.y + .5) / n)), smallest = 30 / (metres * metres);
    const auto& s = t.stream;
    std::size_t at = 0;
    const auto have = [&](std::size_t count) { return count <= s.size() - at; };
    while (at < s.size()) {   // the same walk as buildFootprintMesh: buildings, their parts, rings of x y z
        if (!have(6)) return out;
        const auto parts = s[at]; at += 6;
        double area = 0, x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        for (std::uint32_t p = 0; p < parts; ++p) {
            if (!have(4)) return out;
            const auto holes = s[at]; at += 4;
            for (std::uint32_t r = 0; r <= holes; ++r) {
                if (!have(1)) return out;
                const auto points = s[at++];
                if (!have(std::size_t{points} * 3)) return out;
                double twice = 0, px = 0, py = 0;
                for (std::uint32_t i = 0; i <= points && points; ++i) {
                    const auto k = at + std::size_t{i % points} * 3;
                    const double x = (t.xyOffset + double(std::int32_t(s[k]))) * scale, y = (t.xyOffset + double(std::int32_t(s[k + 1]))) * scale;
                    if (i) twice += px * y - x * py;
                    px = x; py = y;
                    if (r == 0) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
                }
                at += std::size_t{points} * 3;
                if (r == 0) area = std::max(area, std::abs(twice) / 2);
            }
        }
        const double x = (x0 + x1) / 2, y = (y0 + y1) / 2;
        if (area >= smallest && x >= 0 && x < 1 && y >= 0 && y < 1) out.push_back({float(x), float(y)});
    }
    return out;
}
bool find(const std::vector<std::array<float, 2>>& middles, const TileKey& key,
          const std::function<std::vector<std::uint8_t>(const std::string&)>& post, std::vector<Spot>& out) {
    out.clear();
    const double n = std::ldexp(1.0, key.z);
    std::vector<std::array<double, 2>> places;
    for (const auto& m : middles) places.push_back({latitudeOf((key.y + 1 - m[1]) / n) * 180 / kPi, (key.x + m[0]) / n * 360 - 180});
    const std::unique_ptr<HouseNumbers, void (*)(HouseNumbers*)> all(numbers_new(reinterpret_cast<const double (*)[2]>(places.data()), places.size()), numbers_free);
    for (std::size_t first = 0; first < places.size(); first += kAsk) {
        const auto count = std::min(kAsk, places.size() - first);
        std::size_t bytes = 0;
        const auto* body = numbers_ask(all.get(), first, count, &bytes);
        const auto reply = post(std::string(reinterpret_cast<const char*>(body), bytes));
        if (numbers_answer(all.get(), first, count, reply.data(), reply.size()) < 0) return false;
    }
    const std::uint32_t *building = nullptr, *length = nullptr;
    const std::uint8_t* text = nullptr;
    const auto count = numbers_list(all.get(), &building, &length, &text);
    for (std::size_t i = 0; i < count; text += length[i++])
        out.push_back({middles[building[i]][0], middles[building[i]][1], std::string(reinterpret_cast<const char*>(text), length[i])});
    return true;
}
std::vector<std::uint8_t> save(const std::vector<Spot>& spots) {   // one line each: x y number (a number can hold a space)
    std::string s = "numbers 1 " + std::to_string(spots.size()) + "\n";
    char t[48];
    for (const auto& p : spots) { std::snprintf(t, sizeof t, "%.6f %.6f ", double(p.x), double(p.y)); s += t + p.text + "\n"; }
    return {s.begin(), s.end()};
}
bool load(const std::vector<std::uint8_t>& file, std::vector<Spot>& out) {
    out.clear();
    std::istringstream in(std::string(file.begin(), file.end()));
    std::string word, line;
    int version = 0; std::size_t count = 0;
    if (!(in >> word >> version >> count) || word != "numbers" || version != 1) return false;
    std::getline(in, line);
    while (std::getline(in, line)) {
        Spot p{}; int used = 0;
        if (std::sscanf(line.c_str(), "%f %f %n", &p.x, &p.y, &used) != 2 || used <= 0 || std::size_t(used) >= line.size()) return false;
        p.text = line.substr(std::size_t(used));
        out.push_back(std::move(p));
    }
    return out.size() == count;   // a file cut short is asked again
}
TileMesh build(const std::vector<Spot>& spots, std::shared_ptr<const style::Sheet> sheet) {
    VectorTile tile;
    // Point label (5 = 3) of type 190 = BuildingNumber; 4, 10 and 85 as on Apple's Japanese tiles.
    tile.points.attrs = {{}, {{4, 226}, {5, 3}, {6, 190}, {10, 1}, {85, 16}}};
    for (const auto& p : spots) {
        const auto i = std::uint32_t(tile.points.shapes.size());
        tile.points.xy.push_back(p.x); tile.points.xy.push_back(p.y);
        tile.points.shapes.push_back({i, 1}); tile.points.shapeAttrs.push_back(1);
        tile.placeLabels.push_back({i, 1, 0, p.text});
    }
    auto mesh = buildPointMesh(tile, std::move(sheet));
    auto own = std::make_shared<MeshStyle>(*mesh.style);
    own->kind = 9;   // not a business: its icon, its colours and the place icons switch are not for numbers
    mesh.style = std::move(own);
    return mesh;
}
}  // namespace iosmaps::core::numbers
