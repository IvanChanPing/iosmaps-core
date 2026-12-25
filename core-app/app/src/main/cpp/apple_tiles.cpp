// apple_tiles.cpp — see apple_tiles.hpp. Hashing, HMAC and Base64 come from BoringSSL (bundled with the app).
#include "apple_tiles.hpp"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <random>
#include <vector>

namespace iosmaps::core::apple {
namespace {
// Protobuf wire reading, limited to what the manifest needs. Unknown fields of any wire type are stepped over;
// groups (wire 3/4, unused by the manifest today) are skipped with a nesting limit.
struct Field {
    std::uint32_t number = 0;
    unsigned wire = 0;
    std::uint64_t value = 0;                 // wire 0
    const std::uint8_t* data = nullptr;      // wire 2
    std::size_t size = 0;
};

class Message {
public:
    Message(const std::uint8_t* data, std::size_t size) : at_(data), end_(data + size) {}
    explicit Message(const Field& f) : Message(f.data, f.size) {}

    // Reads the next field; false at the end of the message.
    bool next(Field& f) {
        while (at_ != end_) {
            const std::uint64_t key = varint();
            if (key > 0xFFFFFFFFu || (key >> 3) == 0) throw ServiceError("manifest: bad field key");
            f = Field{};
            f.number = static_cast<std::uint32_t>(key >> 3);
            f.wire = static_cast<unsigned>(key & 7);
            switch (f.wire) {
                case 0: f.value = varint(); return true;
                case 1: skip(8); continue;
                case 2: {
                    const std::uint64_t length = varint();
                    if (length > static_cast<std::uint64_t>(end_ - at_)) throw ServiceError("manifest: field runs past its message");
                    f.data = at_;
                    f.size = static_cast<std::size_t>(length);
                    at_ += f.size;
                    return true;
                }
                case 3: skipGroup(f.number, 1); continue;
                case 5: skip(4); continue;
                default: throw ServiceError("manifest: bad wire type");
            }
        }
        return false;
    }

private:
    std::uint64_t varint() {
        std::uint64_t value = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            if (at_ == end_) throw ServiceError("manifest: varint cut short");
            const std::uint8_t byte = *at_++;
            if (shift == 63 && byte > 1) throw ServiceError("manifest: varint too large");
            value |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
            if (byte < 0x80) return value;
        }
        throw ServiceError("manifest: varint too long");
    }
    void skip(std::size_t n) {
        if (n > static_cast<std::size_t>(end_ - at_)) throw ServiceError("manifest: fixed field cut short");
        at_ += n;
    }
    void skipGroup(std::uint32_t number, int depth) {
        if (depth > 64) throw ServiceError("manifest: groups nested too deep");
        for (;;) {
            if (at_ == end_) throw ServiceError("manifest: group not closed");
            const std::uint64_t key = varint();
            const unsigned wire = static_cast<unsigned>(key & 7);
            const std::uint64_t inner = key >> 3;
            if (wire == 4) {
                if (inner != number) throw ServiceError("manifest: group closed by another number");
                return;
            }
            if (wire == 0) varint();
            else if (wire == 1) skip(8);
            else if (wire == 2) { const std::uint64_t n = varint(); if (n > static_cast<std::uint64_t>(end_ - at_)) throw ServiceError("manifest: field runs past its message"); at_ += n; }
            else if (wire == 3) skipGroup(static_cast<std::uint32_t>(inner), depth + 1);
            else if (wire == 5) skip(4);
            else throw ServiceError("manifest: bad wire type");
        }
    }

