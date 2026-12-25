// indoor.cpp, see indoor.hpp.
#include "indoor.hpp"
#include <algorithm>
extern "C" {   // core-app/navcam/src/venues.rs, same field order
struct VenueFloor { std::uint64_t venue, building; std::int32_t ordinal, usual; std::uint32_t name, shortName; };
struct VenuePlaces;
std::size_t venue_floors(const std::uint8_t* data, std::size_t size, VenueFloor* out, std::size_t room);
bool venue_links(const std::uint8_t* data, std::size_t size, std::uint32_t* shapeFloor, std::size_t shapes, std::uint32_t* pointFloor, std::size_t points);
VenuePlaces* venue_places(const std::uint8_t* data, std::size_t size, std::uint32_t z, std::uint32_t x, std::uint32_t y);
void venue_places_free(VenuePlaces* places);
bool venue_focus(const VenuePlaces* const* tiles, std::size_t count, double x, double y, std::uint64_t before, std::uint64_t* venue, std::uint64_t* building);
}
namespace iosmaps::core::indoor {
TileMesh build(const std::vector<std::uint8_t>& raw, const TileKey& key, std::shared_ptr<const style::Sheet> sheet) {
    VectorTile tile;
    std::vector<IndoorFloor> floors;
    std::vector<std::uint32_t> shapes, points;
    std::shared_ptr<const void> places;
    const auto chapter = raw.empty() ? std::vector<std::uint8_t>{} : readTileChapter(raw.data(), raw.size(), 137);
    if (const auto count = venue_floors(chapter.data(), chapter.size(), nullptr, 0)) {
        tile = decodeVectorTile(raw.data(), raw.size(), static_cast<unsigned>(key.z));
        std::vector<VenueFloor> list(count);
        venue_floors(chapter.data(), chapter.size(), list.data(), count);
        const auto texts = readTileChapter(raw.data(), raw.size(), 10);
        const auto textAt = [&](std::uint32_t at) {
            std::string s;
            for (std::size_t k = at; k < texts.size() && texts[k] && s.size() < 64; ++k) s.push_back(char(texts[k]));
            return s;
        };
        for (const auto& f : list) floors.push_back({f.venue, f.building, f.ordinal, f.usual, textAt(f.name), textAt(f.shortName)});
        // Shapes are counted by feature here (attrs 1.. = features 0..), points one by one.
        shapes.assign(tile.polygons.attrs.empty() ? 0 : tile.polygons.attrs.size() - 1, 0);
        points.assign(tile.points.shapes.size(), 0);
        if (!venue_links(chapter.data(), chapter.size(), shapes.data(), shapes.size(), points.data(), points.size())) throw DecodeError("indoor map: floors not readable");
        places = std::shared_ptr<const void>(venue_places(chapter.data(), chapter.size(), std::uint32_t(key.z), key.x, key.y), [](const void* p) { venue_places_free(static_cast<VenuePlaces*>(const_cast<void*>(p))); });
    }
    return buildIndoorMesh(tile, std::move(sheet), key.z, std::move(floors), shapes, points, std::move(places));
}
Button button(const std::vector<std::shared_ptr<const MeshStyle>>& tiles, double x, double y, std::uint64_t before, const ShownFloors& floors) {
    Button out;
    std::vector<const VenuePlaces*> places;
    for (const auto& t : tiles) if (t && t->places) places.push_back(static_cast<const VenuePlaces*>(t->places.get()));
    std::uint64_t building = 0;
    if (places.empty() || !venue_focus(places.data(), places.size(), x, y, before, &out.venue, &building)) return out;
    const IndoorFloor* middle = nullptr;   // any floor of the building in the middle: it says which floor is the usual one
    for (const bool own : {true, false})   // the names of the building in the middle go first, then those of the others
        for (const auto& t : tiles) if (t) for (const auto& f : t->floors) {
            if (f.venue != out.venue || (f.building == building) != own) continue;
            if (!middle) middle = &f;
            if (std::none_of(out.rows.begin(), out.rows.end(), [&](const Row& r) { return r.ordinal == f.ordinal; })) out.rows.push_back({f.ordinal, f.name, f.shortName});
        }
    if (!middle) return {};
    std::sort(out.rows.begin(), out.rows.end(), [](const Row& a, const Row& b) { return a.ordinal > b.ordinal; });
    const auto chosen = floors.chosen.find(out.venue);
    out.first = out.shown = chosen == floors.chosen.end() ? middle->usual : chosen->second;
    // VenuesManager: a place whose usual floor lies below ground opens on the first floor above it.
    if (chosen == floors.chosen.end() && out.shown < 0) for (const auto& r : out.rows) if (r.ordinal >= 0) out.first = r.ordinal;
    return out;
}
}  // namespace iosmaps::core::indoor
