#pragma once
// apple_tiles — Apple's map tile service for iOS Maps Core: read the geod manifest, build a signed tile request.
// Written fresh 2026-12-10 from the facts in projects/iosmaps-core/JOURNAL.md "FACTS SPEC" (Apple protocol as verified in
// the old project, re-read against the live manifest on 2026-12-10). No transport here: core.cpp sends the requests.
// Slice 1 needs only the base vector tileset (style 1); other tilesets are added by the slice that draws them.
// Verification: the CI host check (.github/scripts/core_host_check.py) builds the same request in Python from the facts
// and compares it with tileRequest's output, then fetches real tiles with it.
#include "net.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace iosmaps::core::apple {
struct ServiceError : std::runtime_error { using std::runtime_error::runtime_error; };

// One manifest tileset, ready to request from.
struct Tileset {
    int style = 0;
    std::string endpoint;      // tileset URL without query or fragment (what iOS requests)
    std::string query;         // the URL's query, sent inside the Maps-Tile-Style header instead (live: "flags=40")
    std::string version;       // decimal version id
    std::string auth;          // Maps-Auth-Token value for this tileset
    std::uint32_t zooms = 0;   // bit z set = the tileset covers zoom z
    bool covers(int z) const { return z >= 0 && z < 32 && ((zooms >> z) & 1u) != 0; }
    // Coverage entries of the first version record (manifest region: 5 = min zoom, 6 = max zoom, 1..4 = tile bounds at the
    // min zoom). Order of 1..4 ASSUMED minX, minY, maxX, maxY: the live manifest only has whole-world squares (1:0, 2:0,
    // 3:2^z-1, 4:2^z-1, checked 2026-12-10), so the data cannot tell x from y. JOURNAL "SLICE 3 FACTS".
    struct Coverage { int minZ, maxZ; std::uint32_t minX, minY, maxX, maxY; };
    std::vector<Coverage> coverage;
};

// The tile the tileset really serves for a wanted tile: iOS md::TiledGEOResourceFetcher::resourceTileForTile (VectorKit
// 24B156, 0x1b65b97a4): clamp to the deepest covered level, then walk up one parent at a time until a coverage entry holds
// that level and that tile. Style 1 (levels 1-8, 10, 12, 14) answers z13 with its z12 parent. false = nothing covers it.
bool resourceTile(const Tileset& set, int z, std::uint32_t x, std::uint32_t y, int& rz, std::uint32_t& rx, std::uint32_t& ry);