    const std::uint8_t* at_;
    const std::uint8_t* end_;
};

// Splits a tileset URL into the request endpoint and the query that moves into Maps-Tile-Style. Accepts only
// https://<host ending in .ls.apple.com>/..., printable ASCII without spaces (the URL and query end up in HTTP headers),
// and no userinfo or port in the authority.
void splitTilesetUrl(const std::string& url, Tileset& out) {
    for (const char c : url)
        if (c < 0x21 || c > 0x7E) throw ServiceError("tileset URL has a character outside printable ASCII");
    std::string scheme = url.substr(0, 8);
    for (char& c : scheme) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (scheme != "https://") throw ServiceError("tileset URL is not https");
    const std::size_t hostEnd = url.find_first_of("/?#", 8);
    const std::string host = url.substr(8, hostEnd == std::string::npos ? std::string::npos : hostEnd - 8);
    static const std::string suffix = ".ls.apple.com";
    if (host.find_first_of("@:") != std::string::npos || host.size() <= suffix.size() ||
        host.compare(host.size() - suffix.size(), suffix.size(), suffix) != 0)
        throw ServiceError("tileset host is not an Apple map server");
    const std::size_t fragment = url.find('#');
    const std::string withoutFragment = url.substr(0, fragment);
    const std::size_t question = withoutFragment.find('?');
    out.endpoint = withoutFragment.substr(0, question);
    out.query = question == std::string::npos ? std::string() : withoutFragment.substr(question + 1);
}

// Base64(HMAC-SHA256(key = SHA-512("4cjLaD4jGRwlQ9U" + token), message = version)).
std::string tileAuth(const std::string& token, const std::string& version) {
    const std::string salted = "4cjLaD4jGRwlQ9U" + token;
    std::uint8_t key[SHA512_DIGEST_LENGTH];
    SHA512(reinterpret_cast<const std::uint8_t*>(salted.data()), salted.size(), key);
    std::uint8_t mac[EVP_MAX_MD_SIZE];
    unsigned int macBytes = 0;
    if (HMAC(EVP_sha256(), key, sizeof key, reinterpret_cast<const std::uint8_t*>(version.data()), version.size(), mac,
             &macBytes) == nullptr || macBytes != 32)
        throw ServiceError("tile auth: HMAC-SHA256 failed");
    std::string text(4 * ((macBytes + 2) / 3) + 1, '\0');   // EVP_EncodeBlock writes a trailing NUL
    const auto written = EVP_EncodeBlock(reinterpret_cast<std::uint8_t*>(&text[0]), mac, macBytes);
    text.resize(static_cast<std::size_t>(written));
    return text;
}

// Zoom levels of the first version record: union of its coverage regions (field 2: 5 = min zoom, 6 = max zoom), and each
// region as a coverage entry (1..4 = tile bounds at the min zoom, see Tileset::Coverage).
std::uint32_t coveredZooms(const Field& versionRecord, std::uint64_t& id, bool& haveId, std::vector<Tileset::Coverage>& coverage) {
    std::uint32_t zooms = 0;
    Message version(versionRecord);
    Field f;
    while (version.next(f)) {
        if (f.number == 1 && f.wire == 0) { id = f.value; haveId = true; }
        if (f.number != 2 || f.wire != 2) continue;
        Message region(f);
        Field r;
        bool haveMin = false, haveMax = false;
        std::uint64_t minZoom = 0, maxZoom = 0, bound[5] = {0, 0, 0, 0, 0};
        bool haveBound[5] = {false, false, false, false, false};
        while (region.next(r)) {
            if (r.wire != 0) continue;
            if (r.number == 5) { minZoom = r.value; haveMin = true; }
            if (r.number == 6) { maxZoom = r.value; haveMax = true; }
            if (r.number >= 1 && r.number <= 4) { bound[r.number] = r.value; haveBound[r.number] = true; }
        }
        if (haveMin && haveMax && minZoom <= maxZoom && maxZoom <= 30) {
            for (std::uint64_t z = minZoom; z <= maxZoom; ++z) zooms |= 1u << z;
            // Missing bounds = the whole level (proto3 leaves zero values out; the max of a whole level is 2^z - 1).
            const std::uint64_t last = (1ull << minZoom) - 1;
            const std::uint64_t minX = haveBound[1] ? bound[1] : 0, minY = haveBound[2] ? bound[2] : 0;
            const std::uint64_t maxX = haveBound[3] ? bound[3] : last, maxY = haveBound[4] ? bound[4] : last;
            if (minX <= maxX && minY <= maxY && maxX <= last && maxY <= last)
                coverage.push_back({static_cast<int>(minZoom), static_cast<int>(maxZoom), static_cast<std::uint32_t>(minX),
                                    static_cast<std::uint32_t>(minY), static_cast<std::uint32_t>(maxX), static_cast<std::uint32_t>(maxY)});
        }
    }
    return zooms;
}
}  // namespace

namespace {
struct Record {
    std::string url;
    bool haveUrl = false, haveVersion = false;
    std::uint64_t style = ~0ull, scale = ~0ull, tileSize = ~0ull, requestStyle = ~0ull;
    Field firstVersion;
};
Record readRecord(const Field& record) {
    Record rec;
    Message fields(record);
    Field r;
    while (fields.next(r)) {
        if (r.number == 1 && r.wire == 2) { rec.url.assign(reinterpret_cast<const char*>(r.data), r.size); rec.haveUrl = true; }
        else if (r.number == 5 && r.wire == 2 && !rec.haveVersion) { rec.firstVersion = r; rec.haveVersion = true; }
        else if (r.wire == 0) {
            if (r.number == 3) rec.style = r.value;
            else if (r.number == 6) rec.scale = r.value;
            else if (r.number == 7) rec.tileSize = r.value;
            else if (r.number == 16) rec.requestStyle = r.value;
        }
    }
    return rec;
}
// The first record that matches is THE tileset; a broken one is an error, never skipped for the next.
Tileset tilesetFrom(const Record& rec, int style, const std::string& token) {
    if (!rec.haveUrl || !rec.haveVersion)
        throw ServiceError("manifest: first style-" + std::to_string(style) + " tileset record has no URL or version");
    Tileset t;
    t.style = style;
    splitTilesetUrl(rec.url, t);
    std::uint64_t id = 0;
    bool haveId = false;
    t.zooms = coveredZooms(rec.firstVersion, id, haveId, t.coverage);
    if (!haveId || id > 0xFFFFFFFFu) throw ServiceError("manifest: style-" + std::to_string(style) + " tileset has no version id");
    if (t.zooms == 0) throw ServiceError("manifest: style-" + std::to_string(style) + " tileset covers no zoom");
    t.version = std::to_string(id);
    t.auth = tileAuth(token, t.version);
    return t;
}
// "default-<digits>.styl": the standard map's scale-1 stylesheet (not car/search/snapshotter/@2x/@3x variants).
bool isStandardStylesheet(const std::string& name) {
    static const std::string head = "default-", tail = ".styl";
    if (name.size() <= head.size() + tail.size() || name.compare(0, head.size(), head) != 0 ||
        name.compare(name.size() - tail.size(), tail.size(), tail) != 0) return false;
    for (std::size_t i = head.size(); i < name.size() - tail.size(); ++i) if (name[i] < '0' || name[i] > '9') return false;
    return true;
}
}  // namespace