struct Manifest {
    Tileset base;               // style 1, request style 1, scale 0, size 2 (first such record)
    Tileset roads;              // style 20, scale 0, size 2 (first such record); replaces the base tile's road lines
    // Optional style 58, same scale/size selection: absent coverage leaves the base independently usable.
    Tileset detail;
    Tileset buildings; // optional style73 BUILDINGS_V2; retain its own coverage/version/auth
    Tileset pois; // optional Apple style13 point features, independently versioned/covered like other sources
    // Optional style 66 (DaVinci centre-line roads, VectorKit World 0x1b688ab64): only its GeographicLineType (161)
    // latitude lines are used, on the globe (mesh.cpp buildGeoLineMesh). Absent = no latitude lines.
    Tileset geolines;
    // Optional style 60 (DvMt material assets, "https://gspe19-ssl.ls.apple.com/asset/v3/material" + version): the globe
    // ground colours (item 5, ground.hpp). Absent = no ground (the style-1 areas stay).
    Tileset materials;
    // Optional style 79 (DaVinci polar caps, item 5c): level-3 cube cells of face 2 (north) / 5 (south), ECEF meshes; the face
    // travels as "&f=" in Maps-Tile-Style (Codex summary lines 25-26, GeoServices 0x19197007c / 0x190768df4). Absent = no caps.
    Tileset poles;
    // Optional style 59 (DVas library / landmark models, item 13): <endpoint>/<u64>/<version>?style=59&preflight=2, signed
    // like the style-60 materials (old test app TreeAssets.fetch, phone-verified 2026-12-04).
    Tileset models;
    // Optional style 7 (Satellite imagery, scale 1, size 2: gspe11 /tile, JPEG 512 x 512 or 4-byte EMPTY), signed with the
    // CDN accessKey in the URL (old test app NativeTileClient.fetchSatellite + AppleFlyoverSource.Cdn.sign, phone-confirmed).
    Tileset satellite;
    // Optional style 91 (RASTER_SATELLITE_POLAR, scale 0, size 2, zoom 1-4): satellite photos of the poles beyond the Mercator
    // edge, cube cells of face 2 (north) / 5 (south) like style 79; iOS PolarFlyoverLayerDataSource (map-layers/LAYERS.md).
    Tileset satellitePoles;
    // Optional style 33 (RASTER_SATELLITE_NIGHT, scale 1, size 2, zoom 1-7, 512 x 512): city lights, only the red part is used (sat.frag).
    Tileset satelliteNight;
    // Optional style 92 (VMAP4_ELEVATION, scale 1, size 1): ground heights of the satellite view, zoom 7, 11 and in some regions 13 (sat_heights.hpp).
    Tileset satelliteHeights;
    // Optional style 61 (DVem regional detail coverage, zoom 7 only, detail_coverage.hpp): bit1 decides DaVinci (3D city)
    // mode like iOS (item 4, 2026-12-21). Absent = the older tile-presence rule in core.cpp daVinciRoads.
    Tileset detailCoverage;
    // Optional live traffic: style 22 = which stretches of road carry which road id (same z/x/y as the road tile), style 12 = the speeds
    // now (zoom 8 and 12 only, lifetime 120 s in the manifest). traffic.hpp joins them. Absent = no traffic lines.
    Tileset skeleton, traffic;
    Tileset indoor;            // optional style 30: floor plans (indoor.hpp), data at zoom 10 and 15
    Tileset heights;           // optional style 90: height lines of the hiking map (hiking.hpp), data at zoom 13 and 15
    Tileset hillshade;         // optional style 83: shaded ground of the hiking map (hiking.hpp shade), zoom 1 to 15
    Tileset hikingAreas;       // optional style 88: where the iPhone shows the hiking map for a pin (hiking.hpp inHikingArea), data at zoom 12
    Tileset transit;           // optional style 37: train and bus lines (transit.hpp), data at zoom 10, 13, 14, 15
    std::string token;         // manifest field 30 (asset access-key signing needs the raw value)
    std::size_t tokenBytes = 0;
    // Standard-map stylesheet (resource type 0, "default-<n>.styl", scale 1): <resource base>stylesheet/<name>, unsigned GET,
    // body must match the manifest SHA-1. Verified live 2026-12-10 (JOURNAL "SLICE 2 FACTS").
    std::string resourceBase, stylesheetName, stylesheetUrl;
    std::array<std::uint8_t, 20> stylesheetSha1{};
};

// Throws ServiceError when the manifest is malformed or has no usable base tileset.
Manifest readManifest(const std::uint8_t* data, std::size_t size);

struct Request { std::string url; net::Headers headers; };
Request tileRequest(const Tileset& set, int z, int x, int y);
// One DvMt material asset (style 60): <endpoint>/<id>/<version>?style=60&preflight=2&sid=..&accessKey=.. — the signing the
// old app used and tmp/ground-mat/fetch.py re-verified live 2026-12-17 (15 assets): accessKey = ts_p3_Base64(AES-256-CBC(
// key = SHA-256("4cjLaD4jGRwlQ9U" + token + p3), IV 0, PKCS#7, "<path>?<query>&sid=<sid><ts><p3>")), ts = now + 4200 s,
// sid = 40 random digits, p3 = 16 random letters/digits. Body may be gzip (caller inflates). Throws when style 60 is absent.
Request materialRequest(const Manifest& m, std::uint64_t id);
Request modelRequest(const Manifest& m, std::uint64_t id);   // style-59 DVas model, same signing
// <base>?style=7&size=2&scale=1&v=<ver>&z=&x=&y=&accessKey=<expiry>_<nonce>_<b64(AES-256-CBC(SHA256(salt+token+nonce), iv 0,
// path?query + expiry + nonce))>, no Maps-* headers. Throws when style 7 is absent.
Request satelliteRequest(const Manifest& m, int z, std::uint32_t x, std::uint32_t y);
// One style-91 pole photo: satelliteRequest's signed form with "&f=<face>" (2 north, 5 south; other faces answer HTTP 400).
Request satellitePoleRequest(const Manifest& m, int face, int z, std::uint32_t x, std::uint32_t y);
// One style-33 city light photo, satelliteRequest's signed form.
Request satelliteNightRequest(const Manifest& m, int z, std::uint32_t x, std::uint32_t y);
// One style-92 height tile, satelliteRequest's signed form. No heights there = HTTP 200 without a body.
Request satelliteHeightRequest(const Manifest& m, int z, std::uint32_t x, std::uint32_t y);
// One style-79 cap cell: tileRequest's form with "&f=<face>" appended to Maps-Tile-Style, z = 3.
Request poleRequest(const Tileset& set, int face, int x, int y);
}  // namespace iosmaps::core::apple