Manifest readManifest(const std::uint8_t* data, std::size_t size) {
    if (data == nullptr && size != 0) throw ServiceError("manifest: no data");
    std::string token;
    std::vector<Field> records;
    Manifest m;
    bool haveSheet = false;
    Message top(data, size);
    Field f;
    while (top.next(f)) {
        if (f.wire != 2) continue;
        if (f.number == 30) token.assign(reinterpret_cast<const char*>(f.data), f.size);
        else if (f.number == 2) records.push_back(f);
        else if (f.number == 72 && !haveSheet) {        // resource: 1 type, 2 name, 3 SHA-1, 5 {1 scale}
            std::uint64_t type = ~0ull, scale = ~0ull;
            std::string name, sha1;
            Message res(f);
            Field r;
            while (res.next(r)) {
                if (r.number == 1 && r.wire == 0) type = r.value;
                else if (r.number == 2 && r.wire == 2) name.assign(reinterpret_cast<const char*>(r.data), r.size);
                else if (r.number == 3 && r.wire == 2) sha1.assign(reinterpret_cast<const char*>(r.data), r.size);
                else if (r.number == 5 && r.wire == 2) {
                    Message sc(r);
                    Field q;
                    while (sc.next(q)) if (q.number == 1 && q.wire == 0) scale = q.value;
                }
            }
            if (type == 0 && scale == 1 && isStandardStylesheet(name)) {
                if (sha1.size() != 20) throw ServiceError("manifest: stylesheet resource has no SHA-1");
                m.stylesheetName = name;
                std::copy(sha1.begin(), sha1.end(), m.stylesheetSha1.begin());
                haveSheet = true;
            }
        } else if (f.number == 92) {                     // service URLs: 2 {1 resource base URL}
            Message urls(f);
            Field u;
            while (urls.next(u)) {
                if (u.number != 2 || u.wire != 2) continue;
                Message entry(u);
                Field e;
                while (entry.next(e)) if (e.number == 1 && e.wire == 2) m.resourceBase.assign(reinterpret_cast<const char*>(e.data), e.size);
            }
        }
    }
    if (token.empty()) throw ServiceError("manifest: no access token");
    m.tokenBytes = token.size();
    if (!haveSheet) throw ServiceError("manifest: no standard stylesheet resource");
    Tileset check;
    splitTilesetUrl(m.resourceBase + "stylesheet/" + m.stylesheetName, check);   // https + Apple host + printable ASCII
    if (m.resourceBase.empty() || m.resourceBase.back() != '/') throw ServiceError("manifest: resource base URL missing");
    m.stylesheetUrl = check.endpoint;

    bool haveBase = false, haveRoads = false, haveDetail = false, haveBuildings = false, havePois = false, havePoisV1 = false;
    bool haveGeo = false, haveMaterials = false, havePoles = false, haveModels = false, haveSatellite = false, haveCoverage = false, haveSkeleton = false, haveTraffic = false, haveTransit = false, haveIndoor = false, haveHeights = false, haveSatPoles = false, haveSatNight = false, haveSatHeights = false;
    m.token = token;
    Tileset poisV1;
    for (const Field& field : records) {
        const Record rec = readRecord(field);
        if (!haveSatellite && rec.style == 7 && rec.scale == 1 && rec.tileSize == 2) { m.satellite = tilesetFrom(rec, 7, token); haveSatellite = true; continue; }
        if (!haveSatNight && rec.style == 33 && rec.scale == 1 && rec.tileSize == 2) { m.satelliteNight = tilesetFrom(rec, 33, token); haveSatNight = true; continue; }
        if (!haveSatHeights && rec.style == 92 && rec.scale == 1 && rec.tileSize == 1) { m.satelliteHeights = tilesetFrom(rec, 92, token); haveSatHeights = true; continue; }
        if (rec.scale != 0 || rec.tileSize != 2) continue;
        if (!haveBase && rec.style == 1 && rec.requestStyle == 1) { m.base = tilesetFrom(rec, 1, token); haveBase = true; }
        else if (!haveRoads && rec.style == 20) { m.roads = tilesetFrom(rec, 20, token); haveRoads = true; }
        // Same first-record rule as NativeTileClient/engineManifest, retaining advertised spatial coverage.
        else if (!haveDetail && rec.style == 58) { m.detail = tilesetFrom(rec, 58, token); haveDetail = true; }
        else if (!haveBuildings && rec.style == 73) { m.buildings = tilesetFrom(rec, 73, token); haveBuildings = true; }
        // POIs: VECTOR_POI_V2 (68). VectorKit 24B156 builds a LabelLayerDataSource for MapDataType 24, which
        // mapDataTypeToLabelResourceType 0x1b6dc461c maps to resource 40 = the style-68 fetcher (0x1b6886190 @0x1b6887cb0).
        // Only style-68 points carry PoiClass(82)/Relevance(89)/LabelMinZoom(85) (gss::to_string 0x1b7618bc4), which the
        // stylesheet's POI styles (Ground-Business.Relevancy-*, Ground-Landmark) require; style-13 points match no style.
        // Our choice (not from iOS): fall back to style 13 only when a manifest has no style-68 record.
        else if (!havePois && rec.style == 68) { m.pois = tilesetFrom(rec, 68, token); havePois = true; }
        else if (!havePoisV1 && rec.style == 13) { poisV1 = tilesetFrom(rec, 13, token); havePoisV1 = true; }
        else if (!haveGeo && rec.style == 66) { m.geolines = tilesetFrom(rec, 66, token); haveGeo = true; }
        else if (!haveMaterials && rec.style == 60) { m.materials = tilesetFrom(rec, 60, token); haveMaterials = true; }
        else if (!havePoles && rec.style == 79) { m.poles = tilesetFrom(rec, 79, token); havePoles = true; }
        else if (!haveModels && rec.style == 59) { m.models = tilesetFrom(rec, 59, token); haveModels = true; }
        else if (!haveCoverage && rec.style == 61) { m.detailCoverage = tilesetFrom(rec, 61, token); haveCoverage = true; }
        else if (!haveSkeleton && rec.style == 22) { m.skeleton = tilesetFrom(rec, 22, token); haveSkeleton = true; }
        else if (!haveTraffic && rec.style == 12) { m.traffic = tilesetFrom(rec, 12, token); haveTraffic = true; }
        else if (!haveTransit && rec.style == 37) { m.transit = tilesetFrom(rec, 37, token); haveTransit = true; }
        else if (!haveIndoor && rec.style == 30) { m.indoor = tilesetFrom(rec, 30, token); haveIndoor = true; }
        else if (!haveHeights && rec.style == 90) { m.heights = tilesetFrom(rec, 90, token); haveHeights = true; }
        else if (m.hillshade.style == 0 && rec.style == 83) m.hillshade = tilesetFrom(rec, 83, token);
        else if (m.hikingAreas.style == 0 && rec.style == 88) m.hikingAreas = tilesetFrom(rec, 88, token);
        else if (!haveSatPoles && rec.style == 91) { m.satellitePoles = tilesetFrom(rec, 91, token); haveSatPoles = true; }
    }
    if (!havePois && havePoisV1) m.pois = poisV1;
    if (!haveBase) throw ServiceError("manifest: no style-1 base tileset");
    if (!haveRoads) throw ServiceError("manifest: no style-20 roads tileset");
    return m;
}

Request tileRequest(const Tileset& set, int z, int x, int y) {
    Request request;
    request.url = set.endpoint;
    const std::string style = (set.query.empty() ? std::string() : set.query + "&") + "style=" + std::to_string(set.style) +
                              "&size=2&scale=0&v=" + set.version;
    request.headers = {{"Maps-Tile-X", std::to_string(x)},
                       {"Maps-Tile-Y", std::to_string(y)},
                       {"Maps-Tile-Z", std::to_string(z)},
                       {"Maps-Tile-Style", style},
                       {"Maps-Auth-Token", set.auth}};
    return request;
}

Request poleRequest(const Tileset& set, int face, int x, int y) {
    Request request = tileRequest(set, 3, x, y);
    for (auto& [name, value] : request.headers) if (name == "Maps-Tile-Style") value += "&f=" + std::to_string(face);
    return request;
}

// One signed style-59/60 asset request (DvMt materials, DVas models): <endpoint>/<id>/<version>?style=<s>&preflight=2.
static Request signedAssetRequest(const Tileset& set, const std::string& token, int style, std::uint64_t id) {
    if (set.endpoint.empty() || set.version.empty() || token.empty())
        throw ServiceError("manifest: no style-" + std::to_string(style) + " assets");
    const std::string url = set.endpoint + "/" + std::to_string(id) + "/" + set.version;
    const std::string query = "style=" + std::to_string(style) + "&preflight=2";
    const std::string mtoken = token;
    const auto scheme = url.find("://");
    const auto slash = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
    if (slash == std::string::npos) throw ServiceError("manifest: material URL without path");
    const std::string path = url.substr(slash);
    std::random_device rd;
    std::mt19937_64 rng((std::uint64_t(rd()) << 32) ^ rd());
    static const char digits[] = "0123456789";
    static const char alnum[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::string sid, p3;
    for (int i = 0; i < 40; ++i) sid += digits[rng() % 10];
    for (int i = 0; i < 16; ++i) p3 += alnum[rng() % 62];
    const std::string ts = std::to_string(static_cast<long long>(std::time(nullptr)) + 4200);
    const std::string plain = path + "?" + query + "&sid=" + sid + ts + p3;
    std::uint8_t key[SHA256_DIGEST_LENGTH];
    const std::string salted = "4cjLaD4jGRwlQ9U" + mtoken + p3;
    SHA256(reinterpret_cast<const std::uint8_t*>(salted.data()), salted.size(), key);
    std::uint8_t iv[16] = {};
    std::vector<std::uint8_t> cipher(plain.size() + 32);
    int n1 = 0, n2 = 0;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    const bool ok = ctx && EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr, key, iv) == 1 &&
        EVP_EncryptUpdate(ctx, cipher.data(), &n1, reinterpret_cast<const std::uint8_t*>(plain.data()), static_cast<int>(plain.size())) == 1 &&
        EVP_EncryptFinal_ex(ctx, cipher.data() + n1, &n2) == 1;
    if (ctx) EVP_CIPHER_CTX_free(ctx);
    if (!ok) throw ServiceError("material access key: AES failed");
    const std::size_t bytes = static_cast<std::size_t>(n1 + n2);
    std::string b64(4 * ((bytes + 2) / 3) + 1, '\0');
    b64.resize(EVP_EncodeBlock(reinterpret_cast<std::uint8_t*>(&b64[0]), cipher.data(), bytes));
    const std::string access = ts + "_" + p3 + "_" + b64;
    std::string encoded;   // urllib quote(safe=''): keep A-Z a-z 0-9 _ . - ~
    for (const unsigned char c : access) {
        if (std::isalnum(c) || c == '_' || c == '.' || c == '-' || c == '~') encoded += static_cast<char>(c);
        else { char h[4]; std::snprintf(h, sizeof h, "%%%02X", c); encoded += h; }
    }
    Request r;
    r.url = url + "?" + query + "&sid=" + sid + "&accessKey=" + encoded;
    return r;
}

Request materialRequest(const Manifest& m, std::uint64_t id) { return signedAssetRequest(m.materials, m.token, 60, id); }
Request modelRequest(const Manifest& m, std::uint64_t id) { return signedAssetRequest(m.models, m.token, 59, id); }

// The photo address with its CDN accessKey (styles 7, 33 and 91).
static Request signedPhotoRequest(const Manifest& m, const std::string& url) {
    const auto scheme = url.find("://");
    const auto slash = scheme == std::string::npos ? std::string::npos : url.find('/', scheme + 3);
    if (slash == std::string::npos) throw ServiceError("manifest: satellite URL without path");
    const std::string signedText = url.substr(slash);   // path?query (AppleFlyoverSource.Cdn.sign: rawPath + "?" + rawQuery)
    std::random_device rd;
    std::mt19937_64 rng((std::uint64_t(rd()) << 32) ^ rd());
    static const char alnum[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string nonce;
    for (int i = 0; i < 16; ++i) nonce += alnum[rng() % 62];
    const std::string expiry = std::to_string(static_cast<long long>(std::time(nullptr)) + 4200);
    const std::string plain = signedText + expiry + nonce;
    std::uint8_t key[SHA256_DIGEST_LENGTH];
    const std::string salted = "4cjLaD4jGRwlQ9U" + m.token + nonce;
    SHA256(reinterpret_cast<const std::uint8_t*>(salted.data()), salted.size(), key);
    std::uint8_t iv[16] = {};
    std::vector<std::uint8_t> cipher(plain.size() + 32);
    int n1 = 0, n2 = 0;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    const bool ok = ctx && EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr, key, iv) == 1 &&
        EVP_EncryptUpdate(ctx, cipher.data(), &n1, reinterpret_cast<const std::uint8_t*>(plain.data()), static_cast<int>(plain.size())) == 1 &&
        EVP_EncryptFinal_ex(ctx, cipher.data() + n1, &n2) == 1;
    if (ctx) EVP_CIPHER_CTX_free(ctx);
    if (!ok) throw ServiceError("satellite access key: AES failed");
    const std::size_t bytes = static_cast<std::size_t>(n1 + n2);
    std::string b64(4 * ((bytes + 2) / 3) + 1, '\0');
    b64.resize(EVP_EncodeBlock(reinterpret_cast<std::uint8_t*>(&b64[0]), cipher.data(), bytes));
    const std::string access = expiry + "_" + nonce + "_" + b64;
    std::string encoded;
    for (const unsigned char c : access) {
        if (std::isalnum(c) || c == '_' || c == '.' || c == '-' || c == '~') encoded += static_cast<char>(c);
        else { char h[4]; std::snprintf(h, sizeof h, "%%%02X", c); encoded += h; }
    }
    Request r;
    r.url = url + "&accessKey=" + encoded;
    return r;
}

Request satelliteRequest(const Manifest& m, int z, std::uint32_t x, std::uint32_t y) {
    if (m.satellite.endpoint.empty() || m.satellite.version.empty() || m.token.empty()) throw ServiceError("manifest: no style-7 satellite tileset");
    return signedPhotoRequest(m, m.satellite.endpoint + "?style=7&size=2&scale=1&v=" + m.satellite.version + "&z=" + std::to_string(z) +
                                 "&x=" + std::to_string(x) + "&y=" + std::to_string(y));
}

Request satellitePoleRequest(const Manifest& m, int face, int z, std::uint32_t x, std::uint32_t y) {
    if (m.satellitePoles.endpoint.empty() || m.satellitePoles.version.empty() || m.token.empty()) throw ServiceError("manifest: no style-91 pole photos");
    return signedPhotoRequest(m, m.satellitePoles.endpoint + "?style=91&size=2&scale=0&v=" + m.satellitePoles.version + "&z=" + std::to_string(z) +
                                 "&x=" + std::to_string(x) + "&y=" + std::to_string(y) + "&f=" + std::to_string(face));
}

Request satelliteNightRequest(const Manifest& m, int z, std::uint32_t x, std::uint32_t y) {
    if (m.satelliteNight.endpoint.empty() || m.satelliteNight.version.empty() || m.token.empty()) throw ServiceError("manifest: no style-33 city lights");
    return signedPhotoRequest(m, m.satelliteNight.endpoint + "?style=33&size=2&scale=1&v=" + m.satelliteNight.version + "&z=" + std::to_string(z) +
                                 "&x=" + std::to_string(x) + "&y=" + std::to_string(y));
}

Request satelliteHeightRequest(const Manifest& m, int z, std::uint32_t x, std::uint32_t y) {
    if (m.satelliteHeights.endpoint.empty() || m.satelliteHeights.version.empty() || m.token.empty()) throw ServiceError("manifest: no style-92 heights");
    return signedPhotoRequest(m, m.satelliteHeights.endpoint + "?style=92&size=1&scale=1&v=" + m.satelliteHeights.version + "&z=" + std::to_string(z) +
                                 "&x=" + std::to_string(x) + "&y=" + std::to_string(y));
}

// Same steps as TiledGEOResourceFetcher::resourceTileForTile (JOURNAL "SLICE 3 FACTS"): min/max level = over all entries;
// a level above the max takes the ancestor at the max; then each level, from there up to the min, is tried against every
// entry (level within [minZ, maxZ] and the tile, shifted to the entry's minZ, inside its bounds); level 0 ends the walk.
bool resourceTile(const Tileset& set, int z, std::uint32_t x, std::uint32_t y, int& rz, std::uint32_t& rx, std::uint32_t& ry) {
    if (set.coverage.empty() || z < 0 || z > 30) return false;
    int minLevel = 31, maxLevel = -1;
    for (const auto& c : set.coverage) { minLevel = std::min(minLevel, c.minZ); maxLevel = std::max(maxLevel, c.maxZ); }
    if (z > maxLevel) { x >>= (z - maxLevel); y >>= (z - maxLevel); z = maxLevel; }
    for (; z >= minLevel && z > 0; --z, x >>= 1, y >>= 1) {
        for (const auto& c : set.coverage) {
            if (z < c.minZ || z > c.maxZ) continue;
            const std::uint32_t sx = x >> (z - c.minZ), sy = y >> (z - c.minZ);
            if (sx >= c.minX && sx <= c.maxX && sy >= c.minY && sy <= c.maxY) { rz = z; rx = x; ry = y; return true; }
        }
    }
    return false;
}
}  // namespace iosmaps::core::apple
